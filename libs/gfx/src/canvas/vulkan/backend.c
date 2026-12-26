/* Vulkan backend lifetime and draw recording. The recording queue is
 * consumed by pass.c once every open batch has been closed. */
#include "backend.h"
#include "../../vulkan/frame.h"
#include "../../vulkan/image_internal.h"
#include "../canvas_tile.h"
#include "../damage.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Lifecycle                                                         */
/* ------------------------------------------------------------------ */

static optics_gfx_result vk_canvas_init(const optics_gfx_canvas_backend *self,
                                        optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_device *d = c->device;
    optics_gfx_vk_canvas *v = optics_gfx_internal_alloc(d, sizeof(*v));
    if (!v)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    *v = (optics_gfx_vk_canvas){};
    c->backend_data = v;

    v->color_format = optics_gfx_surface_vk_format(c->surface);
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i) {
        v->surface_attachments[i].linear.bindless = OPTICS_GFX_BINDLESS_INVALID;
        v->target_slots[i].count = 0;
        v->target_slots[i].use_counter = 0;
    }

    /* ADR-0069: the working-space intermediate must support blending —
     * without it there is no linear-light canvas on this device. */
    {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(d->physical_device, OPTICS_GFX_CANVAS_LINEAR_FORMAT,
                                            &fp);
        const VkFormatFeatureFlags need =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
        if ((fp.optimalTilingFeatures & need) != need) {
            optics_gfx_internal_free(d, v);
            c->backend_data = nullptr;
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "device cannot blend R16G16B16A16_SFLOAT; no linear working space");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
    }

    /* Warm the cache (so canvas_create can fail fast on shader/layout
     * problems rather than first-draw). Build every draw pipeline kind for
     * the working-space intermediate format up front (ADR-0069: draws no
     * longer target the surface format): the glyph pipeline in particular pulls
     * in SPIR-V JIT work on first use that can take ~0.5-1.5 s on Mesa/Intel,
     * which blows any real frame deadline on the first frame containing text.
     * Warming here keeps the cost inside canvas_create and turns first-draw
     * into a hot path. */
    for (int id = 0; id < (int)CANVAS_PIPE_COUNT; id++) {
        if (id == CANVAS_PIPE_OUTPUT)
            continue; /* destination-format keyed; warmed below */
        /* Warm the default SRC_OVER pipeline for each id; non-default
         * blend variants are built lazily on first use. */
        VkPipeline warm;
        optics_gfx_result r =
            get_canvas_pipeline_id(d, OPTICS_GFX_CANVAS_LINEAR_FORMAT, (canvas_pipe_id)id,
                                   OPTICS_GFX_BLEND_SRC_OVER, &v->layout, &warm);
        if (r != OPTICS_GFX_OK) {
            optics_gfx_internal_free(d, v);
            c->backend_data = nullptr;
            return r;
        }
        v->pipeline_cache[id][OPTICS_GFX_BLEND_SRC_OVER] = warm;
    }

    /* Warm the output transform for this surface's format (1x, blend off).
     * Target-pass output variants stay lazy: their formats differ per caller
     * image. */
    {
        VkPipeline warm;
        optics_gfx_result r = get_canvas_pipeline_id(d, v->color_format, CANVAS_PIPE_OUTPUT,
                                                     OPTICS_GFX_BLEND_SRC_OVER, &v->layout, &warm);
        if (r != OPTICS_GFX_OK) {
            optics_gfx_internal_free(d, v);
            c->backend_data = nullptr;
            return r;
        }
    }
    if (canvas_get_tile_compute_pipelines(d, v->tile_pipes) != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, v);
        c->backend_data = nullptr;
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i)
        v->tile_scratch_handle[i] = OPTICS_GFX_BINDLESS_INVALID;
    v->pending_tile_job_idx = UINT32_MAX;
    v->batch.tile_job_idx = UINT32_MAX;
    return OPTICS_GFX_OK;
}

