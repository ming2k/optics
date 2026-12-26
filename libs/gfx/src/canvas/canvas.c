/* Canvas lifetime, pass validation, transforms and clip stack. */
#include "../core/backend.h"
#include "backend.h"
#ifndef OPTICS_GFX_NATIVE
#include "../vulkan/image_internal.h"
#endif

#include <math.h>
#include <optics/gfx/canvas_cpu.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Lifecycle                                                         */
/* ------------------------------------------------------------------ */

/* ADR-0190: a layer's `bounds` is logical, like every other canvas
 * rectangle. Transform it to physical pixels (floor/ceil outward, the same
 * convention clip uses) and intersect with the active scissor, so the
 * backend receives one device-pixel area that it may not exceed.
 * bounds == nullptr keeps the pre-0190 meaning: the active clip. */
static optics_gfx_recti canvas_bounds_to_device(const optics_gfx_canvas_state *state,
                                                const optics_gfx_rect *bounds) {
    optics_gfx_recti area = state->scissor;
    if (!bounds)
        return area;

    const optics_gfx_rect t = optics_gfx_mat3x2_transform_rect(state->transform, *bounds);
    if (!(isfinite(t.x) && isfinite(t.y) && isfinite(t.w) && isfinite(t.h)) || t.w <= 0.0f ||
        t.h <= 0.0f)
        return (optics_gfx_recti){0, 0, 0, 0};

    const int64_t cl = area.x;
    const int64_t ct = area.y;
    const int64_t cr = cl + (int64_t)area.w;
    const int64_t cb = ct + (int64_t)area.h;

    int64_t l = (int64_t)floor((double)t.x);
    int64_t tp = (int64_t)floor((double)t.y);
    int64_t r = (int64_t)ceil((double)t.x + (double)t.w);
    int64_t b = (int64_t)ceil((double)t.y + (double)t.h);
    if (l < cl)
        l = cl;
    if (tp < ct)
        tp = ct;
    if (r > cr)
        r = cr;
    if (b > cb)
        b = cb;
    if (r <= l || b <= tp)
        return (optics_gfx_recti){0, 0, 0, 0};

    return (optics_gfx_recti){
        .x = (int32_t)l, .y = (int32_t)tp, .w = (uint32_t)(r - l), .h = (uint32_t)(b - tp)};
}

/* Allocation shims: a GPU canvas uses the device's tracked allocator; a
 * headless CPU canvas (device == NULL) falls back to the C allocator. Both
 * return zeroed memory. Shared by the GPU and CPU constructors. */
void *optics_gfx_canvas_alloc(optics_gfx_device *d, size_t n) {
    if (d)
        return optics_gfx_internal_alloc(d, n);
    return calloc(1, n);
}
void optics_gfx_canvas_free(optics_gfx_device *d, void *p) {
    if (d)
        optics_gfx_internal_free(d, p);
    else
        free(p);
}

static bool canvas_grow_buf(optics_gfx_device *d, void **buf, uint32_t *cap, uint32_t needed,
                            size_t elem_size) {
    if (needed <= *cap)
        return true;
    uint32_t new_cap = *cap > 0 ? *cap : 64u;
    while (new_cap < needed) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    if ((size_t)new_cap > SIZE_MAX / elem_size) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "canvas scratch buffer size overflow");
        return false;
    }
    void *next = optics_gfx_canvas_alloc(d, (size_t)new_cap * elem_size);
    if (!next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "canvas scratch buffer growth out of memory");
        return false;
    }
    if (*buf && *cap > 0)
        memcpy(next, *buf, (size_t)(*cap) * elem_size);
    optics_gfx_canvas_free(d, *buf);
    *buf = next;
    *cap = new_cap;
    return true;
}

bool canvas_ensure_pts(optics_gfx_canvas *c, uint32_t needed) {
    return c && canvas_grow_buf(c->device, (void **)&c->scratch_pts, &c->scratch_pts_cap, needed,
                                sizeof(*c->scratch_pts));
}

bool canvas_ensure_contours(optics_gfx_canvas *c, uint32_t needed) {
    return c && canvas_grow_buf(c->device, (void **)&c->scratch_contours, &c->scratch_contours_cap,
                                needed, sizeof(*c->scratch_contours));
}

bool canvas_ensure_frames(optics_gfx_canvas *c, uint32_t needed) {
    return c && canvas_grow_buf(c->device, (void **)&c->scratch_frames, &c->scratch_frames_cap,
                                needed, sizeof(*c->scratch_frames));
}

bool canvas_ensure_outline(optics_gfx_canvas *c, uint32_t needed_pts, uint32_t needed_contours) {
    return c &&
           canvas_grow_buf(c->device, (void **)&c->scratch_outline_pts, &c->scratch_outline_pts_cap,
                           needed_pts, sizeof(*c->scratch_outline_pts)) &&
           canvas_grow_buf(c->device, (void **)&c->scratch_outline_contours,
                           &c->scratch_outline_contours_cap, needed_contours,
                           sizeof(*c->scratch_outline_contours));
}

