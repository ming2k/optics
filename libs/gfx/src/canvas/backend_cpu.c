/*
 * CPU (software) implementation of the canvas rendering backend.
 *
 * Rasterizes the same high-level draw stream the Vulkan backend consumes
 * directly into a 1x premultiplied-RGBA float framebuffer — no GPU, device,
 * surface, supersampling, or stencil buffer required:
 *   - integer rect batches (canvas_solid/gradient): exact per-pixel coverage
 *   - rounded-rect/circle SDF (canvas_sdf):          analytic distance field
 *   - arbitrary paths & strokes (canvas_coverage):   1x analytic sub-band coverage
 * All four separable blend modes (SRC_OVER, SRC, PLUS, MULTIPLY) match Vulkan.
 *
 * ADR-0069: the framebuffer holds premultiplied linear-light values in the
 * scRGB working space, exactly like the GPU's RGBA16F intermediate. Packed
 * sRGB colours (vertex colours, gradient stops, clear, glyph tints) decode
 * at the edges via optics_gfx_color_to_linear — the same curve the shaders'
 * optics_gfx_decode_straight_srgb applies — and the 8-bit readback performs the
 * output transform once (un-premultiply, sRGB-encode, re-premultiply). The
 * CPU backend deliberately does NOT dither: it is the deterministic oracle;
 * the GPU's ±1 LSB TPDF dither is absorbed by test tolerances.
 *
 * Unsupported (they need GPU-resident textures): image draws. Glyph draws
 * ARE supported on a device-less canvas via a host-resident R8 coverage
 * atlas (ADR-0019): the caller sets optics_gfx_glyph_run_desc::host_coverage
 * instead of `atlas`, and the CPU rasteriser samples coverage directly
 * from it. */
#include "../math/colorspace_internal.h"
#include "backend.h"
#include "damage.h"

#include <math.h>
#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/gfx/sdf.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(__wasi__)
#define OPTICS_GFX_CPU_PTHREADS 1
#include <pthread.h>
#include <unistd.h>
#endif

#define OPTICS_GFX_CPU_MAX_LAYERS 8
#define OPTICS_GFX_CPU_MAX_WORKERS 8
#define OPTICS_GFX_CPU_PARALLEL_MIN_PIXELS 65536
#define OPTICS_GFX_CPU_PARALLEL_MIN_ROWS 32

typedef void (*cpu_strip_fn)(void *ctx, int y0, int y1);

#ifdef OPTICS_GFX_CPU_PTHREADS
typedef struct optics_gfx_cpu_pool {
    pthread_t threads[OPTICS_GFX_CPU_MAX_WORKERS];
    pthread_mutex_t mu;
    pthread_cond_t cv_work;
    pthread_cond_t cv_done;
    uint32_t worker_count;
    uint64_t generation;
    uint32_t active;
    bool shutdown;
    cpu_strip_fn fn;
    void *ctx;
    int y_start;
    int y_end;
} optics_gfx_cpu_pool;
#endif

typedef struct optics_gfx_cpu_layer {
    float *fb; /* pooled full-extent buffer; only `area` is written/blended */
    float opacity;
    optics_gfx_recti area;
    optics_gfx_layer_clip clip;
} optics_gfx_cpu_layer;

