#include "state.h"
#include "stream.h"
#include <optics/gfx/math.h>

typedef struct chain {
    optics_gfx_struct_type type;
    const void *next;
} chain;

optics_gfx_result optics_gfx_device_create(const optics_gfx_device_desc *desc,
                                           optics_gfx_device **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!desc || desc->type != OPTICS_GFX_TYPE_DEVICE_DESC ||
        !!desc->allocator.alloc != !!desc->allocator.free ||
        desc->validation > OPTICS_GFX_VALIDATION_ON)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if ((desc->headless && desc->presentation) ||
        desc->presentation > OPTICS_GFX_NATIVE_SURFACE_ANDROID)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->presentation == OPTICS_GFX_NATIVE_SURFACE_ANDROID || !native_has_device ||
        desc->required_instance_extension_count || desc->required_device_extension_count)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    const optics_gfx_observe_opts *observe = nullptr;
    bool features = false;
    for (const chain *p = desc->next; p; p = p->next) {
        if (p->type == OPTICS_GFX_TYPE_OBSERVE_OPTS) {
            if (observe)
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            observe = (const void *)p;
        } else if (p->type == OPTICS_GFX_TYPE_DEVICE_FEATURES_DESC) {
            if (features)
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            features = true;
            if (((const optics_gfx_device_features_desc *)p)->required)
                return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        /* Unknown tagged extensions are ignored for forward compatibility,
         * matching vulkan/device.c and the descriptor ABI policy. */
    }
    optics_gfx_device *d = calloc(1, sizeof *d);
    if (!d)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&d->refs, 1);
    atomic_init(&d->next_image, 1);
    d->allocator = desc->allocator;
    d->log = desc->log;
    d->log_user = desc->log_user;
    if (!optics_gfx_platform_mutex_init(&d->lock)) {
        free(d);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_result r = optics_gfx_observe_init(d, observe);
    if (r == OPTICS_GFX_OK)
        r = native_open(desc, &d->gpu);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_observe_destroy(d);
        optics_gfx_platform_mutex_destroy(&d->lock);
        free(d);
        OPTICS_GFX_FAIL(r, "native GPU initialization failed");
        return r;
    }
    *out = d;
    return OPTICS_GFX_OK;
}

optics_gfx_device *optics_gfx_device_retain(optics_gfx_device *d) {
    if (d)
        atomic_fetch_add(&d->refs, 1);
    return d;
}

void optics_gfx_device_release(optics_gfx_device *d) {
    if (!d || atomic_fetch_sub(&d->refs, 1) != 1)
        return;
    native_close(d->gpu);
    optics_gfx_observe_destroy(d);
    optics_gfx_platform_mutex_destroy(&d->lock);
    free(d);
}

/* Desktop completes submissions under the lock. The single-threaded WebGPU
 * bridge owns the queued work after submit and exposes a separate async fence. */
optics_gfx_result optics_gfx_device_wait_idle(const optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_wait_idle)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_platform_mutex *lock = &((optics_gfx_device *)d)->lock;
    optics_gfx_platform_mutex_lock(lock);
    const optics_gfx_result status = native_device_status(d->gpu);
    optics_gfx_platform_mutex_unlock(lock);
    return status;
}
optics_gfx_device_feature_flags optics_gfx_device_enabled_features(const optics_gfx_device *d) {
    return 0;
}
bool optics_gfx_device_get_drm_identity(const optics_gfx_device *d,
                                        optics_gfx_drm_device_identity *out) {
    if (out)
        *out = (optics_gfx_drm_device_identity){};
    return false;
}
void optics_gfx_device_memory_stats(optics_gfx_device *d, optics_gfx_memory_stats *out) {
    if (out)
        *out = (optics_gfx_memory_stats){};
}
void optics_gfx_device_memory_budget(const optics_gfx_device *d, optics_gfx_memory_budget *out) {
    if (out)
        *out = (optics_gfx_memory_budget){};
}

static native_extent extent(uint32_t width, uint32_t height) {
    return (native_extent){width, height, (width * 4u + 255u) & ~255u};
}
static bool valid_extent(uint32_t w, uint32_t h) {
    return w && h && w <= 16384 && h <= 16384;
}