static bool canvas_flatten_grow_cb(void *ctx, uint32_t need_pts, uint32_t need_cons,
                                   optics_gfx_point **pts, uint32_t *pts_cap,
                                   optics_gfx_canvas_contour **cons, uint32_t *cons_cap) {
    optics_gfx_canvas *c = ctx;
    if (need_pts > 0 && !canvas_ensure_pts(c, need_pts))
        return false;
    if (need_cons > 0 && !canvas_ensure_contours(c, need_cons))
        return false;
    *pts = c->scratch_pts;
    *pts_cap = c->scratch_pts_cap;
    *cons = c->scratch_contours;
    *cons_cap = c->scratch_contours_cap;
    return true;
}

flatten_multi canvas_flatten_path(optics_gfx_canvas *c, const optics_gfx_path *p,
                                  float pixel_scale) {
    if (!c)
        return (flatten_multi){0, 0};
    return flatten_path_to_contours_dyn(p, pixel_scale, c->scratch_pts, c->scratch_pts_cap,
                                        c->scratch_contours, c->scratch_contours_cap,
                                        canvas_flatten_grow_cb, c);
}

bool optics_gfx_canvas_alloc_scratch(optics_gfx_canvas *c) {
    optics_gfx_device *d = c->device;
    c->scratch_pts_cap = OPTICS_GFX_CANVAS_PATH_SCRATCH_CAP;
    c->scratch_verts_cap = OPTICS_GFX_CANVAS_PATH_SCRATCH_CAP * 3;
    c->scratch_contours_cap = OPTICS_GFX_CANVAS_MAX_CONTOURS;
    c->scratch_frames_cap = OPTICS_GFX_CANVAS_PATH_SCRATCH_CAP;
    c->scratch_pts = optics_gfx_canvas_alloc(d, c->scratch_pts_cap * sizeof(*c->scratch_pts));
    c->scratch_verts = optics_gfx_canvas_alloc(d, c->scratch_verts_cap * sizeof(*c->scratch_verts));
    c->scratch_contours =
        optics_gfx_canvas_alloc(d, c->scratch_contours_cap * sizeof(*c->scratch_contours));
    c->scratch_frames =
        optics_gfx_canvas_alloc(d, c->scratch_frames_cap * sizeof(*c->scratch_frames));
    /* A stroke body is one 4-point piece per segment; joins and caps add more,
     * and the buffers grow on demand beyond this. */
    c->scratch_outline_pts_cap = OPTICS_GFX_CANVAS_PATH_SCRATCH_CAP * 4;
    c->scratch_outline_contours_cap = OPTICS_GFX_CANVAS_PATH_SCRATCH_CAP * 2;
    c->scratch_outline_pts =
        optics_gfx_canvas_alloc(d, c->scratch_outline_pts_cap * sizeof(*c->scratch_outline_pts));
    c->scratch_outline_contours = optics_gfx_canvas_alloc(
        d, c->scratch_outline_contours_cap * sizeof(*c->scratch_outline_contours));
    return c->scratch_pts && c->scratch_verts && c->scratch_contours && c->scratch_frames &&
           c->scratch_outline_pts && c->scratch_outline_contours;
}

void optics_gfx_canvas_free_scratch(optics_gfx_canvas *c) {
    optics_gfx_device *d = c->device;
    optics_gfx_canvas_free(d, c->scratch_pts);
    optics_gfx_canvas_free(d, c->scratch_verts);
    optics_gfx_canvas_free(d, c->scratch_contours);
    optics_gfx_canvas_free(d, c->scratch_frames);
    optics_gfx_canvas_free(d, c->scratch_outline_pts);
    optics_gfx_canvas_free(d, c->scratch_outline_contours);
}

