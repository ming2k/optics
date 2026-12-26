#ifndef OPTICS_GFX_CANVAS_GEOMETRY_H
#define OPTICS_GFX_CANVAS_GEOMETRY_H

#include <optics/gfx/canvas.h>

bool canvas_finite_rect(optics_gfx_rect r);
bool canvas_valid_geometry(const optics_gfx_geometry *g);
bool canvas_valid_brush(const optics_gfx_brush *b);
bool canvas_valid_brush_slot(const optics_gfx_brush *b);

typedef enum optics_gfx_path_op : uint32_t {
    OPTICS_GFX_PATH_MOVE = 0,
    OPTICS_GFX_PATH_LINE = 1,
    OPTICS_GFX_PATH_QUAD = 2,
    OPTICS_GFX_PATH_CUBIC = 3,
    OPTICS_GFX_PATH_CLOSE = 4,
} optics_gfx_path_op;

typedef struct optics_gfx_path_segment {
    uint32_t op;  /* optics_gfx_path_op */
    float pts[6]; /* up to a cubic's 3 control points */
} optics_gfx_path_segment;

struct optics_gfx_path {
    optics_gfx_path_segment *segments;
    uint32_t capacity;
    uint32_t count;
    uint32_t dropped;
    float cursor_x;
    float cursor_y;
    optics_gfx_arena *arena;
};

/* ------------------------------------------------------------------ */
/*  Flattening                                                        */
/* ------------------------------------------------------------------ */

typedef struct optics_gfx_canvas_contour {
    uint32_t start; /* index in the points array */
    uint32_t count;
    bool closed;
    float first_x, first_y;
} optics_gfx_canvas_contour;

typedef struct flatten_multi {
    uint32_t point_count;
    uint32_t contour_count;
} flatten_multi;

/* Coverage rasterizer (ADR-0119 S1): exact per-pixel area of the region the
 * fill rule selects, from flattened contours. Returns OPTICS_GFX_OK, or an explicit
 * error when the split budget is exhausted (never silently wrong coverage). */
OPTICS_GFX_NODISCARD optics_gfx_result canvas_coverage_rasterize(
    const optics_gfx_point *pts, const optics_gfx_canvas_contour *cons, uint32_t ncons,
    optics_gfx_fill_rule rule, float ox, float oy, uint32_t w, uint32_t h, float *out_cov);

typedef bool (*optics_gfx_flatten_grow_fn)(void *ctx, uint32_t need_pts, uint32_t need_cons,
                                           optics_gfx_point **pts, uint32_t *pts_cap,
                                           optics_gfx_canvas_contour **cons, uint32_t *cons_cap);

flatten_multi flatten_path_to_contours(const optics_gfx_path *p, float pixel_scale,
                                       optics_gfx_point *out_pts, uint32_t pts_cap,
                                       optics_gfx_canvas_contour *out_cons, uint32_t cons_cap);
flatten_multi flatten_path_to_contours_dyn(const optics_gfx_path *p, float pixel_scale,
                                           optics_gfx_point *out_pts, uint32_t pts_cap,
                                           optics_gfx_canvas_contour *out_cons, uint32_t cons_cap,
                                           optics_gfx_flatten_grow_fn grow, void *grow_ctx);

/* Operator-norm upper bound of `m`'s 2×2 linear part. Callers pass
 * the result as `pixel_scale` to the flatteners so the per-pixel
 * tolerance survives non-identity transforms. */
float optics_gfx_canvas_mat3x2_pixel_scale(optics_gfx_mat3x2 m);

#endif /* OPTICS_GFX_CANVAS_GEOMETRY_H */
