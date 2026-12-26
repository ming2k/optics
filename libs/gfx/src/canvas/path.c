/*
 * Path builder. Arena-allocated, dynamically growing.
 * Curves stored as control points; flattening happens at fill time.
 */
#include "../core/internal.h"
#include "geometry.h"

#include <math.h>
#include <string.h>

#define OPTICS_GFX_PATH_INITIAL_CAP 64

static bool path_grow(optics_gfx_path *p, optics_gfx_arena *arena) {
    uint32_t new_cap = p->capacity ? p->capacity * 2 : OPTICS_GFX_PATH_INITIAL_CAP;
    optics_gfx_path_segment *new_seg = optics_gfx_arena_alloc_aligned(
        arena, new_cap * sizeof(optics_gfx_path_segment), alignof(optics_gfx_path_segment));
    if (!new_seg)
        return false;
    if (p->count > 0)
        memcpy(new_seg, p->segments, p->count * sizeof(optics_gfx_path_segment));
    p->segments = new_seg;
    p->capacity = new_cap;
    return true;
}

static void push_segment(optics_gfx_path *p, optics_gfx_arena *arena, uint32_t op, const float *pts,
                         uint32_t n) {
    if (!p)
        return;
    if (p->count >= p->capacity) {
        if (!path_grow(p, arena)) {
            if (p->dropped == 0) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                                "optics_gfx_path arena exhausted; segments dropped");
            }
            p->dropped++;
            return;
        }
    }
    optics_gfx_path_segment *s = &p->segments[p->count++];
    s->op = op;
    memset(s->pts, 0, sizeof(s->pts));
    if (pts && n > 0)
        memcpy(s->pts, pts, n * sizeof(float));
}

uint32_t optics_gfx_path_dropped_count(const optics_gfx_path *p) {
    return p ? p->dropped : 0;
}

void optics_gfx_path_reset(optics_gfx_path *p) {
    if (!p)
        return;
    p->count = 0;
    p->capacity = 0;
    p->segments = nullptr;
    p->dropped = 0;
    p->cursor_x = 0.0f;
    p->cursor_y = 0.0f;
}

optics_gfx_result optics_gfx_path_create(optics_gfx_path **out, optics_gfx_arena *arena) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!arena) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "optics_gfx_path_create requires a non-NULL arena");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_path *p =
        optics_gfx_arena_alloc_aligned(arena, sizeof(*p), alignof(optics_gfx_path));
    if (!p) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "arena exhausted while allocating optics_gfx_path");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    memset(p, 0, sizeof(*p));
    p->arena = arena;
    *out = p;
    return OPTICS_GFX_OK;
}

void optics_gfx_path_move_to(optics_gfx_path *p, float x, float y) {
    if (!p)
        return;
    float pts[2] = {x, y};
    push_segment(p, p->arena, OPTICS_GFX_PATH_MOVE, pts, 2);
    p->cursor_x = x;
    p->cursor_y = y;
}

void optics_gfx_path_line_to(optics_gfx_path *p, float x, float y) {
    if (!p)
        return;
    float pts[2] = {x, y};
    push_segment(p, p->arena, OPTICS_GFX_PATH_LINE, pts, 2);
    p->cursor_x = x;
    p->cursor_y = y;
}

void optics_gfx_path_quad_to(optics_gfx_path *p, float cx, float cy, float x, float y) {
    if (!p)
        return;
    float pts[4] = {cx, cy, x, y};
    push_segment(p, p->arena, OPTICS_GFX_PATH_QUAD, pts, 4);
    p->cursor_x = x;
    p->cursor_y = y;
}

void optics_gfx_path_cubic_to(optics_gfx_path *p, float c1x, float c1y, float c2x, float c2y,
                              float x, float y) {
    if (!p)
        return;
    float pts[6] = {c1x, c1y, c2x, c2y, x, y};
    push_segment(p, p->arena, OPTICS_GFX_PATH_CUBIC, pts, 6);
    p->cursor_x = x;
    p->cursor_y = y;
}

void optics_gfx_path_close(optics_gfx_path *p) {
    if (!p)
        return;
    push_segment(p, p->arena, OPTICS_GFX_PATH_CLOSE, nullptr, 0);
}