optics_gfx_result optics_gfx_canvas_create(const optics_gfx_canvas_desc *desc,
                                           optics_gfx_canvas **out) {
    if (!desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_CANVAS_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_CANVAS_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    /* Backend selection (Skia SkSurface-style factory). AUTO => GPU when a
     * surface is given, else the software backend. */
    optics_gfx_canvas_backend_kind kind = desc->backend;
    if (kind == OPTICS_GFX_CANVAS_BACKEND_AUTO)
        kind = desc->surface ? OPTICS_GFX_CANVAS_BACKEND_GPU : OPTICS_GFX_CANVAS_BACKEND_CPU;
    if (kind == OPTICS_GFX_CANVAS_BACKEND_CPU)
        return optics_gfx_canvas_cpu_create(desc->width, desc->height, desc->scale, out);

    *out = nullptr;
    if (kind != OPTICS_GFX_CANVAS_BACKEND_GPU)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_canvas_backend *backend = optics_gfx_canvas_backend_gpu();
    if (!backend)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (!desc->surface) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "GPU canvas requires a surface");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_device *device = desc->surface->device;
    optics_gfx_canvas *c = optics_gfx_internal_alloc(device, sizeof(*c));
    if (!c)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&c->ref_count, 1u);
    c->device = optics_gfx_device_retain(device);
    c->surface = optics_gfx_surface_retain(desc->surface);
    c->backend = backend;

    /* Content scale (device-pixel ratio); the base transform applies it. */
    c->content_scale = (desc->scale > 0.0f) ? desc->scale : 1.0f;
    c->states[0].transform = optics_gfx_mat3x2_scale(c->content_scale, c->content_scale);
    c->state_top = 0;
    c->plan_node = UINT32_MAX;

    /* Backend-private GPU state: pipeline-cache warm, formats, and owned
     * working-space targets. Kept entirely inside the backend so struct
     * optics_gfx_canvas carries no Vulkan types. */
    optics_gfx_result br = c->backend->canvas_init(c->backend, c);
    if (br != OPTICS_GFX_OK) {
        optics_gfx_surface_release(c->surface);
        optics_gfx_device_release(c->device);
        optics_gfx_internal_free(device, c);
        return br;
    }

    if (!optics_gfx_canvas_alloc_scratch(c)) {
        optics_gfx_canvas_free_scratch(c);
        c->backend->canvas_destroy(c->backend, c);
        optics_gfx_surface_release(c->surface);
        optics_gfx_device_release(c->device);
        optics_gfx_internal_free(device, c);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }

    *out = c;
    return OPTICS_GFX_OK;
}

optics_gfx_canvas *optics_gfx_canvas_retain(optics_gfx_canvas *c) {
    if (!c)
        return nullptr;
    atomic_fetch_add_explicit(&c->ref_count, 1u, memory_order_relaxed);
    return c;
}

