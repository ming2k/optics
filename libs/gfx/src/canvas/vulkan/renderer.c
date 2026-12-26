/*
 * Canvas renderer — pipelines, shader modules, draw submission.
 */
#include "renderer.h"
#include "../../compute/internal.h"
#include "../../vulkan/device.h"
#include "../../vulkan/spirv.h"
#include "../backend.h"

#include <stdalign.h>
#include <string.h>

/* Static guard so any growth of optics_gfx_canvas_push fails to compile if
 * it would exceed the device-wide budget. Bump
 * OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES (and re-evaluate Vulkan-minimum
 * compatibility) when this triggers. */
static_assert(sizeof(optics_gfx_canvas_push) <= OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES,
              "optics_gfx_canvas_push exceeds OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES");

/* Baked SPIR-V bytecode via C23 #embed. */
alignas(uint32_t) static const unsigned char canvas_solid_vert_spv[] = {
#embed "canvas_solid.vert.spv"
};
alignas(uint32_t) static const unsigned char canvas_solid_frag_spv[] = {
#embed "canvas_solid.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_gradient_frag_spv[] = {
#embed "canvas_gradient.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_image_frag_spv[] = {
#embed "canvas_image.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_glyph_frag_spv[] = {
#embed "canvas_glyph.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_sdf_vert_spv[] = {
#embed "canvas_sdf.vert.spv"
};
alignas(uint32_t) static const unsigned char canvas_sdf_frag_spv[] = {
#embed "canvas_sdf.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_output_vert_spv[] = {
#embed "canvas_output.vert.spv"
};
alignas(uint32_t) static const unsigned char canvas_output_frag_spv[] = {
#embed "canvas_output.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_vector_frag_spv[] = {
#embed "canvas_vector.frag.spv"
};
alignas(uint32_t) static const unsigned char canvas_tile_clear_comp_spv[] = {
#embed "canvas_tile_clear.comp.spv"
};
alignas(uint32_t) static const unsigned char canvas_tile_bin_count_comp_spv[] = {
#embed "canvas_tile_bin_count.comp.spv"
};
alignas(uint32_t) static const unsigned char canvas_tile_bin_scatter_comp_spv[] = {
#embed "canvas_tile_bin_scatter.comp.spv"
};
alignas(uint32_t) static const unsigned char canvas_tile_scan_offsets_comp_spv[] = {
#embed "canvas_tile_scan_offsets.comp.spv"
};
alignas(uint32_t) static const unsigned char canvas_tile_scan_backdrop_comp_spv[] = {
#embed "canvas_tile_scan_backdrop.comp.spv"
};