typedef struct optics_gfx_cpu_canvas {
    struct optics_gfx_cpu_canvas *owner;
    struct optics_gfx_cpu_canvas *target_scratch;
    uint32_t width, height; /* output pixel size (1x, no supersampling) */
    /* Cached single-channel coverage plane (optics_gfx_canvas_cpu_coverage):
     * width*height bytes, 1x analytic coverage alpha quantised to 8 bits. */
    uint8_t *coverage;
    /* The same disjoint write scope governs clear, every blend and target store. */
    optics_gfx_recti pass_areas[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t pass_area_count;
    /* Union of passes since the last successful snapshot, per destination. */
    optics_gfx_recti pending[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t pending_count;
    float *fb;      /* premultiplied RGBA, width*height*4, row-major (active layer or base) */
    float *base_fb; /* root destination framebuffer */
    uint8_t *rgba8; /* cached 8-bit view (width*height*4) */
    /* Reusable coverage plane for analytic fill (ADR-0119). Sized to the clip
     * on demand and kept for the canvas's lifetime. */
    float *cover_scratch;
    size_t cover_scratch_n;

    /* Isolated layer compositing stack (ADR-0091 Opacity Groups) */
    optics_gfx_cpu_layer layers[OPTICS_GFX_CPU_MAX_LAYERS];
#ifdef OPTICS_GFX_CPU_PTHREADS
    optics_gfx_cpu_pool *pool;
#endif
    uint32_t layer_top;
} optics_gfx_cpu_canvas;

static inline optics_gfx_cpu_canvas *cpu(optics_gfx_canvas *c) {
    return (optics_gfx_cpu_canvas *)c->backend_data;
}

typedef struct vec4f {
    float r, g, b, a;
} vec4f;

/* Packed straight sRGB (optics_gfx_color) -> premultiplied linear (working space).
 * Same semantics as the GPU vertex shader's optics_gfx_decode_straight_srgb. */
static inline vec4f unpack_color(optics_gfx_color c) {
    optics_gfx_vec4 l = optics_gfx_color_to_linear(c);
    return (vec4f){l.x, l.y, l.z, l.w};
}

/* Premultiplied RGBA8 framebuffer texel -> premultiplied linear (working space).
 * Same semantics as the GPU output shader's decode path for RGBA8 targets. */
static inline vec4f decode_premul_rgba8(const uint8_t px[4]) {
    float a = (float)px[3] / 255.0f;
    if (a <= 0.0f)
        return (vec4f){0.0f, 0.0f, 0.0f, 0.0f};
    float inv_a = 1.0f / a;
    float r =
        optics_gfx_transfer_decode(OPTICS_GFX_TRANSFER_SRGB, 0.0f, (float)px[0] / 255.0f * inv_a);
    float g =
        optics_gfx_transfer_decode(OPTICS_GFX_TRANSFER_SRGB, 0.0f, (float)px[1] / 255.0f * inv_a);
    float b =
        optics_gfx_transfer_decode(OPTICS_GFX_TRANSFER_SRGB, 0.0f, (float)px[2] / 255.0f * inv_a);
    return (vec4f){r * a, g * a, b * a, a};
}

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

/* ------------------------------------------------------------------ */
/*  Fragment shaders (host ports)                                     */
/* ------------------------------------------------------------------ */

/* Decode the immutable stops once per submission. Both triangle workers
 * and analytic path covers interpolate in premultiplied linear light. */
typedef struct cpu_gradient {
    vec4f colors[OPTICS_GFX_GRADIENT_MAX_STOPS];
} cpu_gradient;

static void decode_gradient(cpu_gradient *gradient, const optics_gfx_canvas_push *pc) {
    /* build_push clamps num_stops to the capacity of the push block. */
    for (uint32_t i = 0; i < pc->num_stops; ++i)
        gradient->colors[i] = unpack_color(pc->stops[i].color);
}

static vec4f frag_gradient(const optics_gfx_canvas_push *pc, const cpu_gradient *gradient, float px,
                           float py) {
    float t = 0.0f;
    if (pc->kind == 1u) { /* linear */
        float ax = pc->grad_to[0] - pc->grad_from[0];
        float ay = pc->grad_to[1] - pc->grad_from[1];
        float len2 = ax * ax + ay * ay;
        if (len2 > 0.0f)
            t = ((px - pc->grad_from[0]) * ax + (py - pc->grad_from[1]) * ay) / len2;
    } else if (pc->kind == 2u) { /* radial */
        if (pc->grad_radius > 0.0f) {
            float dx = px - pc->grad_from[0], dy = py - pc->grad_from[1];
            t = sqrtf(dx * dx + dy * dy) / pc->grad_radius;
        }
    }
    t = clampf(t, 0.0f, 1.0f);

    uint32_t n = pc->num_stops;
    if (n == 0u)
        return (vec4f){0, 0, 0, 0};
    if (t <= pc->stops[0].t)
        return gradient->colors[0];
    if (t >= pc->stops[n - 1u].t)
        return gradient->colors[n - 1u];
    for (uint32_t i = 1u; i < n; ++i) {
        float t1 = pc->stops[i].t;
        if (t <= t1) {
            float t0 = pc->stops[i - 1u].t;
            float u = (t1 > t0) ? (t - t0) / (t1 - t0) : 0.0f;
            vec4f c0 = gradient->colors[i - 1u];
            vec4f c1 = gradient->colors[i];
            return (vec4f){c0.r + (c1.r - c0.r) * u, c0.g + (c1.g - c0.g) * u,
                           c0.b + (c1.b - c0.b) * u, c0.a + (c1.a - c0.a) * u};
        }
    }
    return gradient->colors[n - 1u];
}

/* A square with four circular corners of radius half the side has one
 * common arc centre. Use the same analytic circle for fills and rings. */
static bool sdf_is_circle(const optics_gfx_canvas_push *pc) {
    float r = pc->sdf.box[2];
    return r > 0.0f && r == pc->sdf.box[3] && pc->sdf.curvature == 0.0f && pc->sdf.radii[0] == r &&
           pc->sdf.radii[1] == r && pc->sdf.radii[2] == r && pc->sdf.radii[3] == r;
}

static vec4f frag_sdf(const optics_gfx_canvas_push *pc, bool circle, vec4f vcol, float px,
                      float py) {
    float cx = pc->sdf.box[0], cy = pc->sdf.box[1];
    float hx = pc->sdf.box[2], hy = pc->sdf.box[3];
    optics_gfx_corner_radii radii = {pc->sdf.radii[0], pc->sdf.radii[1], pc->sdf.radii[2],
                                     pc->sdf.radii[3]};

    /* Map the fragment back into shape space with the inverse linear part,
     * then evaluate the shared field there (ADR-0118 / ADR-0175). The mapping
     * is exact for any similarity, which is all `canvas_sdf_similarity` admits. */
    float rx = px - cx, ry = py - cy;
    optics_gfx_point p = {pc->sdf.inv[0] * rx + pc->sdf.inv[1] * ry,
                          pc->sdf.inv[2] * rx + pc->sdf.inv[3] * ry};

    /* The *same* primitives the canvas_sdf.frag pipeline evaluates, so host and
     * device coverage agree by construction rather than by tolerance. */
    float d_caster = circle ? optics_gfx_sdf_circle(p, hx)
                            : optics_gfx_sdf_rrect(p, hx, hy, radii, pc->sdf.curvature);
    float aa = pc->sdf.aa > 1e-4f ? pc->sdf.aa : 1e-4f;
    float cov;
    if (pc->sdf.shadow[0] > 0.0f) {
        float outer_mask = 0.5f + d_caster / aa;
        if (outer_mask < 0.0f)
            outer_mask = 0.0f;
        else if (outer_mask > 1.0f)
            outer_mask = 1.0f;
        optics_gfx_point p_sh = {p.x - pc->sdf.shadow[2], p.y - pc->sdf.shadow[3]};
        float d_sh =
            optics_gfx_sdf_rrect(p_sh, hx, hy, radii, pc->sdf.curvature) - pc->sdf.shadow[1];
        float sigma = pc->sdf.shadow[0] * 0.5f;
        if (sigma < 1e-4f)
            sigma = 1e-4f;
        float u = (d_sh > 0.0f ? d_sh : 0.0f) / sigma;
        cov = expf(-0.5f * u * u) * outer_mask;
    } else {
        float d = optics_gfx_sdf_ring(d_caster, pc->sdf.stroke_hw);
        cov = optics_gfx_sdf_coverage(d, aa);
    }
    return (vec4f){vcol.r * cov, vcol.g * cov, vcol.b * cov, vcol.a * cov};
}

/* ------------------------------------------------------------------ */
/*  Rasterizer                                                        */
/* ------------------------------------------------------------------ */

static inline float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/* Match Vulkan's top-left fill convention in the canvas's y-down coordinate
 * system. For a positive-area triangle, top edges run left-to-right and left
 * edges run bottom-to-top. Exactly one of two oppositely directed shared edges
 * is therefore inclusive. */
static inline bool edge_is_top_left(float ax, float ay, float bx, float by) {
    float dy = by - ay;
    float dx = bx - ax;
    return dy < 0.0f || (dy == 0.0f && dx > 0.0f);
}

/* Blend a premultiplied linear fragment into a framebuffer pixel. Matches the
 * fixed-function VkBlendFactor presets used by the Vulkan pipelines. */
static inline void cpu_blend_pixel(float *dst, vec4f frag, optics_gfx_blend_mode blend) {
    switch (blend) {
    case OPTICS_GFX_BLEND_SRC:
        dst[0] = frag.r;
        dst[1] = frag.g;
        dst[2] = frag.b;
        dst[3] = frag.a;
        break;
    case OPTICS_GFX_BLEND_PLUS:
        dst[0] = frag.r + dst[0];
        dst[1] = frag.g + dst[1];
        dst[2] = frag.b + dst[2];
        dst[3] = frag.a + dst[3];
        break;
    case OPTICS_GFX_BLEND_MULTIPLY: {
        float inva = 1.0f - frag.a;
        dst[0] = frag.r * dst[0] + dst[0] * inva;
        dst[1] = frag.g * dst[1] + dst[1] * inva;
        dst[2] = frag.b * dst[2] + dst[2] * inva;
        dst[3] = frag.a * dst[3] + dst[3] * inva;
        break;
    }
    default: /* SRC_OVER */
    {
        float inv = 1.0f - frag.a;
        dst[0] = frag.r + dst[0] * inv;
        dst[1] = frag.g + dst[1] * inv;
        dst[2] = frag.b + dst[2] * inv;
        dst[3] = frag.a + dst[3] * inv;
        break;
    }
    }
}

#ifdef OPTICS_GFX_CPU_PTHREADS
typedef struct cpu_worker_arg {
    optics_gfx_cpu_pool *pool;
    uint32_t index;
} cpu_worker_arg;

static void *cpu_pool_worker(void *raw) {
    cpu_worker_arg *arg = raw;
    optics_gfx_cpu_pool *p = arg->pool;
    uint32_t idx = arg->index;
    free(arg);

    uint64_t seen = 0;
    pthread_mutex_lock(&p->mu);
    for (;;) {
        while (!p->shutdown && p->generation == seen)
            pthread_cond_wait(&p->cv_work, &p->mu);
        if (p->shutdown)
            break;
        seen = p->generation;
        cpu_strip_fn fn = p->fn;
        void *ctx = p->ctx;
        int total_rows = p->y_end - p->y_start;
        uint32_t chunks = p->worker_count + 1u; /* workers + calling thread */
        int y0 = p->y_start + (int)(((int64_t)total_rows * (idx + 1u)) / chunks);
        int y1 = p->y_start + (int)(((int64_t)total_rows * (idx + 2u)) / chunks);
        pthread_mutex_unlock(&p->mu);

        if (y0 < y1)
            fn(ctx, y0, y1);

        pthread_mutex_lock(&p->mu);
        if (--p->active == 0)
            pthread_cond_signal(&p->cv_done);
    }
    pthread_mutex_unlock(&p->mu);
    return nullptr;
}

static optics_gfx_cpu_pool *cpu_pool_get(optics_gfx_cpu_canvas *v) {
    optics_gfx_cpu_canvas *owner = v->owner ? v->owner : v;
    if (owner->pool)
        return owner->pool;
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu <= 1)
        return nullptr;
    uint32_t workers = (uint32_t)(ncpu - 1);
    if (workers > OPTICS_GFX_CPU_MAX_WORKERS)
        workers = OPTICS_GFX_CPU_MAX_WORKERS;

    optics_gfx_cpu_pool *p = calloc(1, sizeof *p);
    if (!p)
        return nullptr;
    if (pthread_mutex_init(&p->mu, nullptr) != 0) {
        free(p);
        return nullptr;
    }
    if (pthread_cond_init(&p->cv_work, nullptr) != 0) {
        pthread_mutex_destroy(&p->mu);
        free(p);
        return nullptr;
    }
    if (pthread_cond_init(&p->cv_done, nullptr) != 0) {
        pthread_cond_destroy(&p->cv_work);
        pthread_mutex_destroy(&p->mu);
        free(p);
        return nullptr;
    }
    for (uint32_t i = 0; i < workers; ++i) {
        cpu_worker_arg *arg = malloc(sizeof *arg);
        if (!arg)
            break;
        arg->pool = p;
        arg->index = i;
        if (pthread_create(&p->threads[p->worker_count], nullptr, cpu_pool_worker, arg) != 0) {
            free(arg);
            break;
        }
        p->worker_count++;
    }
    if (p->worker_count == 0) {
        pthread_cond_destroy(&p->cv_done);
        pthread_cond_destroy(&p->cv_work);
        pthread_mutex_destroy(&p->mu);
        free(p);
        return nullptr;
    }
    owner->pool = p;
    return p;
}

static void cpu_pool_destroy(optics_gfx_cpu_pool *p) {
    if (!p)
        return;
    pthread_mutex_lock(&p->mu);
    p->shutdown = true;
    pthread_cond_broadcast(&p->cv_work);
    pthread_mutex_unlock(&p->mu);
    for (uint32_t i = 0; i < p->worker_count; ++i)
        pthread_join(p->threads[i], nullptr);
    pthread_cond_destroy(&p->cv_done);
    pthread_cond_destroy(&p->cv_work);
    pthread_mutex_destroy(&p->mu);
    free(p);
}
#endif

static void cpu_parallel_rows(optics_gfx_cpu_canvas *v, int y_start, int y_end, int width,
                              cpu_strip_fn fn, void *ctx) {
    int rows = y_end - y_start;
    if (rows <= 0)
        return;
#ifdef OPTICS_GFX_CPU_PTHREADS
    if (rows >= OPTICS_GFX_CPU_PARALLEL_MIN_ROWS &&
        (int64_t)rows * (int64_t)width >= OPTICS_GFX_CPU_PARALLEL_MIN_PIXELS) {
        optics_gfx_cpu_pool *p = cpu_pool_get(v);
        if (p && p->worker_count > 0) {
            pthread_mutex_lock(&p->mu);
            p->fn = fn;
            p->ctx = ctx;
            p->y_start = y_start;
            p->y_end = y_end;
            p->active = p->worker_count;
            p->generation++;
            pthread_cond_broadcast(&p->cv_work);
            pthread_mutex_unlock(&p->mu);

            uint32_t chunks = p->worker_count + 1u;
            int y0 = y_start;
            int y1 = y_start + (int)(((int64_t)rows) / chunks);
            if (y0 < y1)
                fn(ctx, y0, y1);

            pthread_mutex_lock(&p->mu);
            while (p->active > 0)
                pthread_cond_wait(&p->cv_done, &p->mu);
            pthread_mutex_unlock(&p->mu);
            return;
        }
    }
#else
    (void)v;
    (void)width;
#endif
    fn(ctx, y_start, y_end);
}

typedef struct raster_tri_ctx {
    optics_gfx_cpu_canvas *v;
    canvas_pipe_id id;
    const optics_gfx_canvas_push *pc;
    const cpu_gradient *gradient;
    bool circle;
    optics_gfx_blend_mode blend;
    float ax, ay, bx, by, cx, cy;
    float inv_area;
    vec4f ca, cb, cc;
    bool edge0_inclusive, edge1_inclusive, edge2_inclusive;
    int minx, maxx;
} raster_tri_ctx;

static void raster_tri_strip(void *raw, int y0, int y1) {
    const raster_tri_ctx *t = raw;
    optics_gfx_cpu_canvas *v = t->v;
    for (int sy = y0; sy < y1; ++sy) {
        for (int sx = t->minx; sx < t->maxx; ++sx) {
            float fx = (float)sx + 0.5f;
            float fy = (float)sy + 0.5f;
            float e0 = edge(t->bx, t->by, t->cx, t->cy, fx, fy);
            float e1 = edge(t->cx, t->cy, t->ax, t->ay, fx, fy);
            float e2 = edge(t->ax, t->ay, t->bx, t->by, fx, fy);
            if (e0 < 0.0f || (e0 == 0.0f && !t->edge0_inclusive) || e1 < 0.0f ||
                (e1 == 0.0f && !t->edge1_inclusive) || e2 < 0.0f ||
                (e2 == 0.0f && !t->edge2_inclusive))
                continue;
            float w0 = e0 * t->inv_area;
            float w1 = e1 * t->inv_area;
            float w2 = e2 * t->inv_area;

            vec4f frag;
            switch (t->id) {
            case CANVAS_PIPE_GRADIENT:
                frag = frag_gradient(t->pc, t->gradient, fx, fy);
                break;
            case CANVAS_PIPE_SDF: {
                vec4f vc = {w0 * t->ca.r + w1 * t->cb.r + w2 * t->cc.r,
                            w0 * t->ca.g + w1 * t->cb.g + w2 * t->cc.g,
                            w0 * t->ca.b + w1 * t->cb.b + w2 * t->cc.b,
                            w0 * t->ca.a + w1 * t->cb.a + w2 * t->cc.a};
                frag = frag_sdf(t->pc, t->circle, vc, fx, fy);
                break;
            }
            case CANVAS_PIPE_IMAGE:
                return; /* textured image: unsupported on CPU */
            default:    /* CANVAS_PIPE_SOLID */
                frag = (vec4f){w0 * t->ca.r + w1 * t->cb.r + w2 * t->cc.r,
                               w0 * t->ca.g + w1 * t->cb.g + w2 * t->cc.g,
                               w0 * t->ca.b + w1 * t->cb.b + w2 * t->cc.b,
                               w0 * t->ca.a + w1 * t->cb.a + w2 * t->cc.a};
                break;
            }

            float *dst = &v->fb[((size_t)sy * v->width + sx) * 4];
            cpu_blend_pixel(dst, frag, t->blend);
        }
    }
}

static void raster_tri(optics_gfx_cpu_canvas *v, optics_gfx_recti clip, canvas_pipe_id id,
                       const optics_gfx_canvas_push *pc, const cpu_gradient *gradient,
                       optics_gfx_blend_mode blend, const optics_gfx_canvas_vertex *a,
                       const optics_gfx_canvas_vertex *b, const optics_gfx_canvas_vertex *c) {
    const optics_gfx_canvas_vertex *va = a;
    const optics_gfx_canvas_vertex *vb = b;
    const optics_gfx_canvas_vertex *vc = c;
    float ax = va->pos[0], ay = va->pos[1];
    float bx = vb->pos[0], by = vb->pos[1];
    float cx = vc->pos[0], cy = vc->pos[1];
    float area = edge(ax, ay, bx, by, cx, cy);
    if (fabsf(area) < 1e-7f)
        return;
    if (area < 0.0f) {
        const optics_gfx_canvas_vertex *tmp_v = vb;
        vb = vc;
        vc = tmp_v;
        float tmp = bx;
        bx = cx;
        cx = tmp;
        tmp = by;
        by = cy;
        cy = tmp;
        area = -area;
    }
    float inv_area = 1.0f / area;
    vec4f ca = unpack_color(va->color), cb = unpack_color(vb->color), cc = unpack_color(vc->color);

    bool edge0_inclusive = edge_is_top_left(bx, by, cx, cy);
    bool edge1_inclusive = edge_is_top_left(cx, cy, ax, ay);
    bool edge2_inclusive = edge_is_top_left(ax, ay, bx, by);

    int cx0 = clip.x, cy0 = clip.y;
    int cx1 = clip.x + (int)clip.w, cy1 = clip.y + (int)clip.h;

    int minx = (int)floorf(fminf(ax, fminf(bx, cx)));
    int maxx = (int)ceilf(fmaxf(ax, fmaxf(bx, cx)));
    int miny = (int)floorf(fminf(ay, fminf(by, cy)));
    int maxy = (int)ceilf(fmaxf(ay, fmaxf(by, cy)));
    if (minx < cx0)
        minx = cx0;
    if (miny < cy0)
        miny = cy0;
    if (maxx > cx1)
        maxx = cx1;
    if (maxy > cy1)
        maxy = cy1;
    if (minx < 0)
        minx = 0;
    if (miny < 0)
        miny = 0;
    if (maxx > (int)v->width)
        maxx = (int)v->width;
    if (maxy > (int)v->height)
        maxy = (int)v->height;
    if (minx >= maxx || miny >= maxy)
        return;

    raster_tri_ctx ctx = {
        .v = v,
        .id = id,
        .pc = pc,
        .gradient = gradient,
        .circle = id == CANVAS_PIPE_SDF && sdf_is_circle(pc),
        .blend = blend,
        .ax = ax,
        .ay = ay,
        .bx = bx,
        .by = by,
        .cx = cx,
        .cy = cy,
        .inv_area = inv_area,
        .ca = ca,
        .cb = cb,
        .cc = cc,
        .edge0_inclusive = edge0_inclusive,
        .edge1_inclusive = edge1_inclusive,
        .edge2_inclusive = edge2_inclusive,
        .minx = minx,
        .maxx = maxx,
    };
    cpu_parallel_rows(v, miny, maxy, maxx - minx, raster_tri_strip, &ctx);
}

/* ------------------------------------------------------------------ */
/*  Glyph run blit (host atlas — ADR-0019)                             */
/* ------------------------------------------------------------------ */

/* Unpack the UV that draw_glyph_run stored as unorm16x2 in vertex::_pad. */
static inline void unpack_uv(uint32_t pad, float *u, float *v) {
    *u = (float)(pad & 0xFFFFu) / 65535.0f;
    *v = (float)(pad >> 16) / 65535.0f;
}

/* Nearest filtering with clamp-to-edge preserves the atlas's R8 coverage. */
static inline float sample_cov(const uint8_t *atlas, uint32_t aw, uint32_t ah, float u, float v) {
    int x = (int)(u * (float)aw);
    int y = (int)(v * (float)ah);
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x > (int)aw - 1)
        x = (int)aw - 1;
    if (y > (int)ah - 1)
        y = (int)ah - 1;
    return atlas[(size_t)y * aw + x] * (1.0f / 255.0f);
}