void optics_gfx_canvas_release(optics_gfx_canvas *c) {
    if (!c)
        return;
    if (atomic_fetch_sub_explicit(&c->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    if (c->recording)
        (void)optics_gfx_canvas_end(c);
    /* Recorded segments retain images; release them before the backend
     * (and its image teardown) goes away. */
    canvas_record_pool_destroy(c);
    /* Backend owns all GPU resources (and any in-flight-frame wait). */
    c->backend->canvas_destroy(c->backend, c);

    optics_gfx_device *dev = c->device;
    optics_gfx_canvas_free_scratch(c);
    if (c->surface)
        optics_gfx_surface_release(c->surface);
    optics_gfx_canvas_free(dev, c);
    if (dev)
        optics_gfx_device_release(dev);
}

/* ------------------------------------------------------------------ */
/*  Pass envelope                                                     */
/* ------------------------------------------------------------------ */

static optics_gfx_result canvas_begin_pass_impl(optics_gfx_canvas *c, optics_gfx_frame *f,
                                                optics_gfx_image *target,
                                                const optics_gfx_canvas_pass_desc *desc) {
    if (!c || !desc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_CANVAS_PASS_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_CANVAS_PASS_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* Only the first rectangle of the set is used as the frame's render area
     * hint; see canvas_end_pass_impl / vk_end_pass for the per-rect handling.
     * The full set lives in the config, because a pass scoped to a region must
     * not write outside it. */
    if (desc->damage.count > 0 && !desc->damage.rects) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "Canvas damage set names a count but no rects");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    canvas_pass_config config = {
        .clear_color = desc->clear_color,
        .damage = desc->damage,
        .clear_extent = desc->clear_extent,
    };

    /* ADR-0149 decision 3: an over-capacity damage set degrades to the full
     * extent, never to a truncated list.
     *
     * This has to happen here, once, at the parse point. If it did not, the
     * per-rect helpers would silently drop the rectangles past the bound — and a
     * dropped region is never repainted, which is the stale-pixel failure the
     * whole damage pipeline exists to prevent. Over-covering costs one full
     * repaint; under-covering costs permanent corruption. */
    if (config.damage.count > OPTICS_GFX_DAMAGE_CAPACITY) {
        config.damage = (optics_gfx_damage){};
        config.clear_extent = true;
    }

#ifndef OPTICS_GFX_NATIVE
    /* ADR-0149: the localisation below rests on a *persistent* content image —
     * one buffer that partial passes accumulate onto and that every acquired
     * swapchain image is then copied from. If that image could not be created
     * (OOM or an unsupported format at swapchain creation), the surface falls
     * back to rendering directly into the acquired image, which is a rotation:
     * the same partial pass then advances only one image and the compositor
     * alternates between divergent buffers. That is exactly the 31/34/35/18/18
     * divergence ADR-0144 measured.
     *
     * So the fallback is only correct if the pass covers the whole extent, and
     * this is the one place that can tell. Widening here keeps the degraded
     * path correct at the cost of rasterisation; without it the degradation is
     * silent and permanent. */
    const bool windowed_without_content = c->surface && !c->surface->offscreen &&
                                          c->surface->content.image == VK_NULL_HANDLE && !target;
    if (windowed_without_content && (config.damage.count > 0 || !config.clear_extent)) {
        config.damage = (optics_gfx_damage){};
        config.clear_extent = true;
    }

#endif
    /* Take ownership of the damage rectangles for the lifetime of the pass.
     *
     * The descriptor is a *description*, not a lease on the caller's array: the
     * pass consults its scope on every draw and again at end_pass, long after
     * `optics_gfx_canvas_begin` has returned. Bindings routinely build the rect list
     * in a temporary container (the Rust binding's `CanvasPassOptions` owns a
     * `Vec`), so retaining the pointer was a use-after-free that silently
     * produced `count == 0` encodes and left stale pixels on screen. Copying
     * here makes the API's actual contract match its documentation and keeps
     * both backends independent of caller storage. */
    if (config.damage.count > 0) {
        memcpy(c->pass_damage_rects, config.damage.rects,
               (size_t)config.damage.count * sizeof(*c->pass_damage_rects));
        config.damage.rects = c->pass_damage_rects;
    } else {
        config.damage.rects = nullptr;
    }

    /* ADR-0149: a damage-scoped pass is legitimate on every destination,
     * including a swapchain image.
     *
     * ADR-0144 forbade it because a swapchain is a *rotation* of images and a
     * partial pass advances only the one it acquired — the images then hold
     * different patch sets and the compositor alternates between them
     * (measured: one rect arriving 31/34/35/18/18 times across five images).
     * The rule was sound; the alternative it rejected — a per-image "has this
     * image ever had a complete frame" flag — was rejected because it describes
     * initialisation, not steady state.
     *
     * The epoch history in `vulkan/frame.c` supplies what that flag could not:
     * each image records the content epoch it last presented, and the present
     * path copies exactly the union of write areas committed since then from
     * the persistent content image. The rotation therefore cannot diverge,
     * because divergence is repaired every time an image is reacquired rather
     * than assumed absent. */
    /* Unknown tagged extensions are ignored for forward compatibility,
     * matching the surface descriptor pNext parser. */
    const struct {
        optics_gfx_struct_type type;
        const void *next;
    } *extension = desc->next;
    while (extension) {
        extension = extension->next;
    }
    if (c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas pass begun twice without end");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    /* A GPU canvas records into a frame's command buffer; a CPU canvas has
     * none. `c->device != NULL` distinguishes them. */
    if (c->device && !f) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "GPU canvas requires an open frame");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* Ownership: the frame must belong to the canvas's surface (its command
     * buffer comes from that surface's per-slot pool) and a capture target
     * must live on the canvas's device — same check family as the effect
     * module's frame/filter/input device match. */
    if (c->device && f->surface != c->surface) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "Canvas pass frame belongs to a different surface");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (c->device && target && target->device != c->device) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "Canvas target image belongs to a different device");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    c->frame = f;
    c->state_top = 0;
    c->states[0].transform = optics_gfx_mat3x2_scale(c->content_scale, c->content_scale);
    c->pass_error = OPTICS_GFX_OK;
    /* Blend is draw-local state. Start every pass from the public Canvas
     * default so a terminal SRC/PLUS/MULTIPLY draw in the previous pass
     * cannot affect a fixed-SRC_OVER primitive in this one. */
    c->pending_blend = OPTICS_GFX_BLEND_SRC_OVER;

    optics_gfx_result r = c->backend->begin_pass(c->backend, c, f, target, &config);
    if (r != OPTICS_GFX_OK) {
        c->frame = nullptr;
        return r;
    }
    c->pass_count++;
    c->recording = true;
    c->pass_scissor = c->states[0].scissor;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_canvas_begin(optics_gfx_canvas *c,
                                          const optics_gfx_canvas_pass_desc *desc) {
    const optics_gfx_canvas_pass_desc defaults = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    if (!desc)
        desc = &defaults;
    if (!c || desc->type != OPTICS_GFX_TYPE_CANVAS_PASS_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid Canvas/pass descriptor");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas already recording");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    c->plan_node = UINT32_MAX;
    optics_gfx_image *image = nullptr;
    optics_gfx_target *target = nullptr;
    switch (desc->attachment.kind) {
    case OPTICS_GFX_CANVAS_ATTACHMENT_DEFAULT:
        break;
    case OPTICS_GFX_CANVAS_ATTACHMENT_IMAGE:
        image = desc->attachment.image;
        if (!image || !c->device)
            goto invalid;
        break;
    case OPTICS_GFX_CANVAS_ATTACHMENT_TARGET:
        target = desc->attachment.target;
        if (!target || target->is_cpu != (c->device == nullptr))
            goto invalid;
        if (target->in_use) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "target already in use");
            return OPTICS_GFX_ERROR_INVALID_STATE;
        }
        if (!target->is_cpu) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "GPU canvas requires OPTICS_GFX_CANVAS_ATTACHMENT_IMAGE or SURFACE");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        break;
    default:
        goto invalid;
    }
    if (!c->device && desc->frame)
        goto invalid;
