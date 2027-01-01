/* Immutable vertex/index buffers and an opaque, depth-tested surface pass.
 * The frame holds the public objects until the submission fence retires. */
#include "../core/indexed.h"
#include "../math/colorspace_internal.h"
#include "frame.h"
#include "indexed_depth.h"
#include "indexed_texture.h"
#include "spirv.h"
#include <optics/gfx/vulkan.h>
#include <stddef.h>
#include <string.h>

alignas(uint32_t) static const unsigned char indexed_vert[] = {
#embed "indexed.vert.spv"
};
alignas(uint32_t) static const unsigned char indexed_frag[] = {
#embed "indexed.frag.spv"
};
alignas(uint32_t) static const unsigned char indexed_unorm_frag[] = {
#embed "indexed_unorm.frag.spv"
};
alignas(uint32_t) static const unsigned char indexed_blend_frag[] = {
#embed "indexed_blend.frag.spv"
};
alignas(uint32_t) static const unsigned char indexed_blend_unorm_frag[] = {
#embed "indexed_blend_unorm.frag.spv"
};
alignas(uint32_t) static const unsigned char indexed_material_vert[] = {
#embed "indexed_material.vert.spv"
};
alignas(uint32_t) static const unsigned char indexed_depth_vert[] = {
#embed "indexed_depth.vert.spv"
};
alignas(uint32_t) static const unsigned char indexed_depth_frag[] = {
#embed "indexed_depth.frag.spv"
};
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_vert);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_frag);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_unorm_frag);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_blend_frag);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_blend_unorm_frag);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_material_vert);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_depth_vert);
OPTICS_GFX_ASSERT_SPV_SIZE(indexed_depth_frag);

typedef struct indexed_buffers {
    optics_gfx_buffer *vertices;
    optics_gfx_buffer *indices;
} indexed_buffers;

typedef enum indexed_blend_slot : uint32_t {
    INDEXED_BLEND_OPAQUE = 0u,
    INDEXED_BLEND_ALPHA = 1u,
    INDEXED_BLEND_ADDITIVE = 2u,
    INDEXED_BLEND_COUNT = 3u,
} indexed_blend_slot;

typedef struct indexed_state {
    optics_gfx_graphics_pipeline *colors[INDEXED_BLEND_COUNT][1 + OPTICS_GFX_INDEXED_MAX_FRAGMENTS];
    optics_gfx_graphics_pipeline *cast;
    optics_gfx_vk_projection projection;
    optics_gfx_target *depth;
    optics_gfx_indexed_texture *white;
    bool encode_srgb;
} indexed_state;

static indexed_blend_slot draw_blend_slot(uint32_t flags) {
    if (flags & OPTICS_GFX_INDEXED_BLEND_ALPHA)
        return INDEXED_BLEND_ALPHA;
    if (flags & OPTICS_GFX_INDEXED_BLEND_ADDITIVE)
        return INDEXED_BLEND_ADDITIVE;
    return INDEXED_BLEND_OPAQUE;
}

/* Matrix, tint and atlas region match the vertex shader's push block.
 * Push directly from the borrowed array, excluding the handles. */
static constexpr uint32_t push_bytes = 24 * sizeof(float);
static constexpr uint32_t projection_bytes = 16 * sizeof(float);
static constexpr uint32_t instance_bytes = 20 * sizeof(float);
static_assert(offsetof(optics_gfx_indexed_draw, tint) ==
                  offsetof(optics_gfx_indexed_draw, transform) + 16 * sizeof(float),
              "indexed shader expects contiguous transform and tint");
static_assert(offsetof(optics_gfx_indexed_draw, uv_rect) ==
                  offsetof(optics_gfx_indexed_draw, tint) + 4 * sizeof(float),
              "indexed shader expects contiguous tint and UV rectangle");
static_assert(push_bytes + projection_bytes <= OPTICS_GFX_PUSH_CONSTANT_BYTES,
              "indexed push block exceeds ABI");
static_assert(offsetof(optics_gfx_indexed_draw, parameters) ==
                  offsetof(optics_gfx_indexed_draw, normal_transform) + 12 * sizeof(float),
              "indexed shader expects contiguous normal matrix and parameters");