static void vk_canvas_destroy(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_vk_canvas *v = vkc(c);
    if (!v)
        return;
    /* Owned attachments may still be referenced by in-flight frames, so
     * they go through the device retire queue (deferred destruction) —
     * never a device-wide wait here: stalling the whole GPU at canvas
     * teardown is exactly the pause class ADR-0021/0022 removed. */
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i) {
        canvas_vk_attachments_destroy(c, &v->surface_attachments[i]);
        canvas_target_slot *ts = &v->target_slots[i];
        for (uint32_t j = 0; j < ts->count; ++j) {
            canvas_vk_attachments_destroy(c, &ts->entries[j].attachments);
        }
        ts->count = 0;
        if (v->tile_scratch_handle[i] != OPTICS_GFX_BINDLESS_INVALID) {
            optics_gfx_device_retire_sampler(c->device, VK_NULL_HANDLE, v->tile_scratch_handle[i]);
            v->tile_scratch_handle[i] = OPTICS_GFX_BINDLESS_INVALID;
        }
        if (v->tile_scratch[i]) {
            optics_gfx_buffer_release(v->tile_scratch[i]);
            v->tile_scratch[i] = nullptr;
        }
    }
    for (uint32_t i = 0; i < OPTICS_GFX_VK_MAX_LAYERS; ++i) {
        canvas_vk_attachments_destroy(c, &v->layers[i].attachments);
    }
    optics_gfx_internal_free(c->device, v->ops);
    optics_gfx_internal_free(c->device, v->sdf_instances);
    optics_gfx_internal_free(c->device, v->tile_jobs);
    /* Pipeline + layout are owned by the device's canvas cache; we just drop
     * the borrowed references. */
    optics_gfx_internal_free(c->device, v);
    c->backend_data = nullptr;
}

static bool vk_push_op(optics_gfx_canvas *c, optics_gfx_vk_canvas *v, const vk_canvas_op *op) {
    if (v->ops_count >= v->ops_cap) {
        uint32_t new_cap = v->ops_cap ? v->ops_cap * 2u : 64u;
        vk_canvas_op *next = optics_gfx_internal_alloc(c->device, (size_t)new_cap * sizeof(*next));
        if (!next) {
            if (c->pass_error == OPTICS_GFX_OK)
                c->pass_error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            return false;
        }
        if (v->ops && v->ops_count > 0)
            memcpy(next, v->ops, (size_t)v->ops_count * sizeof(*next));
        optics_gfx_internal_free(c->device, v->ops);
        v->ops = next;
        v->ops_cap = new_cap;
    }
    v->ops[v->ops_count++] = *op;
    return true;
}

static bool vk_push_sdf_instance(optics_gfx_canvas *c, optics_gfx_vk_canvas *v,
                                 const optics_gfx_sdf_instance *inst, uint32_t *out_idx) {
    if (v->sdf_instance_count >= v->sdf_instance_cap) {
        uint32_t new_cap = v->sdf_instance_cap ? v->sdf_instance_cap * 2u : 128u;
        optics_gfx_sdf_instance *next =
            optics_gfx_internal_alloc(c->device, (size_t)new_cap * sizeof(*next));
        if (!next) {
            if (c->pass_error == OPTICS_GFX_OK)
                c->pass_error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            return false;
        }
        if (v->sdf_instances && v->sdf_instance_count > 0)
            memcpy(next, v->sdf_instances, (size_t)v->sdf_instance_count * sizeof(*next));
        optics_gfx_internal_free(c->device, v->sdf_instances);
        v->sdf_instances = next;
        v->sdf_instance_cap = new_cap;
    }
    *out_idx = v->sdf_instance_count;
    v->sdf_instances[v->sdf_instance_count++] = *inst;
    return true;
}

static bool vk_push_tile_job(optics_gfx_canvas *c, optics_gfx_vk_canvas *v, const vk_tile_job *job,
                             uint32_t *out_idx) {
    if (v->tile_job_count >= v->tile_job_cap) {
        uint32_t new_cap = v->tile_job_cap ? v->tile_job_cap * 2u : 16u;
        vk_tile_job *next = optics_gfx_internal_alloc(c->device, (size_t)new_cap * sizeof(*next));
        if (!next)
            return false;
        if (v->tile_jobs && v->tile_job_count > 0)
            memcpy(next, v->tile_jobs, (size_t)v->tile_job_count * sizeof(*next));
        optics_gfx_internal_free(c->device, v->tile_jobs);
        v->tile_jobs = next;
        v->tile_job_cap = new_cap;
    }
    *out_idx = v->tile_job_count;
    v->tile_jobs[v->tile_job_count++] = *job;
    return true;
}