/* Interpolate UVs at each covered pixel centre, then blend the tinted
 * coverage once, including pixels on the shared triangle edge. */
static void raster_glyph_quad(optics_gfx_cpu_canvas *v, optics_gfx_recti clip,
                              const optics_gfx_canvas_vertex *verts, const uint8_t *atlas,
                              uint32_t aw, uint32_t ah) {
    /* The quad's six vertices form an axis-aligned rect (draw_glyph_run
     * emits p0,p1,p2,p3 = TL,TR,BR,BL). Use min/max over all six for
     * robustness against winding. Positions are already in output pixels. */
    float minx = verts[0].pos[0], maxx = minx;
    float miny = verts[0].pos[1], maxy = miny;
    for (int i = 1; i < 6; i++) {
        float x = verts[i].pos[0], y = verts[i].pos[1];
        if (x < minx)
            minx = x;
        if (x > maxx)
            maxx = x;
        if (y < miny)
            miny = y;
        if (y > maxy)
            maxy = y;
    }

    int cx0 = clip.x, cy0 = clip.y;
    int cx1 = clip.x + (int)clip.w, cy1 = clip.y + (int)clip.h;

    int sx0 = (int)floorf(minx);
    int sy0 = (int)floorf(miny);
    int sx1 = (int)ceilf(maxx);
    int sy1 = (int)ceilf(maxy);
    if (sx0 < cx0)
        sx0 = cx0;
    if (sy0 < cy0)
        sy0 = cy0;
    if (sx1 > cx1)
        sx1 = cx1;
    if (sy1 > cy1)
        sy1 = cy1;
    if (sx0 < 0)
        sx0 = 0;
    if (sy0 < 0)
        sy0 = 0;
    if (sx1 > (int)v->width)
        sx1 = (int)v->width;
    if (sy1 > (int)v->height)
        sy1 = (int)v->height;

    vec4f tint = unpack_color(verts[0].color);

    const optics_gfx_canvas_vertex *ta[3] = {&verts[0], &verts[1], &verts[2]};
    const optics_gfx_canvas_vertex *tb[3] = {&verts[3], &verts[4], &verts[5]};
    float tax[3], tay[3], tbx[3], tby[3];
    for (int i = 0; i < 3; i++) {
        tax[i] = ta[i]->pos[0];
        tay[i] = ta[i]->pos[1];
        tbx[i] = tb[i]->pos[0];
        tby[i] = tb[i]->pos[1];
    }
    float area_a = edge(tax[0], tay[0], tax[1], tay[1], tax[2], tay[2]);
    float area_b = edge(tbx[0], tby[0], tbx[1], tby[1], tbx[2], tby[2]);
    bool use_a = fabsf(area_a) > 1e-7f;
    bool use_b = fabsf(area_b) > 1e-7f;
    if (!use_a && !use_b)
        return;

    for (int sy = sy0; sy < sy1; ++sy) {
        for (int sx = sx0; sx < sx1; ++sx) {
            float fx = (float)sx + 0.5f;
            float fy = (float)sy + 0.5f;
            /* Find which triangle covers this sample and its barycentric UV. */
            float w0 = 0, w1 = 0, w2 = 0;
            float u = 0.0f, vv = 0.0f;
            bool hit = false;
            if (use_a) {
                float ia = 1.0f / area_a;
                w0 = edge(tax[1], tay[1], tax[2], tay[2], fx, fy) * ia;
                w1 = edge(tax[2], tay[2], tax[0], tay[0], fx, fy) * ia;
                w2 = edge(tax[0], tay[0], tax[1], tay[1], fx, fy) * ia;
                if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                    float u0, v0, u1, v1, u2, v2;
                    unpack_uv(ta[0]->_pad, &u0, &v0);
                    unpack_uv(ta[1]->_pad, &u1, &v1);
                    unpack_uv(ta[2]->_pad, &u2, &v2);
                    u = w0 * u0 + w1 * u1 + w2 * u2;
                    vv = w0 * v0 + w1 * v1 + w2 * v2;
                    hit = true;
                }
            }
            if (!hit && use_b) {
                float ib = 1.0f / area_b;
                w0 = edge(tbx[1], tby[1], tbx[2], tby[2], fx, fy) * ib;
                w1 = edge(tbx[2], tby[2], tbx[0], tby[0], fx, fy) * ib;
                w2 = edge(tbx[0], tby[0], tbx[1], tby[1], fx, fy) * ib;
                if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                    float u3, v3, u4, v4, u5, v5;
                    unpack_uv(tb[0]->_pad, &u3, &v3);
                    unpack_uv(tb[1]->_pad, &u4, &v4);
                    unpack_uv(tb[2]->_pad, &u5, &v5);
                    u = w0 * u3 + w1 * u4 + w2 * u5;
                    vv = w0 * v3 + w1 * v4 + w2 * v5;
                    hit = true;
                }
            }
            if (!hit)
                continue;

            float cov = sample_cov(atlas, aw, ah, u, vv);
            if (cov <= 0.0f)
                continue;

            /* premultiplied tint × coverage, SRC_OVER. */
            float *dst = &v->fb[((size_t)sy * v->width + sx) * 4];
            float pr = tint.r * cov;
            float pg = tint.g * cov;
            float pb = tint.b * cov;
            float pa = tint.a * cov;
            float inv = 1.0f - pa;
            dst[0] = pr + dst[0] * inv;
            dst[1] = pg + dst[1] * inv;
            dst[2] = pb + dst[2] * inv;
            dst[3] = pa + dst[3] * inv;
        }
    }
}