optics_gfx_result optics_gfx_backend_geometry_init(optics_gfx_indexed_geometry *g,
                                                   const optics_gfx_color_vertex *vertices,
                                                   uint32_t vertex_count, const uint32_t *indices) {
    indexed_buffers *b = optics_gfx_internal_alloc(g->device, sizeof(*b));
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_buffer_desc desc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = vertex_count * sizeof(*vertices),
        .usage = OPTICS_GFX_BUFFER_USAGE_VERTEX,
        .location = OPTICS_GFX_BUFFER_GPU_LOCAL,
        .initial_data = vertices,
    };
    optics_gfx_result r = optics_gfx_buffer_create(g->device, &desc, &b->vertices);
    if (r == OPTICS_GFX_OK) {
        desc.size = g->index_count * sizeof(*indices);
        desc.usage = OPTICS_GFX_BUFFER_USAGE_INDEX;
        desc.initial_data = indices;
        r = optics_gfx_buffer_create(g->device, &desc, &b->indices);
    }
    if (r != OPTICS_GFX_OK) {
        optics_gfx_buffer_release(b->vertices);
        optics_gfx_internal_free(g->device, b);
        return r;
    }
    g->backend = b;
    return OPTICS_GFX_OK;
}

void optics_gfx_backend_geometry_deinit(optics_gfx_indexed_geometry *g) {
    indexed_buffers *b = g->backend;
    optics_gfx_buffer_release(b->indices);
    optics_gfx_buffer_release(b->vertices);
    optics_gfx_internal_free(g->device, b);
}

static bool extent_supported(const VkPhysicalDeviceLimits *limits, uint32_t width,
                             uint32_t height) {
    return width <= limits->maxImageDimension2D && height <= limits->maxImageDimension2D &&
           width <= limits->maxFramebufferWidth && height <= limits->maxFramebufferHeight &&
           width <= limits->maxViewportDimensions[0] && height <= limits->maxViewportDimensions[1];
}

/* Color pipelines share compatible set layouts and push ranges. The material
 * variant adds five instanced attributes from the frame's transient ring. */
