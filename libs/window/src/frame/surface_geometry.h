/* surface_geometry.h — what a presented buffer says about its surface (ADR-0178).
 *
 * A compositor surface (Wayland wl_surface) carries double-buffered state that
 * describes how the attached buffer maps onto the surface: an integer buffer
 * scale, or a viewport destination for fractional scaling, plus an opaque
 * region in surface coordinates. That state is applied by the NEXT commit,
 * whatever buffer the commit carries. Staging it for a size or scale the
 * attached buffer was not rendered at therefore either shows that buffer
 * stretched for a frame, or — with an integer scale the buffer size is not a
 * multiple of — is a fatal protocol error (wl_surface v6 `invalid_size`).
 *
 * The invariant this header supports: surface geometry is derived from the
 * buffer actually being committed, and staged immediately before that buffer's
 * present, never ahead of it. Pure value logic, so it is unit-testable without
 * a compositor (libs/window/tests/frame/test_surface_geometry.c).
 */
#ifndef OPTICS_WINDOW_SURFACE_GEOMETRY_H
#define OPTICS_WINDOW_SURFACE_GEOMETRY_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct optics_window_surface_geometry {
    int32_t logical_w, logical_h; /* surface size, logical px (opaque region, destination) */
    uint32_t buffer_w, buffer_h;  /* device px the committed buffer has */
    int32_t buffer_scale;         /* integer buffer scale; 1 when `viewport` */
    bool viewport;                /* buffer mapped onto logical_w x logical_h by a viewport */
} optics_window_surface_geometry;

/* Geometry for a surface of `logical_w` x `logical_h` at `scale`. With
 * `fractional_viewport` the buffer is round(logical * scale) device px mapped
 * through a viewport at buffer scale 1; otherwise the scale is rounded to an
 * integer buffer scale and the buffer is exactly logical * buffer_scale, so
 * it is always a legal multiple. Degenerate inputs clamp to a 1x1 / 1x surface. */
[[nodiscard]] static inline optics_window_surface_geometry
optics_window_surface_geometry_for(int32_t logical_w, int32_t logical_h, float scale,
                                   bool fractional_viewport) {
    const int32_t w = logical_w > 0 ? logical_w : 1;
    const int32_t h = logical_h > 0 ? logical_h : 1;
    const float s = (isfinite(scale) && scale >= 1.0f) ? scale : 1.0f;
    optics_window_surface_geometry g = {.logical_w = w, .logical_h = h};
    if (fractional_viewport) {
        const long bw = lroundf((float)w * s);
        const long bh = lroundf((float)h * s);
        g.buffer_w = (uint32_t)(bw > 1 ? bw : 1);
        g.buffer_h = (uint32_t)(bh > 1 ? bh : 1);
        g.buffer_scale = 1;
        g.viewport = true;
    } else {
        const long bs = lroundf(s);
        g.buffer_scale = (int32_t)(bs > 1 ? bs : 1);
        g.buffer_w = (uint32_t)w * (uint32_t)g.buffer_scale;
        g.buffer_h = (uint32_t)h * (uint32_t)g.buffer_scale;
    }
    return g;
}

/* Geometry that LEGALLY describes a buffer of `extent_w` x `extent_h`, as close
 * to `want` as the buffer allows. A swapchain normally has exactly
 * `want.buffer_*`, but a failed or clamped recreation can leave it at another
 * size; presenting must then still never stage state the buffer contradicts:
 *   - viewport mode maps any buffer size onto the wanted logical size;
 *   - integer mode keeps the wanted scale when the extent is a multiple of it
 *     (the surface briefly takes extent / scale), and otherwise falls back to
 *     scale 1, which every buffer size satisfies. */
[[nodiscard]] static inline optics_window_surface_geometry
optics_window_surface_geometry_reconcile(optics_window_surface_geometry want, uint32_t extent_w,
                                         uint32_t extent_h) {
    if (extent_w == 0 || extent_h == 0 || (extent_w == want.buffer_w && extent_h == want.buffer_h))
        return want;
    optics_window_surface_geometry g = want;
    g.buffer_w = extent_w;
    g.buffer_h = extent_h;
    if (want.viewport)
        return g;
    const uint32_t bs = want.buffer_scale > 1 ? (uint32_t)want.buffer_scale : 1u;
    if (extent_w % bs != 0 || extent_h % bs != 0)
        g.buffer_scale = 1;
    g.logical_w = (int32_t)(extent_w / (uint32_t)g.buffer_scale);
    g.logical_h = (int32_t)(extent_h / (uint32_t)g.buffer_scale);
    return g;
}

/* True when committing a buffer of `extent_w` x `extent_h` under `g` is legal:
 * the dimensions match, and an integer scale divides them. */
[[nodiscard]] static inline bool
optics_window_surface_geometry_describes(const optics_window_surface_geometry *g, uint32_t extent_w,
                                         uint32_t extent_h) {
    if (!g || g->buffer_w != extent_w || g->buffer_h != extent_h || g->buffer_scale < 1)
        return false;
    if (g->viewport)
        return g->buffer_scale == 1;
    return extent_w % (uint32_t)g->buffer_scale == 0 && extent_h % (uint32_t)g->buffer_scale == 0;
}

[[nodiscard]] static inline bool
optics_window_surface_geometry_equal(const optics_window_surface_geometry *a,
                                     const optics_window_surface_geometry *b) {
    return a && b && a->logical_w == b->logical_w && a->logical_h == b->logical_h &&
           a->buffer_w == b->buffer_w && a->buffer_h == b->buffer_h &&
           a->buffer_scale == b->buffer_scale && a->viewport == b->viewport;
}

#endif /* OPTICS_WINDOW_SURFACE_GEOMETRY_H */
