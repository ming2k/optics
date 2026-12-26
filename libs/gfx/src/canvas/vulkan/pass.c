/* Attachments and pass replay. Tile compute runs before rendering, and
 * only the pass's disjoint write areas are encoded to the destination. */
#include "../../vulkan/frame.h"
#include "../../vulkan/image_internal.h"
#include "../damage.h"
#include "backend.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Owned attachments (working-space linear intermediate)             */
/* ------------------------------------------------------------------ */

/* Release an owned attachment through the device retire queue. A previous
 * extent's image may still be referenced by batches in flight on the
 * graphics queue (a resize during recording swaps the attachment while an
 * earlier frame reads it), and optics_gfx_canvas_release runs while the surface's
 * frames are in flight; destroying the VkImage inline can fault the engine
 * mid-batch. Retiring defers destruction until the queue provably passed
 * every referencing batch — no wait, no stall. */
static void owned_image_destroy(optics_gfx_canvas *c, canvas_owned_image *owned) {
    optics_gfx_device *d = c->device;
    if (owned->view || owned->image || owned->alloc.memory) {
        optics_gfx_vk_image_parts parts = OPTICS_GFX_VK_IMAGE_PARTS_INIT;
        parts.image = owned->image;
        parts.view = owned->view;
        parts.alloc = owned->alloc;
        parts.bindless = owned->bindless;
        optics_gfx_device_retire_image(d, &parts);
    }
    *owned = (canvas_owned_image){};
    owned->bindless = OPTICS_GFX_BINDLESS_INVALID;
}

void canvas_vk_attachments_destroy(optics_gfx_canvas *c, canvas_attachment_set *attachments) {
    owned_image_destroy(c, &attachments->linear);
}

/* ADR-0069: the per-slot working-space intermediate. RGBA16F, single
 * sample, sampled by the output pass — hence a bindless handle and a
 * tracked layout (COLOR_ATTACHMENT_OPTIMAL while a pass records into
 * it, SHADER_READ_ONLY_OPTIMAL in between). */
bool canvas_vk_linear_ensure(optics_gfx_canvas *c, canvas_attachment_set *attachments, uint32_t w,
                             uint32_t h) {
    canvas_owned_image *owned = &attachments->linear;
    if (w == 0 || h == 0)
        return false;
    if (owned->view && owned->extent.width == w && owned->extent.height == h)
        return true;

    owned_image_destroy(c, owned);

    optics_gfx_device *d = c->device;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = OPTICS_GFX_CANVAS_LINEAR_FORMAT,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &owned->image,
                                  &owned->alloc) != OPTICS_GFX_OK) {
        return false;
    }
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = owned->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = OPTICS_GFX_CANVAS_LINEAR_FORMAT,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    if (vkCreateImageView(d->device, &ivci, nullptr, &owned->view) != VK_SUCCESS) {
        owned_image_destroy(c, owned);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "canvas linear view failed");
        return false;
    }
    if (optics_gfx_bindless_register_image(d, owned->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           &owned->bindless) != OPTICS_GFX_OK) {
        owned_image_destroy(c, owned);
        return false;
    }
    owned->extent = (VkExtent2D){w, h};
    owned->format = OPTICS_GFX_CANVAS_LINEAR_FORMAT;
    owned->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

/* Target attachment buckets round a requested extent up to a multiple of
 * this many pixels. An animation that grows or shrinks its capture a few
 * pixels per frame then hits one pooled entry instead of thrashing
 * vkCreateImage through the LRU tail; the render area still clamps the
 * pass to the true extent. 128 keeps bucket count small (a 4K-wide
 * animation sweeps ≤17 buckets per axis) while wasting at most ~127px of
 * an intermediate's edge. */
#define OPTICS_GFX_CANVAS_TARGET_BUCKET 128

static uint32_t bucket_up(uint32_t v) {
    return (v + (OPTICS_GFX_CANVAS_TARGET_BUCKET - 1)) &
           ~(uint32_t)(OPTICS_GFX_CANVAS_TARGET_BUCKET - 1);
}