static optics_gfx_result make_pipeline(const optics_gfx_indexed_pipeline *p, indexed_state *s,
                                       const optics_gfx_indexed_fragment *material, bool casting,
                                       indexed_blend_slot blend_slot,
                                       optics_gfx_graphics_pipeline **out) {
    const optics_gfx_vertex_attribute attributes[] = {
        {0, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, offsetof(optics_gfx_color_vertex, position)},
        {2, OPTICS_GFX_FORMAT_RG32_SFLOAT, offsetof(optics_gfx_color_vertex, uv)},
        {1, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, offsetof(optics_gfx_color_vertex, color)},
        {3, OPTICS_GFX_FORMAT_RGB32_SFLOAT, offsetof(optics_gfx_color_vertex, normal)},
        {4, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, offsetof(optics_gfx_color_vertex, tangent)},
    };
    const optics_gfx_vertex_binding vertices = {
        .stride = sizeof(optics_gfx_color_vertex),
        .attribute_count = casting    ? 2u
                           : material ? 5u
                                      : 3u,
        .attributes = attributes,
    };
    const optics_gfx_vertex_attribute instance_attrs[] = {
        {5, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, 0},  {6, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, 16},
        {7, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, 32}, {8, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, 48},
        {9, OPTICS_GFX_FORMAT_RGBA32_SFLOAT, 64},
    };
    const optics_gfx_vertex_binding instances = {
        .stride = instance_bytes,
        .attribute_count = 5,
        .attributes = instance_attrs,
    };
    const optics_gfx_vk_pipeline_bindings bindings = {
        .layouts = {optics_gfx_vk_indexed_texture_layout(s->white), s->projection.layout},
        .layout_count = !casting && p->depth_size ? 2u : 1u,
        .instances = material ? &instances : nullptr,
        .depth_only = casting,
    };
    const optics_gfx_indexed_fragment builtin =
        blend_slot == INDEXED_BLEND_OPAQUE
            ? (optics_gfx_indexed_fragment){
                  .srgb_spirv = (const uint32_t *)indexed_frag,
                  .srgb_words = sizeof(indexed_frag) / sizeof(uint32_t),
                  .unorm_spirv = (const uint32_t *)indexed_unorm_frag,
                  .unorm_words = sizeof(indexed_unorm_frag) / sizeof(uint32_t),
              }
            : (optics_gfx_indexed_fragment){
                  .srgb_spirv = (const uint32_t *)indexed_blend_frag,
                  .srgb_words = sizeof(indexed_blend_frag) / sizeof(uint32_t),
                  .unorm_spirv = (const uint32_t *)indexed_blend_unorm_frag,
                  .unorm_words = sizeof(indexed_blend_unorm_frag) / sizeof(uint32_t),
              };
    const optics_gfx_indexed_fragment *code = material ? material : &builtin;
    const optics_gfx_blend_preset blend =
        blend_slot == INDEXED_BLEND_ALPHA      ? OPTICS_GFX_BLEND_PRESET_PREMUL
        : blend_slot == INDEXED_BLEND_ADDITIVE ? OPTICS_GFX_BLEND_PRESET_ADDITIVE
                                               : OPTICS_GFX_BLEND_PRESET_NONE;
    const optics_gfx_depth_test depth = blend_slot == INDEXED_BLEND_OPAQUE
                                            ? OPTICS_GFX_DEPTH_TEST_AND_WRITE
                                            : OPTICS_GFX_DEPTH_TEST_READONLY;
    optics_gfx_graphics_pipeline_desc pipeline = {
        .type = OPTICS_GFX_TYPE_GRAPHICS_PIPELINE_DESC,
        .vertex_spirv = (const uint32_t *)(material ? indexed_material_vert : indexed_vert),
        .vertex_spirv_word_count =
            (material ? sizeof indexed_material_vert : sizeof indexed_vert) / sizeof(uint32_t),
        .fragment_spirv = s->encode_srgb ? code->unorm_spirv : code->srgb_spirv,
        .fragment_spirv_word_count = s->encode_srgb ? code->unorm_words : code->srgb_words,
        .fragment_entry = material ? "shade" : "main",
        .push_constant_bytes =
            push_bytes + (p->depth_size || p->fragment_count ? projection_bytes : 0u),
        .vertex_binding = &vertices,
        .topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST,
        .cull = OPTICS_GFX_CULL_NONE,
        .blend = blend,
        .depth = depth,
        .color_format = p->format,
        .depth_format = OPTICS_GFX_FORMAT_D32_SFLOAT,
    };
    if (casting) {
        pipeline.vertex_spirv = (const uint32_t *)indexed_depth_vert;
        pipeline.vertex_spirv_word_count = sizeof(indexed_depth_vert) / sizeof(uint32_t);
        pipeline.fragment_spirv = (const uint32_t *)indexed_depth_frag;
        pipeline.fragment_spirv_word_count = sizeof(indexed_depth_frag) / sizeof(uint32_t);
        pipeline.color_format = OPTICS_GFX_FORMAT_UNDEFINED;
    }
    return optics_gfx_vk_pipeline_with_bindings(p->device, &pipeline, &bindings, out);
}

static void destroy_state(const optics_gfx_indexed_pipeline *p, indexed_state *s) {
    for (uint32_t b = 0; b < INDEXED_BLEND_COUNT; ++b)
        for (uint32_t i = 0; i <= p->fragment_count; ++i)
            optics_gfx_graphics_pipeline_release(s->colors[b][i]);
    optics_gfx_graphics_pipeline_release(s->cast);
    optics_gfx_vk_projection_destroy(p->device, &s->projection);
    optics_gfx_indexed_texture_release(s->white);
    optics_gfx_target_release(s->depth);
    optics_gfx_internal_free(p->device, s);
}