OPTICS_GFX_ASSERT_SPV_SIZE(canvas_solid_vert_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_solid_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_gradient_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_image_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_glyph_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_sdf_vert_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_sdf_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_output_vert_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_output_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_vector_frag_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_tile_clear_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_tile_bin_count_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_tile_bin_scatter_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_tile_scan_offsets_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(canvas_tile_scan_backdrop_comp_spv);

/* ------------------------------------------------------------------ */
/*  Pipeline                                                          */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  Device-cached pipeline (format, samples, and stencil contract)    */
/*                                                                    */
/*  optics_gfx_canvas_create previously built a fresh VkPipeline per        */
/*  canvas (~ms each). With multiple short-lived canvases (typical    */
/*  for gfx-ui-style UIs) that cost added up. The pipeline depends   */
/*  only on (color_format, samples, stencil contract), so we cache it */
/*  and share it across canvases. Pipelines outlive any individual    */
/*  canvas; the device's canvas_state_destroy hook frees them.        */
/* ------------------------------------------------------------------ */

#define CANVAS_PIPELINE_CACHE_CAP 8
#define CANVAS_BLEND_VARIANT_COUNT 4 /* SRC_OVER, SRC, PLUS, MULTIPLY */

static int canvas_blend_variant(optics_gfx_blend_mode b) {
    if ((unsigned)b < CANVAS_BLEND_VARIANT_COUNT)
        return (int)b;
    return 0; /* unknown blends fall back to SRC_OVER */
}

typedef struct canvas_cache_entry {
    VkFormat color_format; /* VK_FORMAT_UNDEFINED = unused slot */
    VkPipelineLayout layout;
    VkPipeline pipelines[CANVAS_PIPE_COUNT][CANVAS_BLEND_VARIANT_COUNT];
} canvas_cache_entry;

typedef struct canvas_module_state {
    optics_gfx_platform_mutex lock;
    canvas_cache_entry entries[CANVAS_PIPELINE_CACHE_CAP];
    optics_gfx_compute_pipeline *tile_pipes[CANVAS_TILE_PIPE_COUNT];
} canvas_module_state;

static void canvas_state_destroy(optics_gfx_device *d) {
    canvas_module_state *st = d->canvas_state;
    if (!st)
        return;
    for (uint32_t i = 0; i < CANVAS_TILE_PIPE_COUNT; ++i) {
        if (st->tile_pipes[i])
            optics_gfx_compute_pipeline_release(st->tile_pipes[i]);
    }
    for (uint32_t i = 0; i < CANVAS_PIPELINE_CACHE_CAP; ++i) {
        canvas_cache_entry *e = &st->entries[i];
        for (uint32_t k = 0; k < CANVAS_PIPE_COUNT; ++k)
            for (uint32_t b = 0; b < CANVAS_BLEND_VARIANT_COUNT; ++b)
                if (e->pipelines[k][b])
                    optics_gfx_vk_pipeline_object_destroyed(d, e->pipelines[k][b]);
        optics_gfx_vk_layout_object_destroyed(d, e->layout);
    }
    optics_gfx_platform_mutex_destroy(&st->lock);
    optics_gfx_internal_free(d, st);
    d->canvas_state = nullptr;
    d->canvas_state_destroy = nullptr;
}

static void *canvas_state_get_or_init(optics_gfx_device *d) {
    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    canvas_module_state *published = d->canvas_state;
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);
    if (published)
        return published;

    canvas_module_state *candidate = optics_gfx_internal_alloc(d, sizeof(*candidate));
    if (!candidate)
        return nullptr;
    if (!optics_gfx_platform_mutex_init(&candidate->lock)) {
        optics_gfx_internal_free(d, candidate);
        return nullptr;
    }

    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    if (!d->canvas_state) {
        d->canvas_state = candidate;
        d->canvas_state_destroy = canvas_state_destroy;
        published = candidate;
        candidate = nullptr;
    } else {
        published = d->canvas_state;
    }
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);

    if (candidate) {
        optics_gfx_platform_mutex_destroy(&candidate->lock);
        optics_gfx_internal_free(d, candidate);
    }
    return published;
}

static optics_gfx_result build_canvas_pipeline(optics_gfx_device *device, VkFormat color_format,
                                               canvas_pipe_id id, optics_gfx_blend_mode blend,
                                               VkPipelineLayout layout, VkPipeline *out_pipeline);

static optics_gfx_result build_canvas_layout(optics_gfx_device *device,
                                             VkPipelineLayout *out_layout) {
    /* Pipeline layout shared by every canvas pipeline. Push constants
     * cover the worst case (gradient block — solid only reads the
     * first 24 bytes). Bindless set at slot 0. */
    VkDescriptorSetLayout bindless = device->bindless.layout;
    VkPushConstantRange push = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = sizeof(optics_gfx_canvas_push),
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &bindless,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    };
    /* The caller stores into a cache entry, so a failed create must not leave an
     * undefined handle there: assign only on success (Vulkan leaves the output
     * handle undefined on failure). */
    VkPipelineLayout created = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(device->device, &plci, nullptr, &created) != VK_SUCCESS) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "canvas pipeline layout failed");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    *out_layout = created;
    /* One layout serves every canvas pipeline and blend variant of a cache entry,
     * so it is counted here — once per created object. Counting it in the
     * per-pipeline builder would acquire one layout many times over. */
    optics_gfx_vk_layout_object_created(device, *out_layout);
    return OPTICS_GFX_OK;
}

/* Returns the cached layout for this format (always set) plus the
 * pipeline for the requested internal id + blend mode (built lazily).
 * Pipelines are owned by the device. */