/* ------------------------------------------------------------------ */
/*  Vtable                                                            */
/* ------------------------------------------------------------------ */

static optics_gfx_result cpu_canvas_init(const optics_gfx_canvas_backend *self,
                                         optics_gfx_canvas *c) {
    (void)self;
    if (c->fb_width == 0 || c->fb_height == 0 ||
        (uint64_t)c->fb_width > (uint64_t)UINT32_MAX / (4u * sizeof(float)) ||
        (uint64_t)c->fb_height >
            (uint64_t)UINT32_MAX / (4u * sizeof(float)) / (uint64_t)c->fb_width) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "CPU canvas framebuffer size overflow");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }

    optics_gfx_cpu_canvas *v = calloc(1, sizeof(*v));
    if (!v)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    v->width = c->fb_width;
    v->height = c->fb_height;
    v->fb = calloc((size_t)v->width * v->height * 4, sizeof(float));
    if (!v->fb) {
        free(v);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    v->base_fb = v->fb;
    v->layer_top = 0;
    c->backend_data = v;
    return OPTICS_GFX_OK;
}

static void cpu_canvas_destroy(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (!v)
        return;
    if (v->target_scratch) {
        c->backend_data = v->target_scratch;
        cpu_canvas_destroy(self, c);
        c->backend_data = v;
    }
    for (uint32_t i = 0; i < OPTICS_GFX_CPU_MAX_LAYERS; ++i) {
        free(v->layers[i].fb);
    }
#ifdef OPTICS_GFX_CPU_PTHREADS
    cpu_pool_destroy(v->pool);
    v->pool = nullptr;
#endif
    free(v->base_fb);
    free(v->rgba8);
    free(v->cover_scratch);
    free(v->coverage);
    free(v);
    c->backend_data = nullptr;
}