optics_gfx_result optics_gfx_backend_indexed_init(optics_gfx_indexed_pipeline *p,
                                                  const optics_gfx_indexed_fragment *fragments) {
    const VkPhysicalDeviceLimits *limits = &p->device->props.limits;
    if (!extent_supported(limits, p->width, p->height) ||
        !extent_supported(limits, p->depth_size, p->depth_size))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if ((p->fragment_count || p->depth_size) &&
        limits->maxPushConstantsSize < push_bytes + projection_bytes)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    const bool encode_srgb =
        p->format == OPTICS_GFX_FORMAT_RGBA8_UNORM || p->format == OPTICS_GFX_FORMAT_BGRA8_UNORM;
    for (uint32_t i = 0; i < p->fragment_count; ++i) {
        const optics_gfx_indexed_fragment *frag = &fragments[i];
        if (!(encode_srgb ? frag->unorm_spirv : frag->srgb_spirv))
            return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    const uint8_t white[] = {255, 255, 255, 255};
    const optics_gfx_indexed_texture_desc fallback = {
        .type = OPTICS_GFX_TYPE_INDEXED_TEXTURE_DESC,
        .width = 1,
        .height = 1,
        .rgba = white,
        .byte_count = sizeof white,
    };
    const optics_gfx_target_desc depth = {
        .type = OPTICS_GFX_TYPE_TARGET_DESC,
        .usage = OPTICS_GFX_TARGET_DEPTH,
        .format = OPTICS_GFX_FORMAT_D32_SFLOAT,
        .width = p->width,
        .height = p->height,
    };
    indexed_state *s = optics_gfx_internal_alloc(p->device, sizeof(*s));
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    s->encode_srgb = encode_srgb;
    optics_gfx_result r = optics_gfx_target_create(p->device, &depth, &s->depth);
    if (r == OPTICS_GFX_OK)
        r = optics_gfx_indexed_texture_create(p->device, &fallback, &s->white);
    if (r == OPTICS_GFX_OK && p->depth_size)
        r = optics_gfx_vk_projection_init(p->device, p->depth_size, &s->projection);
    if (r == OPTICS_GFX_OK && p->depth_size)
        r = make_pipeline(p, s, nullptr, true, INDEXED_BLEND_OPAQUE, &s->cast);
    for (uint32_t b = 0; r == OPTICS_GFX_OK && b < INDEXED_BLEND_COUNT; ++b) {
        r = make_pipeline(p, s, nullptr, false, (indexed_blend_slot)b, &s->colors[b][0]);
        for (uint32_t i = 0; r == OPTICS_GFX_OK && i < p->fragment_count; ++i)
            r = make_pipeline(p, s, &fragments[i], false, (indexed_blend_slot)b,
                              &s->colors[b][i + 1]);
    }
    if (r != OPTICS_GFX_OK) {
        destroy_state(p, s);
        return r;
    }
    p->backend = s;
    return OPTICS_GFX_OK;
}

void optics_gfx_backend_indexed_deinit(optics_gfx_indexed_pipeline *p) {
    destroy_state(p, p->backend);
}

typedef enum indexed_pass_stage : uint32_t {
    INDEXED_STAGE_CAST = 0u,
    INDEXED_STAGE_MAIN = 1u,
    INDEXED_STAGE_OVERLAY = 2u,
} indexed_pass_stage;

/* Only visible draws with a user program need this stream. Gather non-overlay
 * instances before overlay instances so both passes index one transient buffer. */
static optics_gfx_result collect_instances(optics_gfx_frame *f, const optics_gfx_indexed_pass *pass,
                                           optics_gfx_transient *instances, uint32_t *main_count) {
    *main_count = 0;
    if (!pass->pipeline->fragment_count)
        return OPTICS_GFX_OK;
    uint32_t count = 0;
    for (uint32_t i = 0; i < pass->draw_count; ++i) {
        const optics_gfx_indexed_draw *draw = &pass->draws[i];
        if (draw->fragment_index && !(draw->flags & OPTICS_GFX_INDEXED_DEPTH_ONLY))
            ++count;
    }
    if (!count)
        return OPTICS_GFX_OK;
    if (count > UINT32_MAX / instance_bytes)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    const optics_gfx_frame_alloc_transient_opts allocation = {
        .bytes = count * instance_bytes,
        .alignment = 16,
        .out = instances,
    };
    optics_gfx_result r = optics_gfx_frame_alloc_transient(f, &allocation);
    if (r != OPTICS_GFX_OK)
        return r;
    unsigned char *dst = instances->cpu;
    for (uint32_t overlay_pass = 0; overlay_pass < 2; ++overlay_pass) {
        for (uint32_t i = 0; i < pass->draw_count; ++i) {
            const optics_gfx_indexed_draw *draw = &pass->draws[i];
            const bool is_overlay = (draw->flags & OPTICS_GFX_INDEXED_OVERLAY) != 0;
            if (draw->fragment_index && !(draw->flags & OPTICS_GFX_INDEXED_DEPTH_ONLY) &&
                is_overlay == (overlay_pass != 0)) {
                memcpy(dst,
                       (const unsigned char *)draw +
                           offsetof(optics_gfx_indexed_draw, normal_transform),
                       instance_bytes);
                dst += instance_bytes;
                if (!overlay_pass)
                    ++(*main_count);
            }
        }
    }
    return OPTICS_GFX_OK;
}

static void record_draws(optics_gfx_frame *f, const optics_gfx_indexed_pass *pass,
                         indexed_pass_stage stage, const optics_gfx_transient *instances,
                         uint32_t base_instance) {
    const bool casting = stage == INDEXED_STAGE_CAST;
    const bool overlay = stage == INDEXED_STAGE_OVERLAY;
    const optics_gfx_indexed_pipeline *p = pass->pipeline;
    const indexed_state *s = p->backend;
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
    VkPipelineLayout layout =
        optics_gfx_graphics_pipeline_vk_layout(casting ? s->cast : s->colors[0][0]);
    uint32_t width = casting ? p->depth_size : p->width;
    uint32_t height = casting ? p->depth_size : p->height;
    optics_gfx_frame_set_viewport(f, &(optics_gfx_frame_set_viewport_opts){.width = (float)width,
                                                                           .height = (float)height,
                                                                           .max_depth = 1.0f});
    optics_gfx_frame_set_scissor(
        f, &(optics_gfx_frame_set_scissor_opts){.width = width, .height = height});

    /* Compatible layouts keep the projection and texture sets valid across
     * color pipeline switches. The shared clip transform is pushed once. */
    const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    if (p->depth_size || p->fragment_count)
        vkCmdPushConstants(cmd, layout, stages, push_bytes, projection_bytes,
                           pass->depth_from_clip);
    if (!casting && p->depth_size)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1,
                                &s->projection.set, 0, nullptr);
    if (!casting && instances->size) {
        VkDeviceSize offset = instances->offset;
        VkBuffer buffer = optics_gfx_frame_vk_transient_buffer(f);
        vkCmdBindVertexBuffers(cmd, 1, 1, &buffer, &offset);
    }
    uint32_t next_instance = base_instance;
    const indexed_buffers *bound = nullptr;
    const optics_gfx_graphics_pipeline *bound_program = nullptr;
    const optics_gfx_indexed_texture *bound_texture = nullptr;
    for (uint32_t i = 0; i < pass->draw_count; ++i) {
        const optics_gfx_indexed_draw *draw = &pass->draws[i];
        if (casting) {
            if (!(draw->flags & OPTICS_GFX_INDEXED_CAST_DEPTH))
                continue;
        } else {
            if ((draw->flags & OPTICS_GFX_INDEXED_DEPTH_ONLY) ||
                ((draw->flags & OPTICS_GFX_INDEXED_OVERLAY) != 0) != overlay)
                continue;
        }
        const optics_gfx_graphics_pipeline *program =
            casting ? s->cast : s->colors[draw_blend_slot(draw->flags)][draw->fragment_index];
        if (bound_program != program) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              optics_gfx_graphics_pipeline_vk_pipeline(program));
            bound_program = program;
        }
        const indexed_buffers *b = draw->geometry->backend;
        if (bound != b) {
            VkBuffer vb = optics_gfx_buffer_vk_buffer(b->vertices);
            VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &offset);
            vkCmdBindIndexBuffer(cmd, optics_gfx_buffer_vk_buffer(b->indices), 0,
                                 VK_INDEX_TYPE_UINT32);
            bound = b;
        }
        const optics_gfx_indexed_texture *texture = draw->texture ? draw->texture : s->white;
        if (bound_texture != texture) {
            VkDescriptorSet set = optics_gfx_vk_indexed_texture_set(texture);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0,
                                    nullptr);
            bound_texture = texture;
        }
        vkCmdPushConstants(cmd, layout, stages, 0, push_bytes,
                           (const unsigned char *)draw +
                               offsetof(optics_gfx_indexed_draw, transform));
        uint32_t instance = !casting && draw->fragment_index ? next_instance++ : 0;
        vkCmdDrawIndexed(cmd, draw->geometry->index_count, 1, 0, 0, instance);
    }
}