/* Queue the open batch as one VK_OP_DRAW op and close the batch. */
static void batch_flush(optics_gfx_canvas *c) {
    optics_gfx_vk_canvas *v = vkc(c);
    if (v->batch.pipeline == VK_NULL_HANDLE || v->batch.vertex_count == 0) {
        v->batch.pipeline = VK_NULL_HANDLE;
        v->batch.vertex_count = 0;
        v->batch.tile_job_idx = UINT32_MAX;
        v->batch.is_sdf = false;
        return;
    }
    vk_push_op(c, v,
               &(vk_canvas_op){
                   .kind = VK_OP_DRAW,
                   .draw =
                       {
                           .pipeline = v->batch.pipeline,
                           .scissor = v->batch.scissor,
                           .push = v->batch.push,
                           .vertex_count = v->batch.vertex_count,
                           .tile_job_idx = v->batch.tile_job_idx,
                           .is_sdf = v->batch.is_sdf,
                       },
               });
    v->batch.pipeline = VK_NULL_HANDLE;
    v->batch.vertex_count = 0;
    v->batch.tile_job_idx = UINT32_MAX;
    v->batch.is_sdf = false;
}

static void vk_end_pass(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    if (!c->pass_active)
        return;
    batch_flush(c);
    canvas_vk_replay(c);
}

static void vk_set_scissor(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                           optics_gfx_recti clip) {
    (void)self;
    (void)c;
    (void)clip;
}

/* ------------------------------------------------------------------ */
/*  Program bind + batch submit                                       */
/* ------------------------------------------------------------------ */

static bool vk_bind_program(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                            canvas_pipe_id id) {
    (void)self;
    if ((unsigned)id >= (unsigned)CANVAS_PIPE_COUNT)
        return false;
    optics_gfx_vk_canvas *v = vkc(c);
    unsigned blend_idx =
        (unsigned)c->pending_blend < VK_CANVAS_BLEND_CACHE_COUNT ? (unsigned)c->pending_blend : 0u;
    /* ADR-0069: draws always render into the working-space intermediate,
     * so pipelines are keyed by its fixed format. Direct O(1) lookup hits
     * without touching the device-wide pipeline cache mutex even when
     * widgets alternate between SDF, glyph, solid, and image pipelines. */
    VkPipeline pipeline = v->pipeline_cache[id][blend_idx];
    if (pipeline == VK_NULL_HANDLE) {
        VkPipelineLayout layout;
        if (get_canvas_pipeline_id(c->device, OPTICS_GFX_CANVAS_LINEAR_FORMAT, id, c->pending_blend,
                                   &layout, &pipeline) != OPTICS_GFX_OK) {
            return false;
        }
        v->layout = layout;
        v->pipeline_cache[id][blend_idx] = pipeline;
    }
    if (v->bound_pipeline != pipeline) {
        /* A pipeline change ends the open batch: its op must be
         * queued before the new pipeline, so batched vertices execute
         * under the pipeline they were submitted with. */
        batch_flush(c);
        v->bound_pipeline = pipeline;
    }
    return true;
}

/* Every push-constant byte after verts_address must match for two
 * submits to share a draw: paint kind, gradient stops, image/sampler
 * bindless handles, UV remap. build_push zero-initialises the whole
 * block, so padding compares deterministically; a false mismatch only
 * splits a batch, never corrupts one. */
static bool push_params_equal(const optics_gfx_canvas_push *a, const optics_gfx_canvas_push *b) {
    return memcmp((const char *)a + offsetof(optics_gfx_canvas_push, inv_window_size),
                  (const char *)b + offsetof(optics_gfx_canvas_push, inv_window_size),
                  sizeof(optics_gfx_canvas_push) -
                      offsetof(optics_gfx_canvas_push, inv_window_size)) == 0;
}

/* The scissor one draw must use: its logical clip narrowed to the pass's damage
 * scope. Returns false when the draw touches no damage and must be dropped.
 *
 * Doing this per draw (rather than relying on the pass's bounding-box scissor)
 * is what makes a regional update actually regional: within one pass the
 * bounding box of a top band and a bottom dock spans nearly the whole output,
 * and a scissor of that box would write the widgets in between. */
static bool vk_draw_scissor(optics_gfx_canvas *c, optics_gfx_recti clip, optics_gfx_recti *out) {
    optics_gfx_vk_canvas *v = vkc(c);
    return canvas_damage_select(&v->active_config, clip, out);
}

/* Source-over is associative in premultiplied linear light. For two
 * adjacent full-target quads with identical scissors the solid can be
 * applied in the image shader, avoiding a second attachment read/write.
 * Match all six positions so overlapping or incomplete triangles cannot
 * masquerade as a rectangle. */