static float cpu_rrect_coverage(float px, float py, optics_gfx_rect r, optics_gfx_corner_radii cr) {
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    float hx = r.w * 0.5f;
    float hy = r.h * 0.5f;
    float rad = (px < cx) ? ((py < cy) ? cr.tl : cr.bl) : ((py < cy) ? cr.tr : cr.br);
    float qx = fabsf(px - cx) - (hx - rad);
    float qy = fabsf(py - cy) - (hy - rad);
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    if (inside > 0.0f)
        inside = 0.0f;
    float d = hypotf(ox, oy) + inside - rad;
    return optics_gfx_sdf_coverage(d, 1.0f);
}

static optics_gfx_result cpu_save_layer(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                        const optics_gfx_recti *bounds, float opacity,
                                        const optics_gfx_layer_clip *clip) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (!v)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (v->layer_top >= OPTICS_GFX_CPU_MAX_LAYERS)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    if (!bounds)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_recti area = canvas_layer_area(&c->pass_damage, *bounds, v->width, v->height);

    optics_gfx_cpu_layer *layer = &v->layers[v->layer_top];
    if (!layer->fb) {
        /* High-water storage, reused for the canvas lifetime: a layer is a
         * per-frame operation and may not allocate per save (ADR-0190). */
        layer->fb = calloc((size_t)v->width * v->height * 4, sizeof(float));
        if (!layer->fb)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    } else if (area.w > 0 && area.h > 0) {
        /* Clear only the area: pixels outside it are never read by restore,
         * so stale content there is inert (and the pooled buffer is reused). */
        for (uint32_t y = 0; y < area.h; ++y)
            memset(layer->fb + ((size_t)(area.y + (int32_t)y) * v->width + (size_t)area.x) * 4, 0,
                   (size_t)area.w * 4 * sizeof(float));
    }

    layer->opacity = opacity;
    layer->area = area;
    layer->clip = clip ? *clip : (optics_gfx_layer_clip){};
    v->layer_top++;
    v->fb = layer->fb;
    return OPTICS_GFX_OK;
}