void optics_gfx_path_add_rect(optics_gfx_path *p, optics_gfx_rect r) {
    if (!p)
        return;
    optics_gfx_path_move_to(p, r.x, r.y);
    optics_gfx_path_line_to(p, r.x + r.w, r.y);
    optics_gfx_path_line_to(p, r.x + r.w, r.y + r.h);
    optics_gfx_path_line_to(p, r.x, r.y + r.h);
    optics_gfx_path_close(p);
}

static void path_add_round_rect_radii(optics_gfx_path *p, optics_gfx_rect r,
                                      optics_gfx_corner_radii radii) {
    if (!p)
        return;
    optics_gfx_corner_radii cr = optics_gfx_corner_radii_normalize(radii, r.w, r.h);
    if (cr.tl <= 0.0f && cr.tr <= 0.0f && cr.br <= 0.0f && cr.bl <= 0.0f) {
        optics_gfx_path_add_rect(p, r);
        return;
    }
    if (cr.tl == cr.tr && cr.tr == cr.br && cr.br == cr.bl && cr.tl >= r.w * 0.5f - 1e-4f &&
        cr.tl >= r.h * 0.5f - 1e-4f) {
        optics_gfx_path_add_circle(p, r.x + r.w * 0.5f, r.y + r.h * 0.5f, cr.tl);
        return;
    }

    const float kappa = 0.5522847498f;
    float x0 = r.x, y0 = r.y;
    float x1 = r.x + r.w, y1 = r.y + r.h;

    optics_gfx_path_move_to(p, x0 + cr.tl, y0);
    if (x1 - cr.tr > x0 + cr.tl + 1e-5f)
        optics_gfx_path_line_to(p, x1 - cr.tr, y0);
    if (cr.tr > 0.0f) {
        float k = kappa * cr.tr;
        optics_gfx_path_cubic_to(p, x1 - cr.tr + k, y0, x1, y0 + cr.tr - k, x1, y0 + cr.tr);
    }
    if (y1 - cr.br > y0 + cr.tr + 1e-5f)
        optics_gfx_path_line_to(p, x1, y1 - cr.br);
    if (cr.br > 0.0f) {
        float k = kappa * cr.br;
        optics_gfx_path_cubic_to(p, x1, y1 - cr.br + k, x1 - cr.br + k, y1, x1 - cr.br, y1);
    }
    if (x1 - cr.br > x0 + cr.bl + 1e-5f)
        optics_gfx_path_line_to(p, x0 + cr.bl, y1);
    if (cr.bl > 0.0f) {
        float k = kappa * cr.bl;
        optics_gfx_path_cubic_to(p, x0 + cr.bl - k, y1, x0, y1 - cr.bl + k, x0, y1 - cr.bl);
    }
    if (y1 - cr.bl > y0 + cr.tl + 1e-5f)
        optics_gfx_path_line_to(p, x0, y0 + cr.tl);
    if (cr.tl > 0.0f) {
        float k = kappa * cr.tl;
        optics_gfx_path_cubic_to(p, x0, y0 + cr.tl - k, x0 + cr.tl - k, y0, x0 + cr.tl, y0);
    }
    optics_gfx_path_close(p);
}

/* ------------------------------------------------------------------ */
/*  Squircle corner fit (ADR-0118 INV-SDF-06)                         */
/*                                                                    */
/*  optics_gfx_sdf_rrect (<optics/gfx/sdf.h>) defines the squircle    */
/*  a blend of a circular arc (curvature 0) and an L4 superellipse      */
/*  (curvature 1). Its zero set is a corner arc that a single cubic     */
/*  cannot carry: one cubic per corner is 3.1% of the radius off at     */
/*  curvature 1. Each corner is therefore emitted as two cubics fitted  */
/*  to that arc.                                                       */
/*                                                                    */
/*  The fit is Schneider's algorithm (least squares alternated with     */
/*  geometric reparameterisation) on the arc rho(theta) that solves     */
/*  (1-c)(|q|-r) + c(L4(q)-r)/grad = 0. Two properties make it          */
/*  trustworthy rather than merely plausible:                           */
/*    - at curvature 0 it reproduces the classically known two-cubic     */
/*      circle constant 0.265216 to five decimals (0.2652022), which     */
/*      validates the algorithm;                                        */
/*    - its worst deviation across the whole family is 0.33% of the      */
/*      corner radius, i.e. sub-pixel at any normal radius.             */
/*  test_canvas_squircle asserts the fitted path lies on the field's     */
/*  zero set, so the two cannot drift apart.                            */
/*                                                                    */
/*  Columns: curvature, control offset at the edge end, and at the       */
/*  diagonal end, both in units of the corner radius. The diagonal       */
/*  radius is exactly linear in curvature (verified: identical           */
/*  increments to seven decimals, ending at 2^(1/4)) and so is computed  */
/*  rather than tabulated.                                              */
/* ------------------------------------------------------------------ */