static bool full_quad(const optics_gfx_canvas *c, const optics_gfx_canvas_vertex *verts,
                      uint32_t count) {
    if (count != 6)
        return false;
    const float w = (float)c->fb_width, h = (float)c->fb_height;
    const float corners[6][2] = {{0, 0}, {w, 0}, {w, h}, {0, 0}, {w, h}, {0, h}};
    for (unsigned i = 0; i < 6; ++i)
        if (verts[i].pos[0] != corners[i][0] || verts[i].pos[1] != corners[i][1])
            return false;
    return true;
}

static bool fold_solid(optics_gfx_canvas *c, const optics_gfx_canvas_vertex *verts, uint32_t count,
                       optics_gfx_recti clip) {
    optics_gfx_vk_canvas *v = vkc(c);
    optics_gfx_recti prev = v->batch.scissor;
    if (!v->batch.pipeline || !v->batch.full_image || v->batch.vertex_count != 6 ||
        c->pending_blend != OPTICS_GFX_BLEND_SRC_OVER || prev.x != clip.x || prev.y != clip.y ||
        prev.w != clip.w || prev.h != clip.h || !full_quad(c, verts, count))
        return false;
    for (unsigned i = 1; i < count; ++i)
        if (verts[i].color != verts[0].color)
            return false;
    optics_gfx_vec4 color = optics_gfx_color_to_linear(verts[0].color);
    v->batch.push.grad_from[0] = color.x;
    v->batch.push.grad_from[1] = color.y;
    v->batch.push.grad_to[0] = color.z;
    v->batch.push.grad_to[1] = color.w;
    v->batch.full_image = false;
    return true;
}

static void vk_submit(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                      canvas_pipe_id id, const optics_gfx_canvas_push *push,
                      const optics_gfx_canvas_vertex *verts, uint32_t vertex_count) {
    optics_gfx_vk_canvas *v = vkc(c);
    uint32_t tile_job_idx = v->pending_tile_job_idx;
    v->pending_tile_job_idx = UINT32_MAX;

    if (!c->recording || vertex_count == 0)
        return;
    c->submit_calls++;

    /* Cull before touching the transient ring: a draw whose entire extent lies
     * outside the pass's damage scope writes pixels nobody will read, and the
     * destination already holds a complete frame there by contract. */
    optics_gfx_recti clip;
    if (!vk_draw_scissor(c, c->states[c->state_top].scissor, &clip)) {
        c->dropped_draws++;
        return;
    }

    if (id == CANVAS_PIPE_SOLID && tile_job_idx == UINT32_MAX &&
        fold_solid(c, verts, vertex_count, clip))
        return;
    if (!vk_bind_program(self, c, id))
        return;
    const bool is_sdf = (id == CANVAS_PIPE_SDF);
    uint32_t sdf_idx = 0;
    if (is_sdf) {
        optics_gfx_sdf_instance inst = {
            .inv = {push->sdf.inv[0], push->sdf.inv[1], push->sdf.inv[2], push->sdf.inv[3]},
            .radii = {push->sdf.radii[0], push->sdf.radii[1], push->sdf.radii[2],
                      push->sdf.radii[3]},
            .box = {push->sdf.box[0], push->sdf.box[1], push->sdf.box[2], push->sdf.box[3]},
            .param = {push->sdf.stroke_hw, push->sdf.curvature, push->sdf.aa, 0.0f},
            .shadow = {push->sdf.shadow[0], push->sdf.shadow[1], push->sdf.shadow[2],
                       push->sdf.shadow[3]},
        };
        if (!vk_push_sdf_instance(c, v, &inst, &sdf_idx)) {
            c->dropped_draws++;
            return;
        }
    }

    /* Vertices travel through the frame's transient ring; the shader reads
     * them by packed OpticsBufRef (push.verts_address, ADR-0212). */
    optics_gfx_transient slice;
    optics_gfx_result r = optics_gfx_frame_alloc_transient(
        c->frame, &(optics_gfx_frame_alloc_transient_opts){
                      .bytes = vertex_count * sizeof(optics_gfx_canvas_vertex),
                      .alignment = alignof(optics_gfx_canvas_vertex),
                      .out = &slice,
                  });
    if (r != OPTICS_GFX_OK) {
        c->dropped_draws++;
        return;
    }
    if (is_sdf) {
        optics_gfx_canvas_vertex *dst = (optics_gfx_canvas_vertex *)slice.cpu;
        for (uint32_t i = 0; i < vertex_count; ++i) {
            dst[i] = verts[i];
            dst[i]._pad = sdf_idx;
        }
    } else {
        memcpy(slice.cpu, verts, vertex_count * sizeof(optics_gfx_canvas_vertex));
    }

    optics_gfx_canvas_push pc = *push;
    pc.verts_address = optics_gfx_buf_ref_pack(slice.bindless_handle, slice.offset);
    if (is_sdf) {
        /* Per-shape SDF parameters live in v->sdf_instances; zeroing pc.sdf
         * makes consecutive SDF draws share identical push constants and
         * coalesce into one vkCmdDraw. */
        memset(&pc.sdf, 0, sizeof(pc.sdf));
    }

    /* Append to the open batch when all draw-visible state matches and
     * the new slice continues the batch's ring run. The ring is a bump
     * allocator and optics_gfx_canvas_vertex is 16-byte/4-aligned, so slices
     * from back-to-back canvas submits are exactly contiguous; any
     * interleaved allocation or a wrap breaks contiguity and flushes. */
    if (tile_job_idx == UINT32_MAX && v->batch.tile_job_idx == UINT32_MAX &&
        v->batch.is_sdf == is_sdf && v->batch.pipeline == v->bound_pipeline &&
        v->batch.handle == slice.bindless_handle && v->batch.end_offset == slice.offset &&
        v->batch.scissor.x == clip.x && v->batch.scissor.y == clip.y &&
        v->batch.scissor.w == clip.w && v->batch.scissor.h == clip.h &&
        push_params_equal(&v->batch.push, &pc)) {
        v->batch.vertex_count += vertex_count;
        v->batch.end_offset += vertex_count * (uint32_t)sizeof(optics_gfx_canvas_vertex);
        return;
    }

    /* State changed or the ring broke the run: queue what accumulated,
     * then open a new batch. */
    batch_flush(c);
    v->batch.pipeline = v->bound_pipeline;
    v->batch.scissor = clip;
    v->batch.push = pc;
    v->batch.handle = slice.bindless_handle;
    v->batch.end_offset = slice.offset + vertex_count * (uint32_t)sizeof(optics_gfx_canvas_vertex);
    v->batch.vertex_count = vertex_count;
    v->batch.tile_job_idx = tile_job_idx;
    v->batch.is_sdf = is_sdf;
    uint32_t img_kind = pc.kind & 0xffu;
    bool opaque_full = img_kind == 6u && c->pending_blend == OPTICS_GFX_BLEND_SRC;
    bool blend_full = img_kind == 3u && c->pending_blend == OPTICS_GFX_BLEND_SRC_OVER;
    v->batch.full_image = id == CANVAS_PIPE_IMAGE && (opaque_full || blend_full) &&
                          pc.grad_radius == 0.0f && tile_job_idx == UINT32_MAX &&
                          full_quad(c, verts, vertex_count);
}