static void cpu_restore_layer(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (!v || v->layer_top == 0)
        return;

    v->layer_top--;
    optics_gfx_cpu_layer *layer = &v->layers[v->layer_top];
    const optics_gfx_recti area = layer->area;
    float *layer_fb = layer->fb;
    float opacity = layer->opacity;
    if (opacity < 0.0f)
        opacity = 0.0f;
    if (opacity > 1.0f)
        opacity = 1.0f;
    const optics_gfx_layer_clip clip = layer->clip;

    float *parent_fb = (v->layer_top > 0) ? v->layers[v->layer_top - 1].fb : v->base_fb;

    /* For squircle curvature, rasterize exact analytic coverage of the rounded
     * rect path so CPU and Vulkan agree by construction (ADR-0019). */
    const float *path_cov = nullptr;
    if (clip.active && clip.curvature > 0.0f && area.w > 0 && area.h > 0) {
        size_t need = (size_t)area.w * area.h;
        if (need > v->cover_scratch_n) {
            float *grown = realloc(v->cover_scratch, need * sizeof(float));
            if (grown) {
                v->cover_scratch = grown;
                v->cover_scratch_n = need;
            }
        }
        if (v->cover_scratch && need <= v->cover_scratch_n) {
            optics_gfx_mat3x2 saved_tx = c->states[c->state_top].transform;
            c->states[c->state_top].transform = optics_gfx_mat3x2_identity();
            optics_gfx_path_segment segs[24];
            optics_gfx_path path = {.segments = segs, .capacity = 24};
            optics_gfx_path_add_rrect(&path, clip.rect, clip.radii, clip.curvature);
            flatten_multi fm = canvas_flatten_path(c, &path, 1.0f);
            c->states[c->state_top].transform = saved_tx;
            if (fm.contour_count > 0 && fm.point_count >= 3 &&
                canvas_coverage_rasterize(c->scratch_pts, c->scratch_contours, fm.contour_count,
                                          OPTICS_GFX_FILL_NON_ZERO, (float)area.x, (float)area.y,
                                          area.w, area.h, v->cover_scratch) == OPTICS_GFX_OK) {
                path_cov = v->cover_scratch;
            }
        }
    }

    /* ADR-0190: composite exactly the layer area, never the whole extent. */
    for (uint32_t y = 0; y < area.h; ++y) {
        float py = (float)(area.y + (int32_t)y) + 0.5f;
        for (uint32_t x = 0; x < area.w; ++x) {
            const size_t i =
                ((size_t)(area.y + (int32_t)y) * v->width + (size_t)(area.x + (int32_t)x));
            float *l = &layer_fb[i * 4];
            float alpha = opacity;
            if (clip.active) {
                if (path_cov) {
                    alpha *= path_cov[(size_t)y * area.w + x];
                } else {
                    float px = (float)(area.x + (int32_t)x) + 0.5f;
                    alpha *= cpu_rrect_coverage(px, py, clip.rect, clip.radii);
                }
                if (alpha <= 0.0f)
                    continue;
            }
            float la = l[3] * alpha;
            if (la <= 0.0f)
                continue;
            float lr = l[0] * alpha;
            float lg = l[1] * alpha;
            float lb = l[2] * alpha;
            float *p = &parent_fb[i * 4];
            float inv_la = 1.0f - la;
            p[0] = lr + p[0] * inv_la;
            p[1] = lg + p[1] * inv_la;
            p[2] = lb + p[2] * inv_la;
            p[3] = la + p[3] * inv_la;
        }
    }

    /* The buffer stays pooled for this depth; the next save clears its area. */
    layer->area = (optics_gfx_recti){0, 0, 0, 0};
    layer->clip = (optics_gfx_layer_clip){};
    v->fb = parent_fb;
}

static const uint8_t *cpu_read_pixels(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                      uint32_t *width, uint32_t *height, uint32_t *stride);

/* RGBA8 targets are the authoritative storage between passes. Load every
 * sample from that target, preserving untouched pixels across dirty passes. */
static void cpu_load_target(optics_gfx_cpu_canvas *v, const canvas_cpu_target *target) {
    for (uint32_t y = 0; y < v->height; ++y) {
        for (uint32_t x = 0; x < v->width; ++x) {
            const uint8_t *px = target->pixels + y * target->stride + x * 4;
            vec4f color = decode_premul_rgba8(px);
            float *dst = v->fb + ((size_t)y * v->width + x) * 4;
            dst[0] = color.r;
            dst[1] = color.g;
            dst[2] = color.b;
            dst[3] = color.a;
        }
    }
}

static void cpu_fill_box(optics_gfx_cpu_canvas *v, optics_gfx_recti box, vec4f color) {
    for (uint32_t y = 0; y < box.h; ++y) {
        float *dst = v->fb + ((size_t)(box.y + y) * v->width + box.x) * 4;
        for (uint32_t x = 0; x < box.w; ++x, dst += 4) {
            dst[0] = color.r;
            dst[1] = color.g;
            dst[2] = color.b;
            dst[3] = color.a;
        }
    }
}

static optics_gfx_result cpu_begin_pass(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                        optics_gfx_frame *f, optics_gfx_image *target,
                                        const canvas_pass_config *config) {
    (void)self;
    (void)f;
    if (target) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "CPU canvas has no offscreen target (v1)");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_cpu_canvas *root = cpu(c);
    optics_gfx_cpu_canvas *v = root;
    const canvas_cpu_target *host = c->cpu_target.pixels ? &c->cpu_target : nullptr;
    uint32_t width = host ? host->width : root->width;
    uint32_t height = host ? host->height : root->height;
    optics_gfx_recti area;
    if (!canvas_pass_render_bounds(config, width, height, &area)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "Canvas damage scope names no pixel of the target");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (host) {
        v = root->target_scratch;
        if (v && (v->width != width || v->height != height)) {
            c->backend_data = v;
            cpu_canvas_destroy(self, c);
            c->backend_data = root;
            root->target_scratch = nullptr;
            v = nullptr;
        }
        if (!v) {
            c->fb_width = width;
            c->fb_height = height;
            optics_gfx_result result = cpu_canvas_init(self, c);
            if (result != OPTICS_GFX_OK) {
                c->backend_data = root;
                return result;
            }
            v = cpu(c);
            v->rgba8 = malloc((size_t)width * height * 4);
            if (!v->rgba8) {
                cpu_canvas_destroy(self, c);
                c->backend_data = root;
                return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            }
            v->owner = root;
            root->target_scratch = v;
        }
        c->backend_data = v;
        cpu_load_target(v, host);
    }
    c->pass_damage = *config;
    v->pass_area_count =
        canvas_pass_areas(config, width, height, v->pass_areas, OPTICS_GFX_DAMAGE_CAPACITY);
    if (v->pass_area_count == 1 && v->pass_areas[0].w == width && v->pass_areas[0].h == height) {
        /* Disjoint decomposition can overflow even with a bounded input.
         * In that case the whole pass, including layers, covers the extent. */
        area = v->pass_areas[0];
        c->pass_damage.damage = (optics_gfx_damage){};
    }
    for (uint32_t i = 0; i < v->pass_area_count; ++i) {
        if (!optics_gfx_append_disjoint_recti(v->pending, &v->pending_count,
                                              OPTICS_GFX_DAMAGE_CAPACITY, v->pass_areas[i])) {
            v->pending[0] = (optics_gfx_recti){0, 0, width, height};
            v->pending_count = 1;
            break;
        }
    }
    if (config->clear_color) {
        vec4f cc = unpack_color(*config->clear_color);
        for (uint32_t a = 0; a < v->pass_area_count; a++)
            cpu_fill_box(v, v->pass_areas[a], cc);
    }

    c->pass_active = true;
    c->target_pass = false;
    c->target = nullptr;
    c->fb_width = v->width;
    c->fb_height = v->height;
    c->states[0].scissor = area;
    return OPTICS_GFX_OK;
}