typedef struct squircle_fit_node {
    float curvature;
    float d_edge;
    float d_mid;
} squircle_fit_node;

static const squircle_fit_node SQUIRCLE_FIT[] = {
    {0.000f, 0.2652022f, 0.2652022f}, /* 0.095% of r */
    {0.125f, 0.2523099f, 0.2638708f}, /* 0.138% */
    {0.250f, 0.2404602f, 0.2629363f}, /* 0.146% */
    {0.375f, 0.2296833f, 0.2626447f}, /* 0.146% */
    {0.500f, 0.2200156f, 0.2631321f}, /* 0.143% */
    {0.625f, 0.2115071f, 0.2644686f}, /* 0.152% */
    {0.750f, 0.2042209f, 0.2666914f}, /* 0.190% */
    {0.875f, 0.1982264f, 0.2698249f}, /* 0.247% */
    {1.000f, 0.1935914f, 0.2738925f}, /* 0.330% */
};

#define SQUIRCLE_FIT_COUNT (sizeof(SQUIRCLE_FIT) / sizeof(SQUIRCLE_FIT[0]))

static void squircle_offsets(float c, float *d_edge, float *d_mid) {
    if (!(c > 0.0f)) {
        *d_edge = SQUIRCLE_FIT[0].d_edge;
        *d_mid = SQUIRCLE_FIT[0].d_mid;
        return;
    }
    if (c >= 1.0f) {
        *d_edge = SQUIRCLE_FIT[SQUIRCLE_FIT_COUNT - 1].d_edge;
        *d_mid = SQUIRCLE_FIT[SQUIRCLE_FIT_COUNT - 1].d_mid;
        return;
    }
    uint32_t i = 0;
    while (i + 2 < SQUIRCLE_FIT_COUNT && c > SQUIRCLE_FIT[i + 1].curvature)
        ++i;
    float c0 = SQUIRCLE_FIT[i].curvature;
    float c1 = SQUIRCLE_FIT[i + 1].curvature;
    float t = (c - c0) / (c1 - c0);
    *d_edge = SQUIRCLE_FIT[i].d_edge + t * (SQUIRCLE_FIT[i + 1].d_edge - SQUIRCLE_FIT[i].d_edge);
    *d_mid = SQUIRCLE_FIT[i].d_mid + t * (SQUIRCLE_FIT[i + 1].d_mid - SQUIRCLE_FIT[i].d_mid);
}

/* One squircle corner, traversed from `a_dir` to `b_dir` (perpendicular unit
 * vectors pointing from the corner centre at the two edge endpoints), as two
 * cubics whose union approximates the field's corner arc. */
static void squircle_corner(optics_gfx_path *p, optics_gfx_point centre, optics_gfx_point a_dir,
                            optics_gfx_point b_dir, float radius, float d_edge, float d_mid,
                            float k45) {
    optics_gfx_point A = {centre.x + a_dir.x * radius, centre.y + a_dir.y * radius};
    optics_gfx_point B = {centre.x + b_dir.x * radius, centre.y + b_dir.y * radius};

    /* Diagonal point: along the bisector at the blend arc's diagonal radius. */
    optics_gfx_point bis = {a_dir.x + b_dir.x, a_dir.y + b_dir.y};
    float bl = sqrtf(bis.x * bis.x + bis.y * bis.y);
    optics_gfx_point u = {bis.x / bl, bis.y / bl};
    optics_gfx_point D = {centre.x + u.x * radius * k45, centre.y + u.y * radius * k45};

    /* Traversal tangents: the radial direction rotated +90 degrees. */
    optics_gfx_point tA = {-a_dir.y, a_dir.x};
    optics_gfx_point tB = {-b_dir.y, b_dir.x};
    optics_gfx_point tD = {-u.y, u.x};

    float e = d_edge * radius, m = d_mid * radius;
    optics_gfx_path_cubic_to(p, A.x + tA.x * e, A.y + tA.y * e, D.x - tD.x * m, D.y - tD.y * m, D.x,
                             D.y);
    optics_gfx_path_cubic_to(p, D.x + tD.x * m, D.y + tD.y * m, B.x - tB.x * e, B.y - tB.y * e, B.x,
                             B.y);
}