optics_gfx_result optics_gfx_surface_create(optics_gfx_device *d,
                                            const optics_gfx_surface_desc *desc,
                                            optics_gfx_surface **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_SURFACE_DESC || desc->vk_surface_khr ||
        !valid_extent(desc->width, desc->height))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_surface_native_desc *window = nullptr;
    const optics_gfx_surface_readback_desc *readback = nullptr;
    const optics_gfx_surface_color_space_desc *color = nullptr;
    const optics_gfx_surface_offscreen_format_desc *formats = nullptr;
    for (const chain *p = desc->next; p; p = p->next) {
        if (p->type == OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC && !window)
            window = (const void *)p;
        else if (p->type == OPTICS_GFX_TYPE_SURFACE_READBACK_DESC && !readback)
            readback = (const void *)p;
        else if (p->type == OPTICS_GFX_TYPE_SURFACE_COLOR_SPACE_DESC) {
            if (color)
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            color = (const void *)p;
        } else if (p->type == OPTICS_GFX_TYPE_SURFACE_OFFSCREEN_FORMAT_DESC) {
            if (formats)
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            formats = (const void *)p;
        } else
            return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    /* These drivers expose one format and one encoding. Validate the
     * complete lists, then keep only the selected values across resizes. */
    const optics_gfx_format format = native_surface_format();
    const optics_gfx_color_space srgb = OPTICS_GFX_COLOR_SPACE_SRGB;
    bool supported = true;
    if (color) {
        if (!color->spaces || !color->space_count)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        bool found = false;
        for (uint32_t i = 0; i < color->space_count; ++i) {
            if (!optics_gfx_color_space_is_valid(color->spaces[i]))
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            found |= optics_gfx_color_space_equal(color->spaces[i], srgb);
        }
        supported = found;
    }
    if (!window && formats) {
        if (!formats->formats || !formats->format_count)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        bool found = false;
        for (uint32_t i = 0; i < formats->format_count; ++i) {
            if (!optics_gfx_is_offscreen_format(formats->formats[i]))
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            found |= formats->formats[i] == format;
        }
        supported &= found;
    }
    if (!supported)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_surface *s = optics_gfx_internal_alloc(d, sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    const native_surface_config config = {.window = window,
                                          .extent = extent(desc->width, desc->height),
                                          .vsync = desc->vsync,
                                          .require_readback =
                                              readback && readback->require_readback};
    optics_gfx_result r = native_create(d->gpu, &config, &s->gpu);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, s);
        return r;
    }
    atomic_init(&s->refs, 1);
    s->device = optics_gfx_device_retain(d);
    s->offscreen = !window;
    s->require_readback = config.require_readback;
    optics_gfx_surface_invalidate_damage(s);
    s->info = (optics_gfx_surface_info){.width = desc->width,
                                        .height = desc->height,
                                        .image_count = window ? 2 : 1,
                                        .format = format,
                                        .color_space = srgb,
                                        .content_space = srgb,
                                        .present_mode = window ? OPTICS_GFX_PRESENT_MODE_FIFO
                                                               : OPTICS_GFX_PRESENT_MODE_NONE};
    if (window && !desc->vsync)
        s->info.present_mode = window->kind == OPTICS_GFX_NATIVE_SURFACE_WIN32
                                   ? OPTICS_GFX_PRESENT_MODE_MAILBOX
                                   : OPTICS_GFX_PRESENT_MODE_IMMEDIATE;
    *out = s;
    return OPTICS_GFX_OK;
}

optics_gfx_surface *optics_gfx_surface_retain(optics_gfx_surface *s) {
    if (s)
        atomic_fetch_add(&s->refs, 1);
    return s;
}
static void drop_refs(optics_gfx_frame *f);

static void frame_reset(optics_gfx_frame *f) {
    if (!f)
        return;
    f->trace = nullptr;
    drop_refs(f);
    f->pass = false;
    f->state = OPTICS_GFX_FRAME_STATE_INVALID;
}

void optics_gfx_surface_release(optics_gfx_surface *s) {
    if (!s || atomic_fetch_sub(&s->refs, 1) != 1)
        return;
    optics_gfx_device *d = s->device;
    frame_reset(&s->frame);
    optics_gfx_buffer_release(s->transient);
    optics_gfx_readback_release(s->capture);
    native_destroy(s->gpu);
    optics_gfx_internal_free(d, s->words);
    optics_gfx_internal_free(d, s->frame.refs);
    optics_gfx_internal_free(d, s);
    optics_gfx_device_release(d);
}
void optics_gfx_surface_get_info(const optics_gfx_surface *s, optics_gfx_surface_info *out) {
    if (out)
        *out = s ? s->info : (optics_gfx_surface_info){};
}
static bool busy(const optics_gfx_surface *s) {
    return s->frame.state == OPTICS_GFX_FRAME_STATE_RECORDING ||
           s->frame.state == OPTICS_GFX_FRAME_STATE_SUBMITTED;
}
optics_gfx_result optics_gfx_surface_resize(optics_gfx_surface *s, uint32_t w, uint32_t h) {
    if (!s || !valid_extent(w, h))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (busy(s))
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_result r = native_resize(s->gpu, extent(w, h));
    if (r == OPTICS_GFX_OK) {
        optics_gfx_readback_release(s->capture);
        s->capture = nullptr;
        s->initialized = false;
        optics_gfx_surface_invalidate_damage(s);
        s->info.width = w;
        s->info.height = h;
        s->ready = false;
    }
    return r;
}

