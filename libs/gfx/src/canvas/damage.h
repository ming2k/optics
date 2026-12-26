#ifndef OPTICS_GFX_CANVAS_DAMAGE_H
#define OPTICS_GFX_CANVAS_DAMAGE_H

#include "internal.h"
#include <assert.h>
#include <math.h>

/* The smallest rectangle covering the pass's write scope, i.e. the
 * dynamic-rendering renderArea. Returns false when the scope is empty in a way
 * that is not "the whole destination" (an empty rect set that the caller also
 * refused as full extent, or a destination with no extent).
 *
 * The bounding box is a *superset*: it bounds where the load/store may touch,
 * while the scissor decides what each draw actually writes. Pixels inside the
 * box but outside every damage rect are preserved because nothing clears,
 * draws, or writes them back — see `vulkan/pass.c`'s per-rect clear, encode and
 * layer composite. */
static inline bool canvas_pass_render_bounds(const canvas_pass_config *config, uint32_t fb_width,
                                             uint32_t fb_height, optics_gfx_recti *out) {
    if (!config || !out || fb_width == 0 || fb_height == 0)
        return false;
    const optics_gfx_recti whole = {0, 0, fb_width, fb_height};
    if (!config->damage.rects || config->damage.count == 0 || config->clear_extent) {
        *out = whole;
        return true;
    }
    /* canvas.c has already degraded an over-capacity set to `clear_extent`, so a
     * non-covering scope here is always within the bound. Reading past it would be
     * a bug in that parser, not a caller error, and silently clamping would turn
     * that bug into stale pixels — assert instead. */
    const uint32_t count = config->damage.count;
    assert(count <= OPTICS_GFX_DAMAGE_CAPACITY && "damage set was not degraded by canvas.c");
    optics_gfx_recti bbox = {0, 0, 0, 0};
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_rect r = config->damage.rects[i];
        if (!(r.w > 0.0f) || !(r.h > 0.0f))
            continue;
        /* Snap outward: a fractional edge must not shrink the region that has
         * to be preserved. */
        const int32_t x0 = (int32_t)floorf(r.x);
        const int32_t y0 = (int32_t)floorf(r.y);
        const int32_t x1 = (int32_t)ceilf(r.x + r.w);
        const int32_t y1 = (int32_t)ceilf(r.y + r.h);
        if (x1 <= 0 || y1 <= 0 || x0 >= (int32_t)fb_width || y0 >= (int32_t)fb_height)
            continue;
        const int32_t cx0 = x0 < 0 ? 0 : x0;
        const int32_t cy0 = y0 < 0 ? 0 : y0;
        const int32_t cx1 = x1 > (int32_t)fb_width ? (int32_t)fb_width : x1;
        const int32_t cy1 = y1 > (int32_t)fb_height ? (int32_t)fb_height : y1;
        if (cx1 <= cx0 || cy1 <= cy0)
            continue;
        if (bbox.w == 0 || bbox.h == 0) {
            bbox = (optics_gfx_recti){cx0, cy0, (uint32_t)(cx1 - cx0), (uint32_t)(cy1 - cy0)};
        } else {
            const int32_t ux0 = bbox.x < cx0 ? bbox.x : cx0;
            const int32_t uy0 = bbox.y < cy0 ? bbox.y : cy0;
            const int32_t ux1 =
                (int32_t)(bbox.x + (int32_t)bbox.w) > cx1 ? bbox.x + (int32_t)bbox.w : cx1;
            const int32_t uy1 =
                (int32_t)(bbox.y + (int32_t)bbox.h) > cy1 ? bbox.y + (int32_t)bbox.h : cy1;
            bbox = (optics_gfx_recti){ux0, uy0, (uint32_t)(ux1 - ux0), (uint32_t)(uy1 - uy0)};
        }
    }
    if (bbox.w == 0 || bbox.h == 0)
        return false;
    *out = bbox;
    return true;
}

/* True when the pass's scope is the whole destination, so single-renderArea
 * shortcuts (one clear, one seed blit, one encode) are exact. */
static inline bool canvas_pass_covers_extent(const canvas_pass_config *config) {
    return !config || !config->damage.rects || config->damage.count == 0 || config->clear_extent;
}

/* Enumerate the pass's write scope as concrete, clipped, non-empty, strictly
 * pairwise-disjoint integer rectangles. Returns the number written (never more
 * than `capacity`).
 *
 * Every consumer that must touch *each* region separately — the LOAD seed, the
 * output encode, a layer composite — iterates this rather than the bounding box,
 * because writing the bounding box is what preserves garbage between two damage
 * bands and defeats the localisation. Pairwise-disjointness guarantees no pixel
 * is decoded or encoded twice when caller-supplied damage rectangles overlap or
 * share a rounded integer boundary. */