static optics_gfx_result vk_save_layer(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                       const optics_gfx_recti *bounds, float opacity,
                                       const optics_gfx_layer_clip *clip) {
    (void)self;
    optics_gfx_vk_canvas *v = vkc(c);
    if (!v || !c->frame || !v->active_attachments)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (v->layer_top >= OPTICS_GFX_VK_MAX_LAYERS)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    batch_flush(c);

    if (!bounds)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const uint32_t w = c->fb_width;
    const uint32_t h = c->fb_height;
    const optics_gfx_recti area = canvas_layer_area(&v->active_config, *bounds, w, h);

    uint32_t layer_idx = v->layer_top;
    canvas_vk_layer *layer = &v->layers[layer_idx];
    layer->opacity = opacity;
    layer->area = area;
    layer->clip = clip ? *clip : (optics_gfx_layer_clip){};

    bool was_cached = layer->attachments.linear.image != VK_NULL_HANDLE;
    if (!canvas_vk_linear_ensure(c, &layer->attachments, w, h)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                        "canvas layer linear attachment unavailable");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    if (was_cached)
        c->transient_bytes_aliased_saved += (size_t)w * h * 8;

    vk_push_op(c, v,
               &(vk_canvas_op){
                   .kind = VK_OP_SAVE_LAYER,
                   .layer = {.depth = layer_idx, .area = area},
               });

    v->bound_pipeline = VK_NULL_HANDLE;
    v->layer_top++;
    return OPTICS_GFX_OK;
}

