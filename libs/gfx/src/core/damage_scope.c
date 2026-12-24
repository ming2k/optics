#include "internal.h"
#include <string.h>

optics_gfx_result
optics_gfx_surface_scanout_damage(const optics_gfx_surface *s,
                                  const optics_gfx_surface_scanout_damage_opts *opts) {
    if (!s || !opts)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_rect *out_rects = opts->out_rects;
    uint32_t capacity = opts->capacity;
    uint32_t *out_count = opts->out_count;
    bool *out_full = opts->out_full;
    if (!s || !out_count || !out_full || (capacity > 0 && !out_rects))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_count = 0;
    *out_full = true;
    if (s->presented_epoch == OPTICS_GFX_DAMAGE_EPOCH_NONE)
        return OPTICS_GFX_OK;

    bool full = false;
    const uint32_t count = optics_gfx_damage_history_since(&s->damage_history, s->presented_epoch,
                                                           out_rects, capacity, &full);
    if (full)
        return OPTICS_GFX_OK;
    *out_full = false;
    *out_count = count;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_frame_repaint_scope(const optics_gfx_frame *f,
                                                 const optics_gfx_frame_repaint_scope_opts *opts) {
    if (!f || !opts || !f->surface || !opts->out_count || !opts->out_full)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_rect *out_rects = opts->out_rects;
    uint32_t capacity = opts->capacity;
    uint32_t *out_count = opts->out_count;
    bool *out_full = opts->out_full;
    *out_count = 0;
    *out_full = f->repaint_full;
    if (f->repaint_full)
        return OPTICS_GFX_OK;
    if (f->repaint.count > capacity) {
        *out_full = true;
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    if (f->repaint.count > 0) {
        if (!out_rects)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        memcpy(out_rects, f->repaint.rects, (size_t)f->repaint.count * sizeof(*out_rects));
    }
    *out_count = f->repaint.count;
    return OPTICS_GFX_OK;
}