optics_gfx_result optics_gfx_backend_draw_indexed(optics_gfx_frame *f,
                                                  const optics_gfx_indexed_pass *pass) {
    const optics_gfx_indexed_pipeline *p = pass->pipeline;
    /* A batch opened after begin_frame may still hold the immutable
     * uploads. Leave the caller's nested batch intact for flush and retry. */
    if (atomic_load_explicit(&p->device->upload_batch_open, memory_order_acquire))
        return OPTICS_GFX_ERROR_INVALID_STATE;
    const indexed_state *s = p->backend;
    optics_gfx_transient instances = {};
    uint32_t main_instances = 0;
    optics_gfx_result r = collect_instances(f, pass, &instances, &main_instances);
    if (r != OPTICS_GFX_OK)
        return r;
    bool has_overlay = false;
    for (uint32_t i = 0; i < pass->draw_count; ++i) {
        if (pass->draws[i].flags & OPTICS_GFX_INDEXED_OVERLAY) {
            has_overlay = true;
            break;
        }
    }
    if (p->depth_size) {
        VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
        optics_gfx_vk_cmd_begin_label(p->device, cmd, "indexed projection");
        optics_gfx_vk_projection_begin(cmd, &s->projection, p->depth_size);
        record_draws(f, pass, INDEXED_STAGE_CAST, &instances, 0);
        optics_gfx_vk_projection_end(cmd, &s->projection);
        optics_gfx_vk_cmd_end_label(p->device, cmd);
    }
    optics_gfx_vec4 clear = {pass->clear[0], pass->clear[1], pass->clear[2], 1.0f};
    if (s->encode_srgb) {
        clear.x = optics_gfx_srgb_encode(clear.x);
        clear.y = optics_gfx_srgb_encode(clear.y);
        clear.z = optics_gfx_srgb_encode(clear.z);
    }
    const optics_gfx_pass_attachment color = {
        .format = optics_gfx_format_to_vk(p->format),
        .load_op = OPTICS_GFX_LOAD_CLEAR,
        .store_op = OPTICS_GFX_STORE_STORE,
        .clear_color = clear,
    };
    const optics_gfx_pass_depth_attachment depth = {
        .view = optics_gfx_target_vk_view(s->depth),
        .format = VK_FORMAT_D32_SFLOAT,
        .load_op = OPTICS_GFX_LOAD_CLEAR,
        .store_op = OPTICS_GFX_STORE_DONT_CARE,
        .clear_depth = 1.0f,
    };
    const optics_gfx_pass_desc desc = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &color,
        .depth = &depth,
        .label = "indexed",
    };
    optics_gfx_frame_prepare_target(f, s->depth);
    if (f->target_error != OPTICS_GFX_OK)
        return f->target_error;
    optics_gfx_frame_begin_pass(f, &desc);
    record_draws(f, pass, INDEXED_STAGE_MAIN, &instances, 0);
    optics_gfx_frame_end_pass(f);
    if (has_overlay) {
        const optics_gfx_pass_attachment overlay_color = {
            .format = optics_gfx_format_to_vk(p->format),
            .load_op = OPTICS_GFX_LOAD_LOAD,
            .store_op = OPTICS_GFX_STORE_STORE,
        };
        const optics_gfx_pass_desc overlay_desc = {
            .type = OPTICS_GFX_TYPE_PASS_DESC,
            .color_attachment_count = 1,
            .color_attachments = &overlay_color,
            .depth = &depth,
            .label = "indexed overlay",
        };
        optics_gfx_frame_begin_pass(f, &overlay_desc);
        record_draws(f, pass, INDEXED_STAGE_OVERLAY, &instances, main_instances);
        optics_gfx_frame_end_pass(f);
    }
    return OPTICS_GFX_OK;
}