static canvas_attachment_set *target_attachments_get(optics_gfx_canvas *c, uint32_t slot,
                                                     uint32_t w, uint32_t h) {
    optics_gfx_vk_canvas *v = vkc(c);
    if (slot >= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        return nullptr;
    canvas_target_slot *ts = &v->target_slots[slot];
    ts->use_counter++;
    uint64_t now = ts->use_counter;
    /* Entries are bucketed, so an exact bucket match serves every extent
     * inside it — an animation sweeping its capture size a few pixels per
     * frame keeps hitting the same entry instead of churning the LRU tail. */
    uint32_t bw = bucket_up(w), bh = bucket_up(h);

    for (uint32_t i = 0; i < ts->count; ++i) {
        if (ts->entries[i].width == bw && ts->entries[i].height == bh) {
            ts->entries[i].last_used_serial = now;
            return &ts->entries[i].attachments;
        }
    }

    if (ts->count < OPTICS_GFX_CANVAS_TARGET_ATTACHMENT_CAP) {
        uint32_t idx = ts->count++;
        canvas_target_attachment_entry *entry = &ts->entries[idx];
        *entry = (canvas_target_attachment_entry){};
        entry->attachments.linear.bindless = OPTICS_GFX_BINDLESS_INVALID;
        entry->width = bw;
        entry->height = bh;
        entry->last_used_serial = now;
        return &entry->attachments;
    }

    uint32_t lru_idx = 0;
    uint64_t oldest = ts->entries[0].last_used_serial;
    for (uint32_t i = 1; i < ts->count; ++i) {
        if (ts->entries[i].last_used_serial < oldest) {
            oldest = ts->entries[i].last_used_serial;
            lru_idx = i;
        }
    }

    canvas_target_attachment_entry *lru = &ts->entries[lru_idx];
    canvas_vk_attachments_destroy(c, &lru->attachments);
    *lru = (canvas_target_attachment_entry){};
    lru->attachments.linear.bindless = OPTICS_GFX_BINDLESS_INVALID;
    lru->width = bw;
    lru->height = bh;
    lru->last_used_serial = now;
    return &lru->attachments;
}

/* ------------------------------------------------------------------ */
/*  Pass envelope                                                     */
/* ------------------------------------------------------------------ */

static void unpack_clear(const optics_gfx_color *clear, optics_gfx_vec4 *out) {
    *out = (optics_gfx_vec4){0, 0, 0, 0};
    if (!clear)
        return;
    /* ADR-0069: the clear value clears the linear intermediate, so it is
     * decoded to the working space here (premultiplied linear). */
    *out = optics_gfx_color_to_linear(*clear);
}

static void image_barrier2(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                           VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                           VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access,
                           VkImageLayout old_layout, VkImageLayout new_layout) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .image = image,
        .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1},
    };
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                           .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cmd, &di);
}

/* Colour-aspect shorthand for the common case. */
static void color_barrier2(VkCommandBuffer cmd, VkImage image, VkPipelineStageFlags2 src_stage,
                           VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                           VkAccessFlags2 dst_access, VkImageLayout old_layout,
                           VkImageLayout new_layout) {
    image_barrier2(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, src_stage, src_access, dst_stage,
                   dst_access, old_layout, new_layout);
}

static void mat3_to_push(const optics_gfx_mat3 *m, float out[3][4]) {
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row)
            out[col][row] = m->m[col * 3 + row];
        out[col][3] = 0.0f;
    }
}

static bool mat3_is_identity(const optics_gfx_mat3 *m) {
    return fabsf(m->m[0] - 1.0f) < 1e-6f && fabsf(m->m[1]) < 1e-6f && fabsf(m->m[2]) < 1e-6f &&
           fabsf(m->m[3]) < 1e-6f && fabsf(m->m[4] - 1.0f) < 1e-6f && fabsf(m->m[5]) < 1e-6f &&
           fabsf(m->m[6]) < 1e-6f && fabsf(m->m[7]) < 1e-6f && fabsf(m->m[8] - 1.0f) < 1e-6f;
}

/* Record the output-transform blits for a pass's disjoint damage rectangles
 * (ADR-0069, ADR-0149) inside a single Dynamic Rendering pass. `push->flags`
 * picks the direction: encode (intermediate -> destination, the end_pass tail)
 * or decode (destination -> intermediate, the LOAD seed).
 * dest_view == VK_NULL_HANDLE targets the frame's render image.
 *
 * Issuing all `area_count` scissored draws inside one pass rather than opening
 * a separate render pass per rectangle avoids `OPTICS_GFX_LOAD_DONT_CARE` tile
 * clobbering when two damage rectangles share a GPU tile during the decode
 * seed, and eliminates inter-pass write-after-write hazards during encode. */