void optics_gfx_path_add_rrect(optics_gfx_path *p, optics_gfx_rect r, optics_gfx_corner_radii radii,
                               float curvature) {
    if (!p)
        return;
    optics_gfx_corner_radii cr = optics_gfx_corner_radii_normalize(radii, r.w, r.h);
    if (cr.tl <= 0.0f && cr.tr <= 0.0f && cr.br <= 0.0f && cr.bl <= 0.0f) {
        optics_gfx_path_add_rect(p, r);
        return;
    }
    float c = curvature;
    if (!(c > 0.0f))
        c = 0.0f;
    if (c > 1.0f)
        c = 1.0f;

    /* curvature 0 is a rounded rectangle: same corner radii, circular arcs. */
    if (c <= 0.001f) {
        path_add_round_rect_radii(p, r, cr);
        return;
    }

    float d_edge, d_mid;
    squircle_offsets(c, &d_edge, &d_mid);
    /* Diagonal radius of the blend arc: 1 at curvature 0 (circular) and
     * 2^(1/4) at curvature 1 (L4 corner). Exactly linear in curvature. */
    float k45 = 1.0f + (1.189207115f - 1.0f) * c;

    float x0 = r.x, y0 = r.y;
    float x1 = r.x + r.w, y1 = r.y + r.h;

    optics_gfx_path_move_to(p, x0 + cr.tl, y0);
    if (x1 - cr.tr > x0 + cr.tl + 1e-5f)
        optics_gfx_path_line_to(p, x1 - cr.tr, y0);
    if (cr.tr > 0.0f) {
        squircle_corner(p, (optics_gfx_point){x1 - cr.tr, y0 + cr.tr},
                        (optics_gfx_point){0.0f, -1.0f}, (optics_gfx_point){1.0f, 0.0f}, cr.tr,
                        d_edge, d_mid, k45);
    }
    if (y1 - cr.br > y0 + cr.tr + 1e-5f)
        optics_gfx_path_line_to(p, x1, y1 - cr.br);
    if (cr.br > 0.0f) {
        squircle_corner(p, (optics_gfx_point){x1 - cr.br, y1 - cr.br},
                        (optics_gfx_point){1.0f, 0.0f}, (optics_gfx_point){0.0f, 1.0f}, cr.br,
                        d_edge, d_mid, k45);
    }
    if (x1 - cr.br > x0 + cr.bl + 1e-5f)
        optics_gfx_path_line_to(p, x0 + cr.bl, y1);
    if (cr.bl > 0.0f) {
        squircle_corner(p, (optics_gfx_point){x0 + cr.bl, y1 - cr.bl},
                        (optics_gfx_point){0.0f, 1.0f}, (optics_gfx_point){-1.0f, 0.0f}, cr.bl,
                        d_edge, d_mid, k45);
    }
    if (y1 - cr.bl > y0 + cr.tl + 1e-5f)
        optics_gfx_path_line_to(p, x0, y0 + cr.tl);
    if (cr.tl > 0.0f) {
        squircle_corner(p, (optics_gfx_point){x0 + cr.tl, y0 + cr.tl},
                        (optics_gfx_point){-1.0f, 0.0f}, (optics_gfx_point){0.0f, -1.0f}, cr.tl,
                        d_edge, d_mid, k45);
    }
    optics_gfx_path_close(p);
}

void optics_gfx_path_add_circle(optics_gfx_path *p, float cx, float cy, float radius) {
    if (!p)
        return;
    const float k = 0.5522847498f * radius;
    optics_gfx_path_move_to(p, cx + radius, cy);
    optics_gfx_path_cubic_to(p, cx + radius, cy + k, cx + k, cy + radius, cx, cy + radius);
    optics_gfx_path_cubic_to(p, cx - k, cy + radius, cx - radius, cy + k, cx - radius, cy);
    optics_gfx_path_cubic_to(p, cx - radius, cy - k, cx - k, cy - radius, cx, cy - radius);
    optics_gfx_path_cubic_to(p, cx + k, cy - radius, cx + radius, cy - k, cx + radius, cy);
    optics_gfx_path_close(p);
}