optics_gfx_result get_canvas_pipeline_id(optics_gfx_device *device, VkFormat color_format,
                                         canvas_pipe_id id, optics_gfx_blend_mode blend,
                                         VkPipelineLayout *out_layout, VkPipeline *out_pipeline) {
    int blend_variant = canvas_blend_variant(blend);
    if (id < 0 || id >= CANVAS_PIPE_COUNT) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid canvas pipeline id");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    canvas_module_state *st = canvas_state_get_or_init(device);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    optics_gfx_platform_mutex_lock(&st->lock);
    canvas_cache_entry *slot = nullptr;

    /* Locate or open a slot for this format. */
    for (uint32_t i = 0; i < CANVAS_PIPELINE_CACHE_CAP; ++i) {
        if (st->entries[i].color_format == color_format) {
            slot = &st->entries[i];
            break;
        }
    }
    if (!slot) {
        for (uint32_t i = 0; i < CANVAS_PIPELINE_CACHE_CAP; ++i) {
            if (st->entries[i].color_format == VK_FORMAT_UNDEFINED) {
                slot = &st->entries[i];
                break;
            }
        }
        if (!slot) {
            optics_gfx_platform_mutex_unlock(&st->lock);
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "canvas pipeline cache full");
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
        }
        slot->color_format = color_format;
    }

    if (!slot->layout) {
        optics_gfx_result r = build_canvas_layout(device, &slot->layout);
        if (r != OPTICS_GFX_OK) {
            optics_gfx_platform_mutex_unlock(&st->lock);
            return r;
        }
    }
    *out_layout = slot->layout;

    if (!slot->pipelines[id][blend_variant]) {
        optics_gfx_result r = build_canvas_pipeline(device, color_format, id, blend, slot->layout,
                                                    &slot->pipelines[id][blend_variant]);
        if (r != OPTICS_GFX_OK) {
            optics_gfx_platform_mutex_unlock(&st->lock);
            return r;
        }
    }
    *out_pipeline = slot->pipelines[id][blend_variant];
    optics_gfx_platform_mutex_unlock(&st->lock);
    return OPTICS_GFX_OK;
}