#ifndef OPTICS_GFX_NATIVE
    /* ADR-0147: a canvas pass is a pass boundary, and the only place compute
     * may be inserted. Flush every deferred pass the previous pass's draws
     * required, so its output is written before this pass samples it — and
     * every deferred pass that reads the image this pass is about to
     * overwrite, so it reads the contents it was registered against rather
     * than this pass's (write-after-read). */
    if (desc->frame && desc->frame->surface) {
        optics_gfx_plan_require_readers(&desc->frame->plan,
                                        image ? optics_gfx_image_plan_handle(image)
                                              : (const void *)desc->frame->surface);
        optics_gfx_plan_flush(&desc->frame->plan, optics_gfx_frame_vk_command_buffer(desc->frame));
    }
#endif
    /* ADR-0089 1B-1: compile the Canvas pass into the frame's RenderPlan and
     * validate its target/resource contract before the backend opens a pass.
     * The backend remains authoritative until 1B-4; this is the compile gate,
     * not a second executor. */
    if (desc->frame && desc->frame->surface) {
        optics_gfx_render_plan *plan = &desc->frame->render_plan;
        plan->target.scale = c->content_scale;
        const void *resource =
            image ? optics_gfx_image_plan_handle(image) : (const void *)desc->frame->surface;
        optics_gfx_render_region region = {.full = true};
        if (!desc->clear_extent && desc->damage.count > 0 &&
            desc->damage.count <= OPTICS_GFX_RENDER_PLAN_MAX_REGION_RECTS) {
            region.full = false;
            region.count = desc->damage.count;
            for (uint32_t i = 0; i < desc->damage.count; ++i)
                region.rects[i] = desc->damage.rects[i];
        }
        optics_gfx_render_access access = {
            .resource = {OPTICS_GFX_RENDER_RESOURCE_IMAGE, resource, 0},
            .mode = OPTICS_GFX_RENDER_ACCESS_WRITE,
            .region = region,
        };
        /* Order the pass after the previous node (submission order), after the
         * last writer of its destination (write-after-write), and after every
         * node that read the destination since (write-after-read). Readers of
         * an earlier version are ordered behind that writer already. */
        uint32_t deps[OPTICS_GFX_RENDER_PLAN_MAX_DEPENDENCIES] = {};
        uint32_t dep_count = 0;
        const uint32_t last_writer = optics_gfx_render_plan_last_writer(plan, resource);
        for (uint32_t k = plan->node_count; k-- > 0;) {
            bool needed = k + 1u == plan->node_count || k == last_writer;
            for (uint32_t a = 0; !needed && a < plan->nodes[k].access_count; ++a) {
                const optics_gfx_render_access *ra =
                    optics_gfx_render_plan_access(plan, &plan->nodes[k], a);
                needed = (last_writer == UINT32_MAX || k > last_writer) &&
                         ra->mode == OPTICS_GFX_RENDER_ACCESS_READ &&
                         ra->resource.kind == OPTICS_GFX_RENDER_RESOURCE_IMAGE &&
                         ra->resource.handle == resource;
            }
            if (!needed)
                continue;
            if (dep_count == OPTICS_GFX_RENDER_PLAN_MAX_DEPENDENCIES) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE,
                                "Canvas pass overwrites an image read by more passes than the "
                                "RenderPlan can order");
                return OPTICS_GFX_ERROR_OUT_OF_RANGE;
            }
            deps[dep_count++] = k;
        }
        const optics_gfx_render_node_desc node = {
            .kind = OPTICS_GFX_RENDER_NODE_CANVAS,
            .label = "canvas.pass",
            .accesses = &access,
            .access_count = 1,
            .dependencies = deps,
            .dependency_count = dep_count,
            .required_capabilities = OPTICS_GFX_RENDER_CAP_COLOR_ATTACHMENT,
        };
        uint32_t node_index = UINT32_MAX;
        optics_gfx_result plan_result = optics_gfx_render_plan_add_node(plan, &node, &node_index);
        if (plan_result == OPTICS_GFX_OK)
            plan_result = optics_gfx_render_plan_validate_reported(plan);
        if (plan_result != OPTICS_GFX_OK) {
            if (node_index != UINT32_MAX && plan->node_count == node_index + 1u)
                plan->node_count = node_index;
            return plan_result;
        }
        c->plan_node = node_index;
    }
    if (target)
        c->cpu_target = (canvas_cpu_target){
            .pixels = target->cpu_buffer,
            .stride = target->cpu_stride,
            .width = target->width,
            .height = target->height,
        };
    optics_gfx_result result = canvas_begin_pass_impl(c, desc->frame, image, desc);
    if (result != OPTICS_GFX_OK) {
        /* The compile gate admitted the node, but no pass was opened. Remove it
         * rather than leaving the plan describing a pass that never recorded. */
        if (c->plan_node != UINT32_MAX && desc->frame) {
            optics_gfx_render_plan *plan = &desc->frame->render_plan;
            if (plan->node_count == c->plan_node + 1u)
                plan->node_count = c->plan_node;
        }
        c->plan_node = UINT32_MAX;
        c->cpu_target = (canvas_cpu_target){};
        return result;
    }
    c->bound_target = optics_gfx_target_retain(target);
    if (target)
        target->in_use = true;
    if (image)
        (void)optics_gfx_image_retain(image);
    return OPTICS_GFX_OK;