static void cpu_end_pass(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (c->cpu_target.pixels) {
        const uint8_t *pixels = cpu_read_pixels(self, c, nullptr, nullptr, nullptr);
        const canvas_cpu_target *target = &c->cpu_target;
        for (uint32_t a = 0; a < v->pass_area_count; a++) {
            const optics_gfx_recti r = v->pass_areas[a];
            for (uint32_t y = r.y; y < r.y + r.h; ++y) {
                memcpy(target->pixels + y * target->stride + (size_t)r.x * 4u,
                       pixels + ((size_t)y * v->width + r.x) * 4u, (size_t)r.w * 4u);
            }
        }
        c->backend_data = v->owner;
    }
    c->pass_active = false;
}

static bool cpu_fill_rect(optics_gfx_canvas *c, optics_gfx_recti box, optics_gfx_color color,
                          optics_gfx_blend_mode blend) {
    if (blend != OPTICS_GFX_BLEND_SRC &&
        !(blend == OPTICS_GFX_BLEND_SRC_OVER && (color >> 24) == 255))
        return false;
    optics_gfx_cpu_canvas *v = cpu(c);
    const vec4f fill = unpack_color(color);
    for (uint32_t i = 0; i < v->pass_area_count; i++) {
        optics_gfx_recti part;
        if (canvas_intersect_pixels(v->pass_areas[i], box, &part))
            cpu_fill_box(v, part, fill);
    }
    return true;
}

static void cpu_submit(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                       canvas_pipe_id id, const optics_gfx_canvas_push *push,
                       const optics_gfx_canvas_vertex *verts, uint32_t vertex_count) {
    (void)self;
    if (!c->recording || vertex_count < 3 || id == CANVAS_PIPE_IMAGE)
        return;

    optics_gfx_cpu_canvas *v = cpu(c);
    const optics_gfx_recti scissor = c->states[c->state_top].scissor;
    cpu_gradient gradient;
    if (id == CANVAS_PIPE_GRADIENT)
        decode_gradient(&gradient, push);
    bool submitted = false;
    for (uint32_t a = 0; a < v->pass_area_count; ++a) {
        optics_gfx_recti clip;
        if (!canvas_intersect_pixels(v->pass_areas[a], scissor, &clip))
            continue;
        submitted = true;
        if (id == CANVAS_PIPE_GLYPH) {
            const uint8_t *atlas = c->pending_host_atlas;
            uint32_t aw = c->pending_host_atlas_w;
            uint32_t ah = c->pending_host_atlas_h;
            if (!atlas || aw == 0 || ah == 0)
                return;
            for (uint32_t i = 0; i + 6 <= vertex_count; i += 6)
                raster_glyph_quad(v, clip, &verts[i], atlas, aw, ah);
        } else {
            for (uint32_t i = 0; i + 3 <= vertex_count; i += 3)
                raster_tri(v, clip, id, push, &gradient, c->pending_blend, &verts[i], &verts[i + 1],
                           &verts[i + 2]);
        }
    }
    if (!submitted)
        c->dropped_draws++;
}

typedef struct cpu_resolve {
    optics_gfx_cpu_canvas *canvas;
    uint32_t left, right;
} cpu_resolve;

