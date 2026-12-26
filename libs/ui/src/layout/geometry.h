#ifndef OPTICS_UI_LAYOUT_GEOMETRY_H
#define OPTICS_UI_LAYOUT_GEOMETRY_H

#include <math.h>
#include <optics/ui.h>

/* Spatial arithmetic & constraint resolution (solve.c, grid.c) */
static inline float optics_ui__constrain_extent(float value, float min_value, float max_value) {
    if (max_value > 0.0f)
        value = fminf(value, max_value);
    if (min_value > 0.0f)
        value = fmaxf(value, min_value);
    return value;
}

static inline float optics_ui__align_offset(optics_ui_align a, float free) {
    switch (a) {
    case OPTICS_UI_CENTER:
        return free * 0.5f;
    case OPTICS_UI_END:
        return free;
    case OPTICS_UI_START:
    case OPTICS_UI_STRETCH:
    default:
        return 0.0f;
    }
}

static inline bool optics_ui__point_in(optics_gfx_point p, optics_gfx_rect r) {
    return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h;
}

/* Pointer hit testing, snapshot metadata and replay share the same
 * clip arithmetic, including where the extent collapses to zero. */
static inline optics_gfx_rect optics_ui__rect_intersect(optics_gfx_rect a, optics_gfx_rect b) {
    float x = fmaxf(a.x, b.x), y = fmaxf(a.y, b.y);
    return (optics_gfx_rect){x, y, fmaxf(0.0f, fminf(a.x + a.w, b.x + b.w) - x),
                             fmaxf(0.0f, fminf(a.y + a.h, b.y + b.h) - y)};
}

static inline optics_ui_insets optics_ui__insets_sanitize(optics_ui_insets p) {
    return (optics_ui_insets){
        .top = (isfinite(p.top) && p.top > 0.0f) ? p.top : 0.0f,
        .right = (isfinite(p.right) && p.right > 0.0f) ? p.right : 0.0f,
        .bottom = (isfinite(p.bottom) && p.bottom > 0.0f) ? p.bottom : 0.0f,
        .left = (isfinite(p.left) && p.left > 0.0f) ? p.left : 0.0f,
    };
}

static inline float optics_ui__insets_h(optics_ui_insets p) {
    return p.left + p.right;
}

static inline float optics_ui__insets_v(optics_ui_insets p) {
    return p.top + p.bottom;
}

#endif