invalid:
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                    "attachment/context does not match Canvas backend");
    return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}

optics_gfx_result optics_gfx_canvas_end(optics_gfx_canvas *c) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "Canvas pass termination does not match active pass");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (c->state_top || c->record_depth) {
        if (c->pass_error == OPTICS_GFX_OK)
            c->pass_error = OPTICS_GFX_ERROR_INVALID_STATE;
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "unbalanced Canvas state/cache stack at end");
        while (c->record_depth) {
            optics_gfx_canvas_cache_entry entry = optics_gfx_canvas_cache_end(c);
            optics_gfx_canvas_cache_release(c, entry);
        }
        while (c->state_top)
            optics_gfx_canvas_restore(c);
    }
    optics_gfx_result result = c->pass_error;
    /* ADR-0089 1B-2B: draws may have appended sampled-image reads to this
     * pass's node while it recorded. Re-validate before the output transform
     * consumes the pass's write: a read the plan cannot order fails closed. */
    if (c->plan_node != UINT32_MAX && c->frame && c->frame->surface) {
        optics_gfx_result plan_result =
            optics_gfx_render_plan_validate_reported(&c->frame->render_plan);
        if (plan_result != OPTICS_GFX_OK) {
            if (c->pass_error == OPTICS_GFX_OK)
                c->pass_error = plan_result;
            result = plan_result;
        }
    }
    c->plan_node = UINT32_MAX;
    c->backend->end_pass(c->backend, c);

    c->cpu_target = (canvas_cpu_target){};
    if (c->bound_target) {
        c->bound_target->in_use = false;
        optics_gfx_target_release(c->bound_target);
        c->bound_target = nullptr;
    }

    optics_gfx_image_release(c->target);
    c->target = nullptr;
    c->target_pass = false;
    c->frame = nullptr;
    c->recording = false;
    c->pass_error = OPTICS_GFX_OK;
    return result;
}

const uint8_t *optics_gfx_canvas_read_pixels(optics_gfx_canvas *c, uint32_t *width,
                                             uint32_t *height, uint32_t *stride) {
    if (!c || c->recording || !c->backend->read_pixels)
        return nullptr;
    return c->backend->read_pixels(c->backend, c, width, height, stride);
}

/* ------------------------------------------------------------------ */
/*  State stack                                                       */
/* ------------------------------------------------------------------ */

void optics_gfx_canvas_save(optics_gfx_canvas *c) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (!c)
        return;
    if (c->state_top + 1 >= OPTICS_GFX_CANVAS_MAX_STATES) {
        /* Stack overflow: previously this was a silent no-op, leaving
         * the caller's save/restore pairing stranded with no diagnostic.
         * Surface the failure through both the device logger (visible
         * in any gfx-log-equipped app) and the thread-local error
         * slot, so the caller can detect via optics_gfx_get_last_error. */
        if (c->device && c->device->log) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "optics_gfx_canvas_save: state stack overflow (depth > %d); "
                     "save was a no-op — check for unbalanced save/restore",
                     OPTICS_GFX_CANVAS_MAX_STATES);
            c->device->log(OPTICS_GFX_LOG_ERROR, "optics_gfx_canvas_save", 0, "%s", buf,
                           c->device->log_user);
        }
        canvas_fail(c, OPTICS_GFX_ERROR_OUT_OF_RANGE, "Canvas state stack overflow");
        return;
    }
    c->states[c->state_top + 1] = c->states[c->state_top];
    c->state_top++;
    c->states[c->state_top].is_layer = false;
    c->states[c->state_top].layer_opacity = 1.0f;
}