static void cpu_read_pixels_strip(void *raw, int y0, int y1) {
    const cpu_resolve *region = raw;
    optics_gfx_cpu_canvas *v = region->canvas;
    for (int y = y0; y < y1; ++y) {
        for (uint32_t x = region->left; x < region->right; ++x) {
            const float *s = &v->fb[((size_t)y * v->width + x) * 4];
            uint8_t *o = &v->rgba8[((size_t)y * v->width + x) * 4];
            if (x > region->left && s[0] == s[-4] && s[1] == s[-3] && s[2] == s[-2] &&
                s[3] == s[-1]) {
                memcpy(o, o - 4, 4);
                continue;
            }
            float a = s[3];
            float inv_a = a > 0.0f ? 1.0f / a : 0.0f;
            o[3] = (uint8_t)(clampf(a, 0.0f, 1.0f) * 255.0f + 0.5f);
            for (int k = 0; k < 3; ++k) {
                float straight = s[k] * inv_a; /* a == 0 -> black */
                float enc = optics_gfx_srgb_encode(straight);
                o[k] = (uint8_t)(clampf(enc * a, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
    }
}

static const uint8_t *cpu_read_pixels(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                      uint32_t *width, uint32_t *height, uint32_t *stride) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (!v->rgba8) {
        if ((size_t)v->width > SIZE_MAX / (size_t)v->height / 4u)
            return nullptr;
        v->rgba8 = malloc((size_t)v->width * v->height * 4);
        if (!v->rgba8)
            return nullptr;
        v->pending[0] = (optics_gfx_recti){0, 0, v->width, v->height};
        v->pending_count = 1;
    }
    /* ADR-0069 output transform at 1x pixel resolution: un-premultiply,
     * sRGB-encode, re-premultiply, quantise. No dither — deterministic oracle. */
    for (uint32_t i = 0; i < v->pending_count; ++i) {
        const optics_gfx_recti r = v->pending[i];
        cpu_resolve region = {v, (uint32_t)r.x, (uint32_t)r.x + r.w};
        cpu_parallel_rows(v, r.y, r.y + (int)r.h, (int)r.w, cpu_read_pixels_strip, &region);
    }
    v->pending_count = 0;
    if (width)
        *width = v->width;
    if (height)
        *height = v->height;
    if (stride)
        *stride = v->width * 4;
    return v->rgba8;
}

/* Single-channel coverage plane: alpha quantised directly to 8 bits at 1x.
 * The resolve matches cpu_read_pixels' alpha channel exactly, so a mask read
 * here and a premultiplied pixel read there agree on coverage. */
static const uint8_t *cpu_read_coverage(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                                        uint32_t *width, uint32_t *height, uint32_t *stride) {
    (void)self;
    optics_gfx_cpu_canvas *v = cpu(c);
    if (!v || !v->fb || v->width == 0 || v->height == 0)
        return nullptr;
    if (!v->coverage) {
        if ((size_t)v->width > SIZE_MAX / (size_t)v->height)
            return nullptr;
        v->coverage = malloc((size_t)v->width * v->height);
        if (!v->coverage)
            return nullptr;
    }
    for (uint32_t y = 0; y < v->height; ++y) {
        for (uint32_t x = 0; x < v->width; ++x) {
            float a = v->fb[((size_t)y * v->width + x) * 4 + 3];
            v->coverage[(size_t)y * v->width + x] =
                (uint8_t)(clampf(a, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
    if (width)
        *width = v->width;
    if (height)
        *height = v->height;
    if (stride)
        *stride = v->width;
    return v->coverage;
}

/* Analytic coverage fill (ADR-0119): rasterize the contours at 1x pixel
 * resolution and composite the (already premultiplied) colour directly. */
static optics_gfx_result cpu_submit_cover(const optics_gfx_canvas_backend *self,
                                          optics_gfx_canvas *c, const optics_gfx_point *pts,
                                          const optics_gfx_canvas_contour *cons, uint32_t ncons,
                                          optics_gfx_fill_rule rule, const canvas_paint *paint,
                                          optics_gfx_recti clip) {
    (void)self;
    optics_gfx_cpu_canvas *v = c ? c->backend_data : nullptr;
    if (!v || !v->fb || !pts || !cons)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (clip.w <= 0 || clip.h <= 0 || ncons == 0)
        return OPTICS_GFX_OK;

    if (paint->kind != CANVAS_PAINT_SOLID && paint->kind != CANVAS_PAINT_LINEAR_GRADIENT &&
        paint->kind != CANVAS_PAINT_RADIAL_GRADIENT)
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    /* Narrow the coverage sweep to the geometry bbox intersected with clip. */
    float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
    bool have_pt = false;
    for (uint32_t ci = 0; ci < ncons; ++ci) {
        for (uint32_t k = 0; k < cons[ci].count; ++k) {
            optics_gfx_point pt = pts[cons[ci].start + k];
            if (!isfinite(pt.x) || !isfinite(pt.y))
                continue;
            if (!have_pt || pt.x < min_x)
                min_x = pt.x;
            if (!have_pt || pt.x > max_x)
                max_x = pt.x;
            if (!have_pt || pt.y < min_y)
                min_y = pt.y;
            if (!have_pt || pt.y > max_y)
                max_y = pt.y;
            have_pt = true;
        }
    }
    if (!have_pt)
        return OPTICS_GFX_OK;
    int x0 = (int)floorf(min_x), y0 = (int)floorf(min_y);
    int x1 = (int)ceilf(max_x), y1 = (int)ceilf(max_y);
    int cmin_x = clip.x > 0 ? clip.x : 0;
    int cmin_y = clip.y > 0 ? clip.y : 0;
    int cmax_x = clip.x + (int)clip.w;
    int cmax_y = clip.y + (int)clip.h;
    if (cmax_x > (int)v->width)
        cmax_x = (int)v->width;
    if (cmax_y > (int)v->height)
        cmax_y = (int)v->height;
    if (x0 < cmin_x)
        x0 = cmin_x;
    if (y0 < cmin_y)
        y0 = cmin_y;
    if (x1 > cmax_x)
        x1 = cmax_x;
    if (y1 > cmax_y)
        y1 = cmax_y;
    if (x1 <= x0 || y1 <= y0)
        return OPTICS_GFX_OK;

    uint32_t w = (uint32_t)(x1 - x0), h = (uint32_t)(y1 - y0);
    size_t need = (size_t)w * h;
    if (need > v->cover_scratch_n) {
        float *grown = realloc(v->cover_scratch, need * sizeof(float));
        if (!grown)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        v->cover_scratch = grown;
        v->cover_scratch_n = need;
    }
    float *cov = v->cover_scratch;
    optics_gfx_result rc =
        canvas_coverage_rasterize(pts, cons, ncons, rule, (float)x0, (float)y0, w, h, cov);
    if (rc != OPTICS_GFX_OK)
        return rc;

    optics_gfx_canvas_push pc;
    build_push(c, paint, &pc);
    cpu_gradient gradient;
    if (paint->kind != CANVAS_PAINT_SOLID)
        decode_gradient(&gradient, &pc);
    vec4f solid_col = unpack_color(paint->color);

    /* Keep a single analytic mask so damage edges cannot change coverage.
     * Only the final blend is split into disjoint pieces. */
    const optics_gfx_recti mask = {x0, y0, w, h};
    for (uint32_t i = 0; i < v->pass_area_count; ++i) {
        optics_gfx_recti part;
        if (!canvas_intersect_pixels(v->pass_areas[i], mask, &part))
            continue;
        for (int py = part.y; py < part.y + (int)part.h; ++py) {
            for (int px = part.x; px < part.x + (int)part.w; ++px) {
                float a = cov[(size_t)(py - y0) * w + (px - x0)];
                if (a <= 0.0f)
                    continue;
                float px_c = (float)px + 0.5f;
                float py_c = (float)py + 0.5f;
                vec4f src = (paint->kind == CANVAS_PAINT_SOLID)
                                ? solid_col
                                : frag_gradient(&pc, &gradient, px_c, py_c);
                vec4f frag = {src.r * a, src.g * a, src.b * a, src.a * a};
                float *dst = &v->fb[((size_t)py * v->width + px) * 4];
                cpu_blend_pixel(dst, frag, paint->blend);
            }
        }
    }
    return OPTICS_GFX_OK;
}

static const optics_gfx_canvas_backend cpu_backend = {
    .name = "cpu",
    .canvas_init = cpu_canvas_init,
    .canvas_destroy = cpu_canvas_destroy,
    .begin_pass = cpu_begin_pass,
    .end_pass = cpu_end_pass,
    .fill_rect = cpu_fill_rect,
    .submit = cpu_submit,
    .submit_cover = cpu_submit_cover,
    .read_pixels = cpu_read_pixels,
    .read_coverage = cpu_read_coverage,
    .save_layer = cpu_save_layer,
    .restore_layer = cpu_restore_layer,
};

const optics_gfx_canvas_backend *optics_gfx_canvas_backend_cpu(void) {
    return &cpu_backend;
}

/* ------------------------------------------------------------------ */
/*  Public headless-canvas API (gfx/canvas_cpu.h)                    */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_canvas_cpu_create(uint32_t width, uint32_t height, float scale,
                                               optics_gfx_canvas **out) {
    if (!out || width == 0 || height == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "width/height must be non-zero");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_canvas *c = calloc(1, sizeof(*c));
    if (!c)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&c->ref_count, 1u);
    c->device = nullptr;
    c->surface = nullptr;
    c->backend = optics_gfx_canvas_backend_cpu();
    c->content_scale = (scale > 0.0f) ? scale : 1.0f;
    c->states[0].transform = optics_gfx_mat3x2_scale(c->content_scale, c->content_scale);
    c->state_top = 0;
    c->plan_node = UINT32_MAX;
    c->fb_width = width;
    c->fb_height = height;

    optics_gfx_result r = c->backend->canvas_init(c->backend, c);
    if (r != OPTICS_GFX_OK) {
        free(c);
        return r;
    }
    if (!optics_gfx_canvas_alloc_scratch(c)) {
        optics_gfx_canvas_free_scratch(c);
        c->backend->canvas_destroy(c->backend, c);
        free(c);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    *out = c;
    return OPTICS_GFX_OK;
}

const uint8_t *optics_gfx_canvas_cpu_pixels(const optics_gfx_canvas *c, uint32_t *width,
                                            uint32_t *height, uint32_t *stride) {
    return optics_gfx_canvas_read_pixels((optics_gfx_canvas *)c, width, height, stride);
}

const uint8_t *optics_gfx_canvas_cpu_coverage(const optics_gfx_canvas *c, uint32_t *width,
                                              uint32_t *height, uint32_t *stride) {
    if (!c)
        return nullptr;
    return c->backend->read_coverage(c->backend, (optics_gfx_canvas *)c, width, height, stride);
}