bool optics_gfx_frame_track_resource(optics_gfx_frame *f, void *p, void *(*retain)(void *),
                                     void (*release)(void *)) {
    if (!f || !p || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return false;
    for (size_t i = 0; i < f->count; i++)
        if (f->refs[i].object == p)
            return true;
    if (f->count == f->capacity) {
        size_t cap = f->capacity ? 2 * f->capacity : 32;
        optics_gfx_device *d = f->surface->device;
        native_ref *refs = optics_gfx_internal_alloc(d, cap * sizeof *refs);
        if (!refs) {
            f->error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            return false;
        }
        if (f->count)
            memcpy(refs, f->refs, f->count * sizeof *refs);
        optics_gfx_internal_free(d, f->refs);
        f->refs = refs;
        f->capacity = cap;
    }
    f->refs[f->count++] = (native_ref){.object = retain(p), .release = release};
    return true;
}
static void drop_refs(optics_gfx_frame *f) {
    while (f->count) {
        native_ref r = f->refs[--f->count];
        r.release(r.object);
    }
}
optics_gfx_result optics_gfx_surface_begin_frame(optics_gfx_surface *s,
                                                 const optics_gfx_frame_begin_desc *desc,
                                                 optics_gfx_frame **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!s || (desc && desc->type != OPTICS_GFX_TYPE_FRAME_BEGIN_DESC))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (busy(s))
        return OPTICS_GFX_ERROR_BUSY;
    optics_gfx_frame *f = &s->frame;
    f->damage.count = 0;
    f->damage_full = !desc || desc->damage_full || desc->damage.count > OPTICS_GFX_DAMAGE_CAPACITY;
    if (!f->damage_full) {
        if (desc->damage.count && !desc->damage.rects)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        for (uint32_t i = 0; i < desc->damage.count; i++) {
            if (!optics_gfx_rect_set_append_disjoint(f->damage.rects, &f->damage.count,
                                                     OPTICS_GFX_DAMAGE_CAPACITY,
                                                     desc->damage.rects[i])) {
                f->damage_full = true;
                f->damage.count = 0;
                break;
            }
        }
    }
    f->repaint_full = f->damage_full || !s->damage_history.committed;
    f->repaint = f->damage;
    f->surface = s;
    f->error = OPTICS_GFX_OK;
    f->pass = false;
    f->trace = nullptr;
    f->region = (optics_gfx_readback_region){};
    s->cursor = 0;
    s->used = 0;
    s->ready = false;
    optics_gfx_render_target target = {.width = s->info.width,
                                       .height = s->info.height,
                                       .format = s->info.format,
                                       .color_space = s->info.content_space,
                                       .scale = 1,
                                       .sample_count = 1,
                                       .load = true,
                                       .store = true,
                                       .capabilities = OPTICS_GFX_RENDER_CAP_SAMPLED_IMAGE |
                                                       OPTICS_GFX_RENDER_CAP_COLOR_ATTACHMENT};
    optics_gfx_render_plan_init(&f->render_plan, &target);
    f->state = OPTICS_GFX_FRAME_STATE_RECORDING;
    *out = f;
    return OPTICS_GFX_OK;
}
optics_gfx_frame_state optics_gfx_frame_get_state(const optics_gfx_frame *f) {
    return f ? f->state : OPTICS_GFX_FRAME_STATE_INVALID;
}
bool optics_gfx_frame_has_active_pass(const optics_gfx_frame *f) {
    return f && f->pass;
}
optics_gfx_device *optics_gfx_frame_device(const optics_gfx_frame *f) {
    return f && f->surface ? f->surface->device : nullptr;
}
void optics_gfx_frame_get_target_info(const optics_gfx_frame *f,
                                      optics_gfx_frame_target_info *out) {
    if (!out)
        return;
    *out = (optics_gfx_frame_target_info){};
    if (f && f->surface) {
        const optics_gfx_surface_info *i = &f->surface->info;
        *out = (optics_gfx_frame_target_info){i->width, i->height, i->format};
    }
}
void optics_gfx_surface_invalidate_damage(optics_gfx_surface *s) {
    if (!s)
        return;
    optics_gfx_damage_history_reset(&s->damage_history);
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
}
void optics_gfx_frame_set_present_trace(optics_gfx_frame *f, optics_gfx_present_trace *t) {
    if (f)
        f->trace = t && t->now_ns ? t : nullptr;
}
uint32_t optics_gfx_frame_index(const optics_gfx_frame *f) {
    return 0;
}
uint32_t optics_gfx_frame_image_index(const optics_gfx_frame *f) {
    return 0;
}
uint32_t optics_gfx_surface_last_slot(const optics_gfx_surface *s) {
    return s && s->initialized ? 0 : UINT32_MAX;
}