void optics_gfx_canvas_save_layer(optics_gfx_canvas *c,
                                  const optics_gfx_canvas_save_layer_opts *opts) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (!opts) {
        c->pass_error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        return;
    }
    const optics_gfx_rect *bounds = opts->bounds;
    float opacity = opts->opacity;
    if (c->pass_error != OPTICS_GFX_OK)
        return;
    if (!isfinite(opacity) || opacity < 0.0f || opacity > 1.0f ||
        !isfinite(opts->corner_radii.tl) || opts->corner_radii.tl < 0.0f ||
        !isfinite(opts->corner_radii.tr) || opts->corner_radii.tr < 0.0f ||
        !isfinite(opts->corner_radii.br) || opts->corner_radii.br < 0.0f ||
        !isfinite(opts->corner_radii.bl) || opts->corner_radii.bl < 0.0f ||
        !isfinite(opts->corner_curvature) || opts->corner_curvature < 0.0f ||
        opts->corner_curvature > 1.0f) {
        c->pass_error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        return;
    }
    if (!c->backend->save_layer || !c->backend->restore_layer) {
        c->pass_error = OPTICS_GFX_ERROR_UNSUPPORTED;
        return;
    }
    if (c->state_top + 1 >= OPTICS_GFX_CANVAS_MAX_STATES) {
        if (c->device && c->device->log) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "optics_gfx_canvas_save_layer: state stack overflow (depth > %d); "
                     "save_layer was a no-op — check for unbalanced save/restore",
                     OPTICS_GFX_CANVAS_MAX_STATES);
            c->device->log(OPTICS_GFX_LOG_ERROR, "optics_gfx_canvas_save_layer", 0, "%s", buf,
                           c->device->log_user);
        }
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE,
                        "optics_gfx_canvas_save_layer: state stack overflow");
        c->pass_error = OPTICS_GFX_ERROR_OUT_OF_RANGE;
        return;
    }
    const optics_gfx_canvas_state *cur = &c->states[c->state_top];
    const optics_gfx_recti area = canvas_bounds_to_device(cur, bounds);
    optics_gfx_layer_clip clip = {};
    if (bounds && bounds->w > 0.0f && bounds->h > 0.0f &&
        (opts->corner_radii.tl > 0.0f || opts->corner_radii.tr > 0.0f ||
         opts->corner_radii.br > 0.0f || opts->corner_radii.bl > 0.0f)) {
        optics_gfx_rect dev_rect = optics_gfx_mat3x2_transform_rect(cur->transform, *bounds);
        float sx = hypotf(cur->transform.m[0], cur->transform.m[1]);
        float sy = hypotf(cur->transform.m[2], cur->transform.m[3]);
        float scale = 0.5f * (sx + sy);
        if (dev_rect.w > 0.0f && dev_rect.h > 0.0f && isfinite(scale) && scale > 0.0f) {
            optics_gfx_corner_radii scaled = {
                opts->corner_radii.tl > 0.0f ? opts->corner_radii.tl * scale : 0.0f,
                opts->corner_radii.tr > 0.0f ? opts->corner_radii.tr * scale : 0.0f,
                opts->corner_radii.br > 0.0f ? opts->corner_radii.br * scale : 0.0f,
                opts->corner_radii.bl > 0.0f ? opts->corner_radii.bl * scale : 0.0f,
            };
            clip.rect = dev_rect;
            clip.radii = optics_gfx_corner_radii_normalize(scaled, dev_rect.w, dev_rect.h);
            clip.curvature = isfinite(opts->corner_curvature)
                                 ? fminf(fmaxf(opts->corner_curvature, 0.0f), 1.0f)
                                 : 0.0f;
            clip.active = clip.radii.tl > 0.0f || clip.radii.tr > 0.0f || clip.radii.br > 0.0f ||
                          clip.radii.bl > 0.0f;
        }
    }
    optics_gfx_result result =
        c->backend->save_layer(c->backend, c, &area, opacity, clip.active ? &clip : nullptr);
    if (result != OPTICS_GFX_OK) {
        c->pass_error = result;
        return;
    }
    c->states[c->state_top + 1] = c->states[c->state_top];
    c->state_top++;
    c->states[c->state_top].is_layer = true;
    c->states[c->state_top].layer_opacity = opacity;

    uint32_t depth = c->state_top;
    if (depth > c->layer_depth_peak)
        c->layer_depth_peak = depth;
    size_t layer_bytes = (size_t)c->fb_width * c->fb_height * 8;
    c->transient_bytes_allocated += layer_bytes;

    /* Bounds are allocation hints. Only an explicit clip truncates content. */
}

void optics_gfx_canvas_restore(optics_gfx_canvas *c) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (c->state_top == 0) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_STATE, "Canvas restore without save");
        return;
    }
    bool was_layer = c->states[c->state_top].is_layer;
    c->state_top--;
    c->backend->set_scissor(c->backend, c, c->states[c->state_top].scissor);
    if (was_layer && c->backend && c->backend->restore_layer) {
        c->backend->restore_layer(c->backend, c);
    }
}

void optics_gfx_canvas_translate(optics_gfx_canvas *c,
                                 const optics_gfx_canvas_translate_opts *opts) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }
    if (!opts) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    float x = opts->x;
    float y = opts->y;
    if (!(isfinite(x) && isfinite(y))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    optics_gfx_canvas_state *s = &c->states[c->state_top];
    s->transform = optics_gfx_mat3x2_multiply(s->transform, optics_gfx_mat3x2_translate(x, y));
}

void optics_gfx_canvas_scale(optics_gfx_canvas *c, const optics_gfx_canvas_scale_opts *opts) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }
    if (!opts) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    float sx = opts->sx;
    float sy = opts->sy;
    if (!(isfinite(sx) && isfinite(sy))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    optics_gfx_canvas_state *s = &c->states[c->state_top];
    s->transform = optics_gfx_mat3x2_multiply(s->transform, optics_gfx_mat3x2_scale(sx, sy));
}