static void vk_restore_layer(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_vk_canvas *v = vkc(c);
    if (!v || v->layer_top == 0 || !c->frame)
        return;

    batch_flush(c);

    v->layer_top--;
    uint32_t layer_idx = v->layer_top;
    canvas_vk_layer *layer = &v->layers[layer_idx];
    canvas_owned_image *layer_linear = &layer->attachments.linear;

    vk_push_op(c, v,
               &(vk_canvas_op){
                   .kind = VK_OP_RESTORE_LAYER,
                   .layer = {.depth = layer_idx},
               });

    /* Resume parent pass recording state */
    v->bound_pipeline = VK_NULL_HANDLE;

    /* Composite scissor-bounded layer region onto parent with layer->opacity modulation */
    if (layer->area.w > 0 && layer->area.h > 0 && c->fb_width > 0 && c->fb_height > 0) {
        float opacity = fminf(fmaxf(layer->opacity, 0.0f), 1.0f);
        uint32_t a = (uint32_t)(255.0f * opacity + 0.5f);
        uint32_t tint = a == 0 ? 0u : ((a << 24) | 0x00FFFFFFu);

        optics_gfx_mat3x2 saved_tx = c->states[c->state_top].transform;
        c->states[c->state_top].transform = optics_gfx_mat3x2_identity();

        uint32_t default_sampler = optics_gfx_device_default_sampler_handle(c->device);
        if (layer->clip.active && layer->clip.rect.w > 0.0f && layer->clip.rect.h > 0.0f) {
            optics_gfx_recti saved_sc = c->states[c->state_top].scissor;
            int64_t l = saved_sc.x > layer->area.x ? saved_sc.x : layer->area.x;
            int64_t t = saved_sc.y > layer->area.y ? saved_sc.y : layer->area.y;
            int64_t r0 = (int64_t)saved_sc.x + (int64_t)saved_sc.w;
            int64_t r1 = (int64_t)layer->area.x + (int64_t)layer->area.w;
            int64_t b0 = (int64_t)saved_sc.y + (int64_t)saved_sc.h;
            int64_t b1 = (int64_t)layer->area.y + (int64_t)layer->area.h;
            int64_t rr = r0 < r1 ? r0 : r1;
            int64_t bb = b0 < b1 ? b0 : b1;
            if (rr > l && bb > t) {
                optics_gfx_recti restore_sc = {(int32_t)l, (int32_t)t, (uint32_t)(rr - l),
                                               (uint32_t)(bb - t)};
                c->states[c->state_top].scissor = restore_sc;
                c->backend->set_scissor(c->backend, c, restore_sc);

                optics_gfx_rect dst = layer->clip.rect;
                optics_gfx_rect src = {
                    dst.x / (float)c->fb_width,
                    dst.y / (float)c->fb_height,
                    dst.w / (float)c->fb_width,
                    dst.h / (float)c->fb_height,
                };
                optics_gfx_corner_radii cr = layer->clip.radii;
                bool uniform_circular = layer->clip.curvature == 0.0f && cr.tl == cr.tr &&
                                        cr.tl == cr.br && cr.tl == cr.bl;
                if (uniform_circular) {
                    draw_image_with_sampler_handle(c, nullptr, layer_linear->bindless, nullptr,
                                                   default_sampler, dst, src, tint,
                                                   OPTICS_GFX_BLEND_SRC_OVER, 3u, cr.tl);
                } else {
                    optics_gfx_path_segment segs[24];
                    optics_gfx_path path = {.segments = segs, .capacity = 24};
                    optics_gfx_path_add_rrect(&path, dst, cr, layer->clip.curvature);
                    canvas_paint p = {
                        .kind = CANVAS_PAINT_IMAGE,
                        .color = tint,
                        .blend = OPTICS_GFX_BLEND_SRC_OVER,
                    };
                    p.gradient.image.image = nullptr;
                    p.gradient.image.sampler = nullptr;
                    p.gradient.image.dst_rect = dst;
                    p.gradient.image.src_rect = src;
                    p.gradient.image.image_handle = layer_linear->bindless;
                    p.gradient.image.sampler_handle = default_sampler;
                    p.gradient.image.opaque_only = false;
                    canvas_fill_path_internal(c, &path, &p);
                }
                batch_flush(c);
                c->states[c->state_top].scissor = saved_sc;
                c->backend->set_scissor(c->backend, c, saved_sc);
            }
        } else {
            optics_gfx_rect dst = {
                (float)layer->area.x,
                (float)layer->area.y,
                (float)layer->area.w,
                (float)layer->area.h,
            };
            optics_gfx_rect src = {
                (float)layer->area.x / (float)c->fb_width,
                (float)layer->area.y / (float)c->fb_height,
                (float)layer->area.w / (float)c->fb_width,
                (float)layer->area.h / (float)c->fb_height,
            };

            draw_image_with_sampler_handle(c, nullptr, layer_linear->bindless, nullptr,
                                           default_sampler, dst, src, tint,
                                           OPTICS_GFX_BLEND_SRC_OVER, 3u, 0.0f);
            batch_flush(c);
        }

        c->states[c->state_top].transform = saved_tx;
    }
}