optics_gfx_result optics_gfx_frame_request_readback_region(optics_gfx_frame *f,
                                                           const optics_gfx_readback_region *r) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    const optics_gfx_surface_info *i = &f->surface->info;
    if (!r || !r->width || !r->height || r->width > i->width || r->height > i->height ||
        r->x > i->width - r->width || r->y > i->height - r->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_readback)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    f->region = *r;
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_frame_request_readback(optics_gfx_frame *f) {
    if (!f || !f->surface)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    return optics_gfx_frame_request_readback_region(
        f, &(optics_gfx_readback_region){0, 0, f->surface->info.width, f->surface->info.height});
}
optics_gfx_result optics_gfx_frame_submit(optics_gfx_frame *f) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || f->pass)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (f->error != OPTICS_GFX_OK)
        return f->error;
    optics_gfx_surface *s = f->surface;
    if (!s->used)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if ((s->offscreen || s->require_readback) && !f->region.width)
        f->region = (optics_gfx_readback_region){0, 0, s->info.width, s->info.height};
    if (f->region.width) {
        optics_gfx_result prep =
            optics_gfx_surface_prepare_readback_region(s, f->region.width, f->region.height);
        if (prep != OPTICS_GFX_OK)
            return prep;
    }
    optics_gfx_platform_mutex_lock(&s->device->lock);
    if (!s->initialized && !f->render_plan.indexed)
        s->words[2] |= NATIVE_RESET;
    optics_gfx_result r = native_submit(s->gpu, s->words, s->used * 4ull, f->region.width != 0);
    optics_gfx_platform_mutex_unlock(&s->device->lock);
    if (r == OPTICS_GFX_OK) {
        s->initialized = true;
        optics_gfx_damage_history_commit(&s->damage_history, f->damage.rects, f->damage.count,
                                         f->damage_full);
        f->state = OPTICS_GFX_FRAME_STATE_SUBMITTED;
        if (f->region.width) {
            s->capture->region = f->region;
            r = native_read(s->gpu, f->region, s->capture->pixels);
            s->ready = r == OPTICS_GFX_OK;
        }
        drop_refs(f);
    }
    return r;
}
optics_gfx_result optics_gfx_frame_present(optics_gfx_frame *f) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_SUBMITTED)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    f->state = OPTICS_GFX_FRAME_STATE_PRESENTED;
    optics_gfx_surface *s = f->surface;
    optics_gfx_present_trace *trace = f->trace;
    f->trace = nullptr;
    int64_t start = trace ? trace->now_ns() : 0;
    optics_gfx_result r = s->offscreen ? OPTICS_GFX_OK : native_present(s->gpu);
    if (trace) {
        trace->queue_lock_ns = 0;
        trace->wsi_ns = trace->now_ns() - start;
    }
    if (r == OPTICS_GFX_OK)
        s->presented_epoch = s->damage_history.committed;
    return r;
}
void optics_gfx_frame_cancel(optics_gfx_frame *f) {
    if (f && f->state == OPTICS_GFX_FRAME_STATE_RECORDING && !f->pass)
        frame_reset(f);
}
void optics_gfx_frame_abandon(optics_gfx_frame *f) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_SUBMITTED)
        return;
    f->trace = nullptr;
    drop_refs(f);
    f->pass = false;
    f->state = OPTICS_GFX_FRAME_STATE_PRESENTED;
}
optics_gfx_result optics_gfx_surface_read_pixels(optics_gfx_surface *s, void *out, size_t bytes) {
    if (!s || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_readback)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (!s->ready)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    return optics_gfx_readback_read_pixels(s->capture, out, bytes);
}
optics_gfx_result optics_gfx_surface_read_pixels_ready(optics_gfx_surface *s, bool *out) {
    if (!s || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = s->ready;
    if (!s->capture)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    return s->ready ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_INVALID_STATE;
}

optics_gfx_result optics_gfx_surface_prepare_readback_region(optics_gfx_surface *s, uint32_t w,
                                                             uint32_t h) {
    if (!s || !w || !h || w > s->info.width || h > s->info.height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_readback)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    size_t bytes = (size_t)w * h * 4;
    if (s->capture && s->capture->capacity >= bytes)
        return OPTICS_GFX_OK;
    optics_gfx_result r = native_prepare_readback(s->gpu);
    if (r != OPTICS_GFX_OK)
        return r;
    optics_gfx_readback *b = optics_gfx_internal_alloc(s->device, sizeof *b + bytes);
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    b->device = optics_gfx_device_retain(s->device);
    b->capacity = bytes;
    optics_gfx_readback_release(s->capture);
    s->capture = b;
    s->ready = false;
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_surface_prepare_readback(optics_gfx_surface *s) {
    return s ? optics_gfx_surface_prepare_readback_region(s, s->info.width, s->info.height)
             : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}
optics_gfx_result optics_gfx_surface_take_readback(optics_gfx_surface *s,
                                                   optics_gfx_readback **out) {
    if (!out || !s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!native_supports_readback || s->require_readback)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (!s->ready)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    *out = s->capture;
    s->capture = nullptr;
    s->ready = false;
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_readback_read_pixels(const optics_gfx_readback *b, void *out,
                                                  size_t bytes) {
    if (!b || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t n = (size_t)b->region.width * b->region.height * 4;
    if (bytes < n)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    memcpy(out, b->pixels, n);
    return OPTICS_GFX_OK;
}
void optics_gfx_readback_get_region(const optics_gfx_readback *b, optics_gfx_readback_region *out) {
    if (out)
        *out = b ? b->region : (optics_gfx_readback_region){};
}
void optics_gfx_readback_release(optics_gfx_readback *b) {
    if (!b)
        return;
    optics_gfx_device *d = b->device;
    optics_gfx_internal_free(d, b);
    optics_gfx_device_release(d);
}
optics_gfx_result optics_gfx_device_get_limits(const optics_gfx_device *d,
                                               optics_gfx_device_limits *out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!d) {
        *out = (optics_gfx_device_limits){};
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const uint32_t limit = native_framebuffer_limit(d->gpu);
    *out = (optics_gfx_device_limits){
        .max_image_dimension1d = 16384,
        .max_image_dimension2d = 16384,
        .max_color_attachments = 1,
        .max_framebuffer_width = limit,
        .max_framebuffer_height = limit,
        .max_frames_in_flight = 1,
        .min_uniform_buffer_offset_alignment = 256,
        .min_storage_buffer_offset_alignment = 256,
    };
    return OPTICS_GFX_OK;
}
optics_gfx_queue_global_priority
optics_gfx_device_queue_global_priority(const optics_gfx_device *d) {
    return OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM;
}
optics_gfx_result optics_gfx_frame_plan_stats(const optics_gfx_frame *f,
                                              optics_gfx_frame_plan_counters *out) {
    if (!f || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    *out = (optics_gfx_frame_plan_counters){};
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_frame_materialize_image(optics_gfx_frame *f, optics_gfx_image *i) {
    if (!f || !i || i->device != optics_gfx_frame_device(f))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return f->state == OPTICS_GFX_FRAME_STATE_RECORDING && !f->pass
               ? OPTICS_GFX_OK
               : OPTICS_GFX_ERROR_INVALID_STATE;
}
/* No timestamp counter is advertised. The public contract omits unsupported samples. */
void optics_gfx_frame_timestamp_begin(optics_gfx_frame *f, const char *label) {}
void optics_gfx_frame_timestamp_end(optics_gfx_frame *f) {}
void optics_gfx_frame_timestamp_uploads(optics_gfx_frame *f, const char *label) {}
optics_gfx_result
optics_gfx_frame_collect_timestamps(optics_gfx_frame *f,
                                    const optics_gfx_frame_collect_timestamps_opts *o) {
    if (!f || !o || !o->inout_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *o->inout_count = 0;
    return OPTICS_GFX_OK;
}