optics_gfx_result
canvas_get_tile_compute_pipelines(optics_gfx_device *device,
                                  optics_gfx_compute_pipeline *out[CANVAS_TILE_PIPE_COUNT]) {
    if (!device || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    canvas_module_state *st = canvas_state_get_or_init(device);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    const struct {
        const unsigned char *bytes;
        size_t size;
        uint32_t push_bytes;
    } defs[CANVAS_TILE_PIPE_COUNT] = {
        [CANVAS_TILE_PIPE_CLEAR] = {canvas_tile_clear_comp_spv, sizeof(canvas_tile_clear_comp_spv),
                                    sizeof(uint64_t)},
        [CANVAS_TILE_PIPE_BIN_COUNT] = {canvas_tile_bin_count_comp_spv,
                                        sizeof(canvas_tile_bin_count_comp_spv), sizeof(uint64_t)},
        [CANVAS_TILE_PIPE_SCAN_OFFSETS] = {canvas_tile_scan_offsets_comp_spv,
                                           sizeof(canvas_tile_scan_offsets_comp_spv),
                                           sizeof(uint64_t)},
        [CANVAS_TILE_PIPE_SCAN_BACKDROP] = {canvas_tile_scan_backdrop_comp_spv,
                                            sizeof(canvas_tile_scan_backdrop_comp_spv),
                                            sizeof(uint64_t)},
        [CANVAS_TILE_PIPE_BIN_SCATTER] = {canvas_tile_bin_scatter_comp_spv,
                                          sizeof(canvas_tile_bin_scatter_comp_spv),
                                          sizeof(uint64_t)},
    };

    optics_gfx_platform_mutex_lock(&st->lock);
    for (uint32_t i = 0; i < CANVAS_TILE_PIPE_COUNT; ++i) {
        if (!st->tile_pipes[i]) {
            optics_gfx_compute_pipeline_desc desc = {
                .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                .spirv = (const uint32_t *)defs[i].bytes,
                .spirv_word_count = defs[i].size / sizeof(uint32_t),
                .push_constant_bytes = defs[i].push_bytes,
            };
            optics_gfx_result r =
                optics_gfx_compute_pipeline_create(device, &desc, &st->tile_pipes[i]);
            if (r != OPTICS_GFX_OK) {
                optics_gfx_platform_mutex_unlock(&st->lock);
                return r;
            }
            optics_gfx_compute_pipeline_make_device_weak(st->tile_pipes[i]);
        }
        out[i] = st->tile_pipes[i];
    }
    optics_gfx_platform_mutex_unlock(&st->lock);
    return OPTICS_GFX_OK;
}

static optics_gfx_result build_canvas_pipeline(optics_gfx_device *device, VkFormat color_format,
                                               canvas_pipe_id id, optics_gfx_blend_mode blend,
                                               VkPipelineLayout layout, VkPipeline *out_pipeline) {
    VkDevice d = device->device;

    const uint32_t *vert_spv = (const uint32_t *)canvas_solid_vert_spv;
    size_t vert_spv_bytes = sizeof(canvas_solid_vert_spv);
    const uint32_t *frag_spv = (const uint32_t *)canvas_solid_frag_spv;
    size_t frag_spv_bytes = sizeof(canvas_solid_frag_spv);
    switch (id) {
    case CANVAS_PIPE_GRADIENT:
        frag_spv = (const uint32_t *)canvas_gradient_frag_spv;
        frag_spv_bytes = sizeof(canvas_gradient_frag_spv);
        break;
    case CANVAS_PIPE_IMAGE:
        frag_spv = (const uint32_t *)canvas_image_frag_spv;
        frag_spv_bytes = sizeof(canvas_image_frag_spv);
        break;
    case CANVAS_PIPE_GLYPH:
        frag_spv = (const uint32_t *)canvas_glyph_frag_spv;
        frag_spv_bytes = sizeof(canvas_glyph_frag_spv);
        break;
    case CANVAS_PIPE_SDF:
        vert_spv = (const uint32_t *)canvas_sdf_vert_spv;
        vert_spv_bytes = sizeof(canvas_sdf_vert_spv);
        frag_spv = (const uint32_t *)canvas_sdf_frag_spv;
        frag_spv_bytes = sizeof(canvas_sdf_frag_spv);
        break;
    case CANVAS_PIPE_VECTOR:
        frag_spv = (const uint32_t *)canvas_vector_frag_spv;
        frag_spv_bytes = sizeof(canvas_vector_frag_spv);
        break;
    case CANVAS_PIPE_OUTPUT:
        /* ADR-0069 output transform: fullscreen-triangle vertex stage,
         * no vertex pulling. */
        vert_spv = (const uint32_t *)canvas_output_vert_spv;
        vert_spv_bytes = sizeof(canvas_output_vert_spv);
        frag_spv = (const uint32_t *)canvas_output_frag_spv;
        frag_spv_bytes = sizeof(canvas_output_frag_spv);
        break;
    default:
        break; /* CANVAS_PIPE_SOLID uses the solid frag */
    }

    /* Created and destroyed in this function on purpose: a VkShaderModule is a
     * temporary whose only job is to feed vkCreateGraphicsPipelines, so it has no
     * drain point and therefore no ledger row. */
    VkShaderModuleCreateInfo smv = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vert_spv_bytes,
        .pCode = vert_spv,
    };
    VkShaderModuleCreateInfo smf = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_spv_bytes,
        .pCode = frag_spv,
    };
    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule fs = VK_NULL_HANDLE;
    if (vkCreateShaderModule(d, &smv, nullptr, &vs) != VK_SUCCESS)
        vs = VK_NULL_HANDLE;
    if (vs && vkCreateShaderModule(d, &smf, nullptr, &fs) != VK_SUCCESS)
        fs = VK_NULL_HANDLE;
    if (!vs || !fs) {
        if (vs)
            vkDestroyShaderModule(d, vs, nullptr);
        if (fs)
            vkDestroyShaderModule(d, fs, nullptr);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "canvas shader module failed");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vs,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fs,
         .pName = "main"},
    };

    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    /* Blend state. SRC_OVER is the default premultiplied-over composite;
     * the other modes are the standard canvas / PDF separable blend modes
     * expressed via fixed-function blend (per ADR-0008 / canvas blend).
     * OUTPUT (ADR-0069) blits the resolved intermediate verbatim; blending
     * must stay off or the destination would bleed through the encode. */
    VkPipelineColorBlendAttachmentState ba = {
        .blendEnable = id == CANVAS_PIPE_OUTPUT ? VK_FALSE : VK_TRUE,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    switch (blend) {
    default:
    case OPTICS_GFX_BLEND_SRC_OVER:
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    case OPTICS_GFX_BLEND_SRC:
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        break;
    case OPTICS_GFX_BLEND_PLUS:
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case OPTICS_GFX_BLEND_MULTIPLY:
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    }
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &ba,
    };
    VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = sizeof(dyn_states) / sizeof(dyn_states[0]),
        .pDynamicStates = dyn_states,
    };

    VkPipelineRenderingCreateInfo prci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &prci,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = layout,
    };

    /* Created into a local: the caller stores into a cache entry, and a failed
     * create must not leave an undefined handle there (nor a phantom in the
     * object row). */
    VkPipeline created_pipeline = VK_NULL_HANDLE;
    optics_gfx_device_vk_pipeline_cache_lock(device);
    VkResult vr =
        vkCreateGraphicsPipelines(d, device->pipeline_cache, 1, &gpci, nullptr, &created_pipeline);
    optics_gfx_device_vk_pipeline_cache_unlock(device);
    vkDestroyShaderModule(d, vs, nullptr);
    vkDestroyShaderModule(d, fs, nullptr);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "canvas pipeline failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* Canvas pipelines are created directly rather than through the public
     * factory, so they cross the same accounting chokepoint here: the row is only
     * total if every VkPipeline gfx owns is in it. */
    *out_pipeline = created_pipeline;
    optics_gfx_vk_pipeline_object_created(device, *out_pipeline);
    return OPTICS_GFX_OK;
}