/* ------------------------------------------------------------------ */
/*  Tiled analytic coverage route (ADR-0116 / ADR-0120)                */
/* ------------------------------------------------------------------ */

static bool cover_paint_supported(const canvas_paint *paint) {
    return paint->kind == CANVAS_PAINT_SOLID || paint->kind == CANVAS_PAINT_LINEAR_GRADIENT ||
           paint->kind == CANVAS_PAINT_RADIAL_GRADIENT || paint->kind == CANVAS_PAINT_IMAGE;
}

static optics_gfx_result cover_prepare_image(optics_gfx_canvas *c, const canvas_paint *paint) {
    if (paint->kind != CANVAS_PAINT_IMAGE)
        return OPTICS_GFX_OK;
    optics_gfx_image *img = paint->gradient.image.image;
    optics_gfx_sampler *sampler = paint->gradient.image.sampler;
    if (img && c->frame && optics_gfx_plan_image_pending(&c->frame->plan, img)) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_STATE,
            "canvas sampled a deferred effect output inside a pass; call "
            "optics_gfx_frame_materialize_image before optics_gfx_canvas_begin (ADR-0147)");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (img && !canvas_track_foreign_image(c, img))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    if (sampler && !canvas_track_sampler(c, sampler))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    if (img)
        canvas_record_retain_image(c, img);
    if (sampler)
        canvas_record_retain_sampler(c, sampler);
    return OPTICS_GFX_OK;
}

/* Pixel rectangle covered by `bounds`, intersected with `clip` and [0, fb). */
static bool cover_area(const optics_gfx_canvas *c, optics_gfx_rect bounds, optics_gfx_recti clip,
                       int *x0, int *y0, int *x1, int *y1) {
    *x0 = (int)floorf(bounds.x);
    *y0 = (int)floorf(bounds.y);
    *x1 = (int)ceilf(bounds.x + bounds.w);
    *y1 = (int)ceilf(bounds.y + bounds.h);
    const int min_x = clip.x > 0 ? clip.x : 0;
    const int min_y = clip.y > 0 ? clip.y : 0;
    int max_x = clip.x + (int)clip.w;
    int max_y = clip.y + (int)clip.h;
    if (max_x > (int)c->fb_width)
        max_x = (int)c->fb_width;
    if (max_y > (int)c->fb_height)
        max_y = (int)c->fb_height;
    if (*x0 < min_x)
        *x0 = min_x;
    if (*y0 < min_y)
        *y0 = min_y;
    if (*x1 > max_x)
        *x1 = max_x;
    if (*y1 > max_y)
        *y1 = max_y;
    return *x1 > *x0 && *y1 > *y0;
}

/* Queue a tiled vector draw over [x0, x1) x [y0, y1) for the segment list
 * at (`segs_cpu`, `segs_address`). GPU compute bins & computes per-row backdrops
 * for all queued draws in one batch at vk_end_pass. */