static void record_output_blits(optics_gfx_canvas *c, VkImageView dest_view, VkFormat dest_format,
                                const optics_gfx_recti *areas, uint32_t area_count,
                                const optics_gfx_output_push *push) {
    if (!areas || area_count == 0)
        return;

    int32_t min_x = areas[0].x;
    int32_t min_y = areas[0].y;
    int32_t max_x = areas[0].x + (int32_t)areas[0].w;
    int32_t max_y = areas[0].y + (int32_t)areas[0].h;
    for (uint32_t i = 1; i < area_count; i++) {
        const int32_t x0 = areas[i].x;
        const int32_t y0 = areas[i].y;
        const int32_t x1 = areas[i].x + (int32_t)areas[i].w;
        const int32_t y1 = areas[i].y + (int32_t)areas[i].h;
        if (x0 < min_x)
            min_x = x0;
        if (y0 < min_y)
            min_y = y0;
        if (x1 > max_x)
            max_x = x1;
        if (y1 > max_y)
            max_y = y1;
    }
    if (max_x <= min_x || max_y <= min_y)
        return;

    optics_gfx_vk_canvas *v = vkc(c);
    VkPipelineLayout layout;
    VkPipeline pipeline;
    if (get_canvas_pipeline_id(c->device, dest_format, CANVAS_PIPE_OUTPUT,
                               OPTICS_GFX_BLEND_SRC_OVER, &layout, &pipeline) != OPTICS_GFX_OK) {
        if (c->pass_error == OPTICS_GFX_OK)
            c->pass_error = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        return;
    }

    optics_gfx_pass_attachment att = {
        .view = dest_view,
        .format = dest_format,
        /* Encode preserves untouched gaps between multiple disjoint `areas`;
         * a single area equals the pass renderArea and is fully overwritten
         * with blend disabled, so LOAD_DONT_CARE avoids reading the prior
         * scanout image (23.6 MB at 3072x1920). Decode likewise overwrites. */
        .load_op = ((push->flags & OPTICS_GFX_OUTPUT_F_DECODE) || area_count == 1u)
                       ? OPTICS_GFX_LOAD_DONT_CARE
                       : OPTICS_GFX_LOAD_LOAD,
        .store_op = OPTICS_GFX_STORE_STORE,
    };
    optics_gfx_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &att,
        .width = (uint32_t)(max_x - min_x),
        .height = (uint32_t)(max_y - min_y),
        .render_offset_x = min_x,
        .render_offset_y = min_y,
    };
    optics_gfx_frame_begin_pass(c->frame, &pass);

    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(c->frame);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkDescriptorSet bindless = optics_gfx_device_bindless_set(c->device);
    if (bindless != VK_NULL_HANDLE)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &bindless, 0,
                                nullptr);
    VkViewport vp = {.x = 0.0f,
                     .y = 0.0f,
                     .width = (float)c->fb_width,
                     .height = (float)c->fb_height,
                     .minDepth = 0.0f,
                     .maxDepth = 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(*push), push);
    for (uint32_t i = 0; i < area_count; i++) {
        VkRect2D sc = {.offset = {areas[i].x, areas[i].y}, .extent = {areas[i].w, areas[i].h}};
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        c->recorded_draws++;
    }
    optics_gfx_frame_end_pass(c->frame);
    v->bound_pipeline = VK_NULL_HANDLE; /* the blit clobbered the canvas binding */
}