void optics_gfx_canvas_rotate(optics_gfx_canvas *c, float radians) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (!c)
        return;
    if (!(isfinite(radians))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    optics_gfx_canvas_state *s = &c->states[c->state_top];
    s->transform = optics_gfx_mat3x2_multiply(s->transform, optics_gfx_mat3x2_rotate(radians));
}

void optics_gfx_canvas_set_scale(optics_gfx_canvas *c, float scale) {
    if (!c)
        return;
    c->content_scale = (scale > 0.0f) ? scale : 1.0f;
    /* If set between begin/end, refresh the base transform so the change
     * takes effect this frame (callers usually set it before begin). */
    if (c->recording && c->state_top == 0)
        c->states[0].transform = optics_gfx_mat3x2_scale(c->content_scale, c->content_scale);
}

float optics_gfx_canvas_get_scale(const optics_gfx_canvas *c) {
    if (!c)
        return 1.0f;
    /* The *effective* scale: the active transform's pixel scale, so callers
     * (e.g. glyph) rasterise to match whether the scale comes from the
     * content-scale base transform or a manual optics_gfx_canvas_scale on top. */
    return optics_gfx_canvas_mat3x2_pixel_scale(c->states[c->state_top].transform);
}

void optics_gfx_canvas_transform(optics_gfx_canvas *c, optics_gfx_mat3x2 m) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (!c)
        return;
    if (!(isfinite(m.m[0]) && isfinite(m.m[1]) && isfinite(m.m[2]) && isfinite(m.m[3]) &&
          isfinite(m.m[4]) && isfinite(m.m[5]))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    optics_gfx_canvas_state *s = &c->states[c->state_top];
    s->transform = optics_gfx_mat3x2_multiply(s->transform, m);
}

void optics_gfx_canvas_clip_rect(optics_gfx_canvas *c, optics_gfx_rect r) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "Canvas command requires an active pass");
        return;
    }

    if (!c)
        return;

    if (!(canvas_finite_rect(r))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "non-finite Canvas transform/clip");
        return;
    }
    optics_gfx_canvas_state *state = &c->states[c->state_top];
    optics_gfx_rect transformed = optics_gfx_mat3x2_transform_rect(state->transform, r);
    optics_gfx_recti current = state->scissor;
    int64_t current_left = current.x;
    int64_t current_top = current.y;
    int64_t current_right = current_left + (int64_t)current.w;
    int64_t current_bottom = current_top + (int64_t)current.h;
    optics_gfx_recti sc = {current.x, current.y, 0, 0};

    if (isfinite(transformed.x) && isfinite(transformed.y) && isfinite(transformed.w) &&
        isfinite(transformed.h) && transformed.w > 0.0f && transformed.h > 0.0f) {
        double left_d = floor((double)transformed.x);
        double top_d = floor((double)transformed.y);
        double right_d = ceil((double)transformed.x + (double)transformed.w);
        double bottom_d = ceil((double)transformed.y + (double)transformed.h);
        int64_t left = current_left;
        int64_t top = current_top;
        int64_t right = current_right;
        int64_t bottom = current_bottom;

        if (left_d > (double)left)
            left = left_d < (double)current_right ? (int64_t)left_d : current_right;
        if (top_d > (double)top)
            top = top_d < (double)current_bottom ? (int64_t)top_d : current_bottom;
        if (right_d < (double)right)
            right = right_d > (double)current_left ? (int64_t)right_d : current_left;
        if (bottom_d < (double)bottom)
            bottom = bottom_d > (double)current_top ? (int64_t)bottom_d : current_top;

        if (right > left && bottom > top) {
            sc.x = (int32_t)left;
            sc.y = (int32_t)top;
            sc.w = (uint32_t)(right - left);
            sc.h = (uint32_t)(bottom - top);
        }
    }

    state->scissor = sc;
    c->backend->set_scissor(c->backend, c, sc);
}

uint64_t optics_gfx_canvas_dropped_draws(const optics_gfx_canvas *c) {
    return c ? c->dropped_draws : 0;
}

uint64_t optics_gfx_canvas_submit_calls(const optics_gfx_canvas *c) {
    return c ? c->submit_calls : 0;
}

uint64_t optics_gfx_canvas_recorded_draws(const optics_gfx_canvas *c) {
    return c ? c->recorded_draws : 0;
}

void canvas_fail(optics_gfx_canvas *c, optics_gfx_result result, const char *message) {
    if (c->pass_error == OPTICS_GFX_OK) {
        c->pass_error = result;
        OPTICS_GFX_FAIL(result, message);
    }
}

optics_gfx_render_plan_stats optics_gfx_canvas_get_plan_stats(const optics_gfx_canvas *c) {
    if (!c)
        return (optics_gfx_render_plan_stats){};
    return (optics_gfx_render_plan_stats){
        .pass_count = c->pass_count,
        .layer_depth_peak = c->layer_depth_peak,
        .transient_bytes_allocated = c->transient_bytes_allocated,
        .transient_bytes_aliased_saved = c->transient_bytes_aliased_saved,
    };
}