static void cover_draw(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                       const canvas_paint *paint, optics_gfx_color solid,
                       const optics_gfx_tile_segment *segs_cpu, uint64_t segs_address,
                       uint32_t n_segs, optics_gfx_fill_rule rule, int x0, int y0, int x1, int y1) {
    optics_gfx_vk_canvas *v = vkc(c);

    const uint32_t tile_ox = (uint32_t)x0 / OPTICS_GFX_TILE_SIZE;
    const uint32_t tile_oy = (uint32_t)y0 / OPTICS_GFX_TILE_SIZE;
    const uint32_t tiles_x =
        ((uint32_t)(x1 + (int)OPTICS_GFX_TILE_SIZE - 1) / OPTICS_GFX_TILE_SIZE) - tile_ox;
    const uint32_t tiles_y =
        ((uint32_t)(y1 + (int)OPTICS_GFX_TILE_SIZE - 1) / OPTICS_GFX_TILE_SIZE) - tile_oy;
    const uint32_t max_indices =
        canvas_tile_estimate_max_indices(segs_cpu, n_segs, tile_ox, tile_oy, tiles_x, tiles_y);

    uint32_t job_idx = 0;
    if (!vk_push_tile_job(c, v,
                          &(vk_tile_job){
                              .segs_gpu = segs_address,
                              .seg_count = n_segs,
                              .max_indices = max_indices,
                              .tile_ox = tile_ox,
                              .tile_oy = tile_oy,
                              .tiles_x = tiles_x,
                              .tiles_y = tiles_y,
                              .fill_rule = (rule == OPTICS_GFX_FILL_EVEN_ODD) ? 1u : 0u,
                          },
                          &job_idx)) {
        return;
    }

    optics_gfx_canvas_push pc;
    build_push(c, paint, &pc);
    pc.vector.tile_dispatch = (uint64_t)job_idx;

    const uint32_t color = (paint->kind == CANVAS_PAINT_SOLID || paint->kind == CANVAS_PAINT_IMAGE)
                               ? solid
                               : 0xFFFFFFFFu;
    const float fx0 = (float)x0, fy0 = (float)y0, fx1 = (float)x1, fy1 = (float)y1;
    const optics_gfx_canvas_vertex quad[6] = {
        {{fx0, fy0}, color, 0}, {{fx1, fy0}, color, 0}, {{fx1, fy1}, color, 0},
        {{fx0, fy0}, color, 0}, {{fx1, fy1}, color, 0}, {{fx0, fy1}, color, 0},
    };
    c->pending_blend = paint->blend;
    v->pending_tile_job_idx = job_idx;
    self->submit(self, c, CANVAS_PIPE_VECTOR, &pc, quad, 6);
}

static optics_gfx_result vk_submit_cover(const optics_gfx_canvas_backend *self,
                                         optics_gfx_canvas *c, const optics_gfx_point *pts,
                                         const optics_gfx_canvas_contour *cons, uint32_t ncons,
                                         optics_gfx_fill_rule rule, const canvas_paint *paint,
                                         optics_gfx_recti clip) {
    if (!c || !pts || !cons || ncons == 0)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (clip.w <= 0 || clip.h <= 0)
        return OPTICS_GFX_OK;
    if (!cover_paint_supported(paint))
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    optics_gfx_recti draw_clip;
    if (!vk_draw_scissor(c, clip, &draw_clip))
        return OPTICS_GFX_OK;

    optics_gfx_rect bounds;
    const uint32_t n_segs = canvas_tile_extract_segments(pts, cons, ncons, nullptr, 0, &bounds);
    if (n_segs == 0)
        return OPTICS_GFX_OK;

    int x0, y0, x1, y1;
    if (!cover_area(c, bounds, draw_clip, &x0, &y0, &x1, &y1))
        return OPTICS_GFX_OK;

    optics_gfx_result ir = cover_prepare_image(c, paint);
    if (ir != OPTICS_GFX_OK)
        return ir;

    /* Segments go straight into the frame's transient ring: no heap, no
     * intermediate copy, released with the frame. */
    optics_gfx_transient slice;
    optics_gfx_result r = optics_gfx_frame_alloc_transient(
        c->frame, &(optics_gfx_frame_alloc_transient_opts){.bytes = (size_t)n_segs *
                                                                    sizeof(optics_gfx_tile_segment),
                                                           .alignment = 16,
                                                           .out = &slice});
    if (r != OPTICS_GFX_OK)
        return r;
    (void)canvas_tile_extract_segments(pts, cons, ncons, slice.cpu, n_segs, nullptr);

    cover_draw(self, c, paint, paint->color, slice.cpu,
               optics_gfx_buf_ref_pack(slice.bindless_handle, slice.offset), n_segs, rule, x0, y0,
               x1, y1);
    return OPTICS_GFX_OK;
}

static const optics_gfx_canvas_backend vk_backend = {
    .name = "vulkan",
    .canvas_init = vk_canvas_init,
    .canvas_destroy = vk_canvas_destroy,
    .begin_pass = canvas_vk_begin_pass,
    .end_pass = vk_end_pass,
    .set_scissor = vk_set_scissor,
    .save_layer = vk_save_layer,
    .restore_layer = vk_restore_layer,
    .bind_program = vk_bind_program,
    .submit = vk_submit,
    .submit_cover = vk_submit_cover,
};

const optics_gfx_canvas_backend *optics_gfx_canvas_backend_gpu(void) {
    return &vk_backend;
}