optics_gfx_result canvas_vk_begin_pass(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                       optics_gfx_frame *f, optics_gfx_image *target,
                                       const canvas_pass_config *config) {
    (void)self;
    optics_gfx_vk_canvas *v = vkc(c);

    optics_gfx_surface_info info;
    optics_gfx_surface_get_info(c->surface, &info);
    uint32_t w = target ? target->width : info.width;
    uint32_t h = target ? target->height : info.height;
    /* Keep the config for end_pass (per-rect clear/draw/encode) and for submit
     * (per-draw scissor). Resolve the pairwise-disjoint damage rectangles once
     * here and derive `area` from them so LOAD seeding, renderArea, per-area
     * clear, draw clipping, and output encode always agree — even when
     * overlapping caller rectangles overflow OPTICS_GFX_DAMAGE_CAPACITY and
     * degrade to the full extent. */
    v->active_config = *config;
    v->pass_area_count =
        canvas_pass_areas(&v->active_config, w, h, v->pass_areas, OPTICS_GFX_DAMAGE_CAPACITY);
    if (v->pass_area_count == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "Canvas damage scope names no pixel of the target");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    int32_t min_x = v->pass_areas[0].x;
    int32_t min_y = v->pass_areas[0].y;
    int32_t max_x = v->pass_areas[0].x + (int32_t)v->pass_areas[0].w;
    int32_t max_y = v->pass_areas[0].y + (int32_t)v->pass_areas[0].h;
    for (uint32_t i = 1; i < v->pass_area_count; ++i) {
        const int32_t x0 = v->pass_areas[i].x;
        const int32_t y0 = v->pass_areas[i].y;
        const int32_t x1 = v->pass_areas[i].x + (int32_t)v->pass_areas[i].w;
        const int32_t y1 = v->pass_areas[i].y + (int32_t)v->pass_areas[i].h;
        if (x0 < min_x)
            min_x = x0;
        if (y0 < min_y)
            min_y = y0;
        if (x1 > max_x)
            max_x = x1;
        if (y1 > max_y)
            max_y = y1;
    }
    const optics_gfx_recti area = {min_x, min_y, (uint32_t)(max_x - min_x),
                                   (uint32_t)(max_y - min_y)};
    if (v->pass_area_count == 1 && area.x == 0 && area.y == 0 && area.w == w && area.h == h) {
        /* Degraded or naturally full-extent pass: mark active_config full so
         * canvas_damage_select never clips draws narrower than pass_areas[0]. */
        v->active_config.damage.rects = nullptr;
        v->active_config.damage.count = 0;
    }
    v->pass_clear_per_area = false;
    v->color_format =
        target ? optics_gfx_format_to_vk(target->format) : optics_gfx_surface_vk_format(c->surface);
    if (v->color_format == VK_FORMAT_UNDEFINED)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    uint32_t slot = optics_gfx_frame_index(f);
    if (slot >= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    canvas_attachment_set *attachments =
        target ? target_attachments_get(c, slot, w, h) : &v->surface_attachments[slot];
    if (!attachments) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "canvas target attachment pool unavailable");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    v->active_attachments = attachments;

    /* Bucketed target pool (see target_attachments_get): the pooled
     * attachments — including the working-space intermediate — are sized
     * to the entry's bucket; the render area keeps every pass clamped to
     * the true extent and the output transform scales its sampling UV to
     * the written sub-rect. Surface passes keep the exact extent: the
     * intermediate is reallocated on swapchain resize either way. */
    uint32_t alloc_w = w, alloc_h = h;
    if (target) {
        alloc_w = bucket_up(w);
        alloc_h = bucket_up(h);
    }

    /* ADR-0069: every pass renders into the per-slot working-space
     * intermediate; the destination only sees pixels through the output
     * transform at end_pass. */
    if (!canvas_vk_linear_ensure(c, attachments, alloc_w, alloc_h)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "canvas linear intermediate unavailable");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    canvas_owned_image *linear = &attachments->linear;

    /* Destination colour space: what pixels are written in — the
     * negotiated surface space, or the display profile override
     * (ADR-0069 legacy-platform path) — or the render target's implied
     * content space: 16F targets are working-space linear, 8-bit targets
     * are sRGB content. */
    optics_gfx_color_space dest_space;
    if (target)
        dest_space = target->format == OPTICS_GFX_FORMAT_RGBA16_SFLOAT
                         ? (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SCRGB
                         : (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    else
        dest_space = c->surface->content_space;

    const optics_gfx_color_space working = OPTICS_GFX_COLOR_SPACE_SCRGB;
    optics_gfx_mat3 enc, dec;
    optics_gfx_color_space_transform_matrix(working, dest_space, &enc);
    optics_gfx_color_space_transform_matrix(dest_space, working, &dec);

    uint32_t encode_flags = mat3_is_identity(&enc) ? OPTICS_GFX_OUTPUT_F_IDENTITY_PRIMARIES : 0u;
    float dither_levels = 255.0f;
    if (v->color_format == VK_FORMAT_R16G16B16A16_SFLOAT) {
        encode_flags |= OPTICS_GFX_OUTPUT_F_NO_DITHER; /* float destination keeps full precision */
        dither_levels = 0.0f;
    } else if (v->color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
        dither_levels = 1023.0f;
    }

    v->out_encode = (optics_gfx_output_push){};
    mat3_to_push(&enc, v->out_encode.primaries);
    v->out_encode.image_handle = linear->bindless;
    v->out_encode.sampler_handle = optics_gfx_device_default_sampler_handle(c->device);
    v->out_encode.transfer = (uint32_t)dest_space.transfer;
    v->out_encode.flags = encode_flags;
    v->out_encode.gamma = dest_space.gamma;
    v->out_encode.dither_levels = dither_levels;
    /* BT.2408 graphics white by default; the surface's HDR desc wins. */
    float sdr_white = 203.0f;
    if (!target && c->surface->sdr_white_nits > 0.0f)
        sdr_white = c->surface->sdr_white_nits;
    v->out_encode.sdr_white_nits = sdr_white;
    v->out_encode.uv_scale[0] = (float)w / (float)alloc_w;
    v->out_encode.uv_scale[1] = (float)h / (float)alloc_h;

    v->out_decode = v->out_encode;
    mat3_to_push(&dec, v->out_decode.primaries);
    v->out_decode.flags = OPTICS_GFX_OUTPUT_F_DECODE | OPTICS_GFX_OUTPUT_F_NO_DITHER |
                          (mat3_is_identity(&dec) ? OPTICS_GFX_OUTPUT_F_IDENTITY_PRIMARIES : 0u);
    v->out_decode.image_handle = OPTICS_GFX_BINDLESS_INVALID; /* filled by the seed blit */
    /* The seed samples the destination (exact pass extent), not the
     * bucketed intermediate — no sub-rect scaling on that side. */
    v->out_decode.uv_scale[0] = 1.0f;
    v->out_decode.uv_scale[1] = 1.0f;
    v->out_area = area;
    v->active_slot = slot;
    /* fb size feeds the seed blit's viewport, so publish it before the
     * LOAD block (it is re-asserted with the rest of the pass state below). */
    c->fb_width = w;
    c->fb_height = h;

    optics_gfx_vec4 cc;
    unpack_clear(config->clear_color, &cc);

    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);

    /* Intermediate: sampled (or fresh) -> attachment. */
    color_barrier2(cmd, linear->image,
                   linear->layout == VK_IMAGE_LAYOUT_UNDEFINED
                       ? VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT
                       : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   linear->layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_2_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   linear->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    linear->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    /* LOAD passes: seed the intermediate with the destination's current
     * pixels, decoded into the working space (ADR-0069).
     *
     * ADR-0149: a damage-scoped pass seeds only the damage rectangles rather
     * than the whole bounding box. The pixels between them belong to other
     * widgets and are preserved by the encode step below — seeding them here
     * would cost a full-extent read for every regional update, and copying them
     * back would overwrite whatever else changed in the destination since. */
    if (!config->clear_color) {
        uint32_t src = OPTICS_GFX_BINDLESS_INVALID;
        if (target) {
            /* First use has undefined contents — nothing meaningful to
             * load, matching the legacy load-from-undefined behaviour. */
            if (target->current_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                src = target->bindless;
        } else {
            optics_gfx_surface *s = c->surface;
            VkImage img = optics_gfx_surface_render_image(s);
            VkImageLayout *layout = optics_gfx_surface_render_layout_slot(s);
            color_barrier2(cmd, img, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                           *layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            *layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            src = optics_gfx_surface_render_bindless(s);
        }
        if (src != OPTICS_GFX_BINDLESS_INVALID) {
            v->out_decode.image_handle = src;
            /* Seed the disjoint damage rectangles (ADR-0149) inside one pass.
             * An empty set means the whole extent, which is the single-rect case. */
            record_output_blits(c, linear->view, OPTICS_GFX_CANVAS_LINEAR_FORMAT, v->pass_areas,
                                v->pass_area_count, &v->out_decode);
            /* The seed's attachment writes must be visible to the main
             * pass's load-op read of the same image. */
            color_barrier2(
                cmd, linear->image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }
        if (!target) {
            optics_gfx_surface *s = c->surface;
            VkImage img = optics_gfx_surface_render_image(s);
            VkImageLayout *layout = optics_gfx_surface_render_layout_slot(s);
            color_barrier2(
                cmd, img, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            *layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
    }

    /* Single-sample 1x working-space intermediate with continuous analytic AA
     * (ADR-0116 / ADR-0120). When multiple disjoint damage rectangles leave an
     * untouched gap inside their bounding box, avoid LOAD_CLEAR over the entire
     * renderArea and instead clear only the disjoint rectangles with
     * vkCmdClearAttachments at pass start; end_pass only encodes those areas. */
    optics_gfx_load_op pass_load_op = OPTICS_GFX_LOAD_LOAD;
    if (config->clear_color) {
        uint64_t areas_px = 0;
        for (uint32_t i = 0; i < v->pass_area_count; ++i)
            areas_px += (uint64_t)v->pass_areas[i].w * (uint64_t)v->pass_areas[i].h;
        const uint64_t bbox_px = (uint64_t)area.w * (uint64_t)area.h;
        if (v->pass_area_count > 1 && areas_px < bbox_px) {
            pass_load_op = OPTICS_GFX_LOAD_DONT_CARE;
            v->pass_clear_per_area = true;
            v->pass_clear_color = cc;
        } else {
            pass_load_op = OPTICS_GFX_LOAD_CLEAR;
        }
    }
    optics_gfx_pass_attachment att = {
        .load_op = pass_load_op,
        .store_op = OPTICS_GFX_STORE_STORE,
        .clear_color = cc,
        .view = linear->view,
        .format = OPTICS_GFX_CANVAS_LINEAR_FORMAT,
    };

    if (target) {
        /* The target image is no longer rendered here — only sampled by the
         * seed (above) and written by the output transform at end_pass.
         * First use starts from UNDEFINED; later passes arrive in the
         * sampleable layout established by the preceding target pass. */
        if (target->current_layout != VK_IMAGE_LAYOUT_UNDEFINED &&
            target->current_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                            "canvas target is neither new nor sampleable before begin");
            return OPTICS_GFX_ERROR_INVALID_STATE;
        }
    }

    optics_gfx_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &att,
        /* The bounding box of the damage scope. The renderArea bounds the
         * load/store; the per-draw scissor narrows what is actually written. */
        .width = area.w,
        .height = area.h,
        .render_offset_x = area.x,
        .render_offset_y = area.y,
    };

    v->current_color_att = att;
    v->current_pass = pass;
    v->current_pass.color_attachments = &v->current_color_att;

    c->pass_active = true;
    f->canvas_pass_active = true;
    c->target_pass = (target != nullptr);
    c->target = target;
    c->fb_width = w;
    c->fb_height = h;
    v->active_slot = slot;
    c->states[0].scissor = area;

    v->layer_top = 0;
    v->ops_count = 0;
    v->sdf_instance_count = 0;
    v->tile_job_count = 0;
    v->pending_tile_job_idx = UINT32_MAX;
    v->bound_pipeline = VK_NULL_HANDLE;
    v->batch.pipeline = VK_NULL_HANDLE;
    v->batch.vertex_count = 0;
    v->batch.tile_job_idx = UINT32_MAX;
    v->batch.is_sdf = false;
    return OPTICS_GFX_OK;
}

static void begin_replay_pass_state(optics_gfx_canvas *c, optics_gfx_vk_canvas *v,
                                    VkCommandBuffer cmd, VkPipeline *cur_pipe, bool *has_scissor) {
    VkViewport vp = {.x = 0.0f,
                     .y = 0.0f,
                     .width = (float)c->fb_width,
                     .height = (float)c->fb_height,
                     .minDepth = 0.0f,
                     .maxDepth = 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    VkDescriptorSet bindless = optics_gfx_device_bindless_set(c->device);
    if (bindless != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, v->layout, 0, 1, &bindless, 0,
                                nullptr);
    }
    *cur_pipe = VK_NULL_HANDLE;
    *has_scissor = false;
}

static inline void set_scissor_cached(VkCommandBuffer cmd, VkRect2D sc, VkRect2D *cur_scissor,
                                      bool *has_scissor) {
    if (*has_scissor && cur_scissor->offset.x == sc.offset.x &&
        cur_scissor->offset.y == sc.offset.y && cur_scissor->extent.width == sc.extent.width &&
        cur_scissor->extent.height == sc.extent.height) {
        return;
    }
    vkCmdSetScissor(cmd, 0, 1, &sc);
    *cur_scissor = sc;
    *has_scissor = true;
}

void canvas_vk_replay(optics_gfx_canvas *c) {
    optics_gfx_vk_canvas *v = vkc(c);
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(c->frame);

    bool compute_ok = canvas_vk_run_tile_compute(c, v, cmd);

    /* Upload all SDF shape instances for this pass in one contiguous transient
     * allocation so batched SDF draws index into it via OpticsBufRef (ADR-0212). */
    uint64_t sdf_buf_ref = 0;
    if (v->sdf_instance_count > 0) {
        optics_gfx_transient sdf_slice;
        optics_gfx_result sr = optics_gfx_frame_alloc_transient(
            c->frame, &(optics_gfx_frame_alloc_transient_opts){
                          .bytes = (size_t)v->sdf_instance_count * sizeof(optics_gfx_sdf_instance),
                          .alignment = alignof(optics_gfx_sdf_instance),
                          .out = &sdf_slice,
                      });
        if (sr == OPTICS_GFX_OK) {
            memcpy(sdf_slice.cpu, v->sdf_instances,
                   (size_t)v->sdf_instance_count * sizeof(optics_gfx_sdf_instance));
            sdf_buf_ref = optics_gfx_buf_ref_pack(sdf_slice.bindless_handle, sdf_slice.offset);
        }
    }

    optics_gfx_pass_desc saved_pass[OPTICS_GFX_VK_MAX_LAYERS];
    optics_gfx_pass_attachment saved_col[OPTICS_GFX_VK_MAX_LAYERS];

    optics_gfx_pass_desc active_pass = v->current_pass;
    optics_gfx_pass_attachment active_col = v->current_color_att;
    active_pass.color_attachments = &active_col;

    optics_gfx_frame_begin_pass(c->frame, &active_pass);
    VkPipeline cur_pipe = VK_NULL_HANDLE;
    VkRect2D cur_scissor = {};
    bool has_scissor = false;
    begin_replay_pass_state(c, v, cmd, &cur_pipe, &has_scissor);

    if (v->pass_clear_per_area && v->pass_area_count > 0) {
        VkClearAttachment clear_att = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .colorAttachment = 0,
            .clearValue = {.color = {{v->pass_clear_color.x, v->pass_clear_color.y,
                                      v->pass_clear_color.z, v->pass_clear_color.w}}},
        };
        VkClearRect clear_rects[OPTICS_GFX_DAMAGE_CAPACITY];
        for (uint32_t i = 0; i < v->pass_area_count; ++i) {
            clear_rects[i] = (VkClearRect){
                .rect = {.offset = {v->pass_areas[i].x, v->pass_areas[i].y},
                         .extent = {v->pass_areas[i].w, v->pass_areas[i].h}},
                .baseArrayLayer = 0,
                .layerCount = 1,
            };
        }
        vkCmdClearAttachments(cmd, 1, &clear_att, v->pass_area_count, clear_rects);
    }

    if (compute_ok) {
        uint32_t layer_depth = 0;
        for (uint32_t i = 0; i < v->ops_count; ++i) {
            const vk_canvas_op *op = &v->ops[i];
            switch (op->kind) {
            case VK_OP_DRAW: {
                optics_gfx_canvas_push push = op->draw.push;
                if (op->draw.is_sdf) {
                    if (sdf_buf_ref == 0) {
                        c->dropped_draws++;
                        break;
                    }
                    memcpy(&push.sdf.inv[0], &sdf_buf_ref, sizeof(sdf_buf_ref));
                }
                if (op->draw.pipeline != cur_pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, op->draw.pipeline);
                    cur_pipe = op->draw.pipeline;
                }
                vkCmdPushConstants(cmd, v->layout,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                   sizeof(push), &push);
                /* For root-pass draws straddling multiple disjoint damage
                 * rectangles (e.g. a full-output wallpaper when a window and
                 * bottom dock damage together), replay once per intersecting
                 * disjoint rectangle instead of shading the untouched gap that
                 * end_pass will discard. Pairwise-disjointness preserves exact
                 * alpha blending with zero pixel overdraw. */
                if (layer_depth == 0 && v->pass_area_count > 1) {
                    optics_gfx_recti sub[OPTICS_GFX_DAMAGE_CAPACITY];
                    uint32_t sub_count = 0;
                    uint64_t sub_px = 0;
                    const int32_t sx0 = op->draw.scissor.x;
                    const int32_t sy0 = op->draw.scissor.y;
                    const int32_t sx1 = sx0 + (int32_t)op->draw.scissor.w;
                    const int32_t sy1 = sy0 + (int32_t)op->draw.scissor.h;
                    for (uint32_t j = 0; j < v->pass_area_count; ++j) {
                        const optics_gfx_recti a = v->pass_areas[j];
                        const int32_t x0 = sx0 > a.x ? sx0 : a.x;
                        const int32_t y0 = sy0 > a.y ? sy0 : a.y;
                        const int32_t x1 = sx1 < a.x + (int32_t)a.w ? sx1 : a.x + (int32_t)a.w;
                        const int32_t y1 = sy1 < a.y + (int32_t)a.h ? sy1 : a.y + (int32_t)a.h;
                        if (x1 > x0 && y1 > y0) {
                            const uint32_t rw = (uint32_t)(x1 - x0);
                            const uint32_t rh = (uint32_t)(y1 - y0);
                            sub[sub_count++] = (optics_gfx_recti){x0, y0, rw, rh};
                            sub_px += (uint64_t)rw * (uint64_t)rh;
                        }
                    }
                    const uint64_t scissor_px =
                        (uint64_t)op->draw.scissor.w * (uint64_t)op->draw.scissor.h;
                    if (sub_count == 0)
                        break;
                    if (sub_count == 1 || sub_px < scissor_px) {
                        for (uint32_t j = 0; j < sub_count; ++j) {
                            VkRect2D sc = {.offset = {sub[j].x, sub[j].y},
                                           .extent = {sub[j].w, sub[j].h}};
                            set_scissor_cached(cmd, sc, &cur_scissor, &has_scissor);
                            vkCmdDraw(cmd, op->draw.vertex_count, 1, 0, 0);
                            c->recorded_draws++;
                        }
                        break;
                    }
                }
                VkRect2D sc = {.offset = {op->draw.scissor.x, op->draw.scissor.y},
                               .extent = {op->draw.scissor.w, op->draw.scissor.h}};
                set_scissor_cached(cmd, sc, &cur_scissor, &has_scissor);
                vkCmdDraw(cmd, op->draw.vertex_count, 1, 0, 0);
                c->recorded_draws++;
                break;
            }
            case VK_OP_SAVE_LAYER: {
                uint32_t depth = op->layer.depth;
                ++layer_depth;
                optics_gfx_frame_end_pass(c->frame);
                saved_pass[depth] = active_pass;
                saved_col[depth] = active_col;

                canvas_owned_image *layer_linear = &v->layers[depth].attachments.linear;
                color_barrier2(cmd, layer_linear->image,
                               layer_linear->layout == VK_IMAGE_LAYOUT_UNDEFINED
                                   ? 0
                                   : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                               layer_linear->layout == VK_IMAGE_LAYOUT_UNDEFINED
                                   ? 0
                                   : VK_ACCESS_2_SHADER_READ_BIT,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, layer_linear->layout,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                layer_linear->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                active_col = (optics_gfx_pass_attachment){
                    .load_op = OPTICS_GFX_LOAD_CLEAR,
                    .store_op = OPTICS_GFX_STORE_STORE,
                    .clear_color = {0.0f, 0.0f, 0.0f, 0.0f},
                    .view = layer_linear->view,
                    .format = OPTICS_GFX_CANVAS_LINEAR_FORMAT,
                };
                active_pass = (optics_gfx_pass_desc){
                    .type = OPTICS_GFX_TYPE_PASS_DESC,
                    .color_attachment_count = 1,
                    .color_attachments = &active_col,
                    .width = op->layer.area.w > 0 ? op->layer.area.w : 1u,
                    .height = op->layer.area.h > 0 ? op->layer.area.h : 1u,
                    .render_offset_x = op->layer.area.x,
                    .render_offset_y = op->layer.area.y,
                };
                optics_gfx_frame_begin_pass(c->frame, &active_pass);
                begin_replay_pass_state(c, v, cmd, &cur_pipe, &has_scissor);
                break;
            }
            case VK_OP_RESTORE_LAYER: {
                uint32_t depth = op->layer.depth;
                if (layer_depth > 0)
                    --layer_depth;
                optics_gfx_frame_end_pass(c->frame);
                canvas_owned_image *layer_linear = &v->layers[depth].attachments.linear;
                color_barrier2(cmd, layer_linear->image,
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                               layer_linear->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                layer_linear->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                active_pass = saved_pass[depth];
                active_col = saved_col[depth];
                active_col.load_op = OPTICS_GFX_LOAD_LOAD;
                active_pass.color_attachments = &active_col;
                optics_gfx_frame_begin_pass(c->frame, &active_pass);
                begin_replay_pass_state(c, v, cmd, &cur_pipe, &has_scissor);
                break;
            }
            }
        }
    }

    optics_gfx_frame_end_pass(c->frame);
    c->pass_active = false;
    c->frame->canvas_pass_active = false;
    v->ops_count = 0;
    v->sdf_instance_count = 0;
    v->tile_job_count = 0;
    v->layer_top = 0;

    canvas_attachment_set *attachments = v->active_attachments;
    if (!attachments) {
        attachments = c->target
                          ? target_attachments_get(c, v->active_slot, c->fb_width, c->fb_height)
                          : &v->surface_attachments[v->active_slot];
    }
    v->active_attachments = nullptr;
    if (!attachments)
        return;
    canvas_owned_image *linear = &attachments->linear;

    /* Intermediate: attachment -> sampled by the output transform. */
    color_barrier2(cmd, linear->image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    linear->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    optics_gfx_image *t = c->target;
    if (t) {
        /* The target only now becomes a render target, receiving the
         * transformed pixels. */
        bool first_use = t->current_layout == VK_IMAGE_LAYOUT_UNDEFINED;
        color_barrier2(cmd, t->image,
                       first_use ? VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT
                                 : (VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT),
                       first_use ? 0 : VK_ACCESS_2_SHADER_READ_BIT,
                       VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                           VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                       t->current_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        t->current_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    /* Output transform into the destination (NULL view = the frame's render
     * image, filled by optics_gfx_frame_begin_pass).
     *
     * ADR-0149: encode each damage rectangle, not their bounding box. Writing
     * the box would copy the intermediate's between-band pixels — which were
     * never seeded with this destination's contents — over whatever the other
     * widgets had put there, which is precisely the corruption a naive
     * "one scissor for the union" scheme produces. A pass that covers its whole
     * destination has exactly one area, so this is one blit as before. */
    {
        record_output_blits(c, t ? t->view : VK_NULL_HANDLE, v->color_format, v->pass_areas,
                            v->pass_area_count, &v->out_encode);
    }

    if (!t)
        return;

    /* Trailing barrier: COLOR_ATTACHMENT -> SHADER_READ_ONLY so a following
     * optics_gfx_effect_blur / draw_image needs no caller sync. */
    color_barrier2(cmd, t->image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                   VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t->current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}