static inline uint32_t canvas_pass_areas(const canvas_pass_config *config, uint32_t fb_width,
                                         uint32_t fb_height, optics_gfx_recti *out,
                                         uint32_t capacity) {
    if (!config || !out || capacity == 0 || fb_width == 0 || fb_height == 0)
        return 0;
    if (canvas_pass_covers_extent(config)) {
        out[0] = (optics_gfx_recti){0, 0, fb_width, fb_height};
        return 1;
    }
    /* canvas.c has already degraded an over-capacity set to `clear_extent`, so a
     * non-covering scope here is always within the bound. Reading past it would be
     * a bug in that parser, not a caller error, and silently clamping would turn
     * that bug into stale pixels — assert instead. */
    const uint32_t count = config->damage.count;
    assert(count <= OPTICS_GFX_DAMAGE_CAPACITY && "damage set was not degraded by canvas.c");
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_rect r = config->damage.rects[i];
        if (!(r.w > 0.0f) || !(r.h > 0.0f))
            continue;
        int32_t x0 = (int32_t)floorf(r.x);
        int32_t y0 = (int32_t)floorf(r.y);
        int32_t x1 = (int32_t)ceilf(r.x + r.w);
        int32_t y1 = (int32_t)ceilf(r.y + r.h);
        if (x0 < 0)
            x0 = 0;
        if (y0 < 0)
            y0 = 0;
        if (x1 > (int32_t)fb_width)
            x1 = (int32_t)fb_width;
        if (y1 > (int32_t)fb_height)
            y1 = (int32_t)fb_height;
        if (x1 <= x0 || y1 <= y0)
            continue;
        const optics_gfx_recti ri = {x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0)};
        if (!optics_gfx_append_disjoint_recti(out, &n, capacity, ri)) {
            out[0] = (optics_gfx_recti){0, 0, fb_width, fb_height};
            return 1;
        }
    }
    return n;
}

/* Bounding scissor of the damage that intersects clip. This can include
 * gaps between rectangles. It is suitable for a temporary layer or a GPU
 * intermediate followed by per-area output, never for writes to a persistent
 * framebuffer. Use canvas_pass_areas for the exact write scope. */
static inline bool canvas_damage_select(const canvas_pass_config *config, optics_gfx_recti clip,
                                        optics_gfx_recti *out) {
    if (!out || clip.w == 0 || clip.h == 0)
        return false;
    if (canvas_pass_covers_extent(config)) {
        *out = clip;
        return true;
    }
    /* canvas.c has already degraded an over-capacity set to `clear_extent`, so a
     * non-covering scope here is always within the bound. Reading past it would be
     * a bug in that parser, not a caller error, and silently clamping would turn
     * that bug into stale pixels — assert instead. */
    const uint32_t count = config->damage.count;
    assert(count <= OPTICS_GFX_DAMAGE_CAPACITY && "damage set was not degraded by canvas.c");
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = false;
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_rect r = config->damage.rects[i];
        if (!(r.w > 0.0f) || !(r.h > 0.0f))
            continue;
        int32_t rx0 = (int32_t)floorf(r.x);
        int32_t ry0 = (int32_t)floorf(r.y);
        int32_t rx1 = (int32_t)ceilf(r.x + r.w);
        int32_t ry1 = (int32_t)ceilf(r.y + r.h);
        if (rx0 < clip.x)
            rx0 = clip.x;
        if (ry0 < clip.y)
            ry0 = clip.y;
        if (rx1 > clip.x + (int32_t)clip.w)
            rx1 = clip.x + (int32_t)clip.w;
        if (ry1 > clip.y + (int32_t)clip.h)
            ry1 = clip.y + (int32_t)clip.h;
        if (rx1 <= rx0 || ry1 <= ry0)
            continue;
        if (!any) {
            x0 = rx0;
            y0 = ry0;
            x1 = rx1;
            y1 = ry1;
            any = true;
        } else {
            if (rx0 < x0)
                x0 = rx0;
            if (ry0 < y0)
                y0 = ry0;
            if (rx1 > x1)
                x1 = rx1;
            if (ry1 > y1)
                y1 = ry1;
        }
    }
    if (!any)
        return false;
    *out = (optics_gfx_recti){x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0)};
    return true;
}

/* The device-pixel area a save_layer owns (ADR-0190): the front end's
 * transformed, clip-intersected `bounds`, narrowed to the pass's damage scope
 * (ADR-0149) and clamped to the framebuffer. Empty when nothing remains. One
 * definition for both backends, so they cannot disagree on a layer's extent. */
static inline optics_gfx_recti canvas_layer_area(const canvas_pass_config *damage,
                                                 optics_gfx_recti bounds, uint32_t fb_w,
                                                 uint32_t fb_h) {
    optics_gfx_recti a;
    if (!canvas_damage_select(damage, bounds, &a))
        return (optics_gfx_recti){0, 0, 0, 0};
    int64_t l = a.x < 0 ? 0 : a.x;
    int64_t t = a.y < 0 ? 0 : a.y;
    int64_t r = (int64_t)a.x + a.w;
    int64_t b = (int64_t)a.y + a.h;
    if (r > (int64_t)fb_w)
        r = fb_w;
    if (b > (int64_t)fb_h)
        b = fb_h;
    if (r <= l || b <= t)
        return (optics_gfx_recti){0, 0, 0, 0};
    return (optics_gfx_recti){(int32_t)l, (int32_t)t, (uint32_t)(r - l), (uint32_t)(b - t)};
}

#endif /* OPTICS_GFX_CANVAS_DAMAGE_H */
