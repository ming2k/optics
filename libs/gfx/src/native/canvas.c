#include "../canvas/backend.h"
#include "../canvas/damage.h"
#include "state.h"
#include "stream.h"
static_assert(sizeof(optics_gfx_canvas_push) == (NATIVE_QUAD - NATIVE_PUSH) * 4);

typedef struct native_edge {
    float point[2], normal[2];
} native_edge;

typedef struct native_quad {
    native_edge edges[4];
    float inv_area;
    uint32_t inclusive;
    uint32_t uv[2];
    optics_gfx_color tint;
} native_quad;

static_assert(sizeof(native_edge) == NATIVE_EDGE_WORDS * 4);
static_assert(offsetof(native_quad, inclusive) == (NATIVE_INCLUSIVE - NATIVE_QUAD) * 4);
static_assert(offsetof(native_quad, inv_area) == (NATIVE_INV_AREA - NATIVE_QUAD) * 4);
static_assert(offsetof(native_quad, uv) == (NATIVE_UV - NATIVE_QUAD) * 4);
static_assert(offsetof(native_quad, tint) == (NATIVE_TINT - NATIVE_QUAD) * 4);
static_assert(sizeof(native_quad) == (NATIVE_PACKET - NATIVE_QUAD) * 4);
static_assert(OPTICS_GFX_CANVAS_MAX_STATES == NATIVE_DEPTH);
static_assert(CANVAS_PIPE_SOLID == 0 && CANVAS_PIPE_GRADIENT == NATIVE_GRADIENT &&
              CANVAS_PIPE_IMAGE == NATIVE_IMAGE && CANVAS_PIPE_GLYPH == NATIVE_GLYPH &&
              CANVAS_PIPE_SDF == NATIVE_SDF && CANVAS_PIPE_VECTOR == 5);

typedef struct batch {
    optics_gfx_recti damage[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t count;
} batch;

static optics_gfx_result reserve_words(optics_gfx_surface *s, uint32_t words, uint32_t **out) {
    const uint32_t limit = UINT32_MAX / 4;
    if (words > limit - s->used)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    uint32_t end = s->used + words;
    if (end > s->capacity) {
        uint32_t size = s->capacity ? s->capacity : 4096;
        while (size < end)
            size = size > limit / 2 ? limit : 2 * size;
        uint32_t *mem = optics_gfx_internal_alloc(s->device, (size_t)size * 4);
        if (!mem)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        if (s->used)
            memcpy(mem, s->words, s->used * 4ull);
        optics_gfx_internal_free(s->device, s->words);
        s->words = mem;
        s->capacity = size;
    }
    uint32_t *p = s->words + s->used;
    memset(p, 0, words * 4ull);
    s->used = end;
    *out = p;
    return OPTICS_GFX_OK;
}

optics_gfx_result native_stream_begin(optics_gfx_surface *s, uint32_t extra_words,
                                      uint32_t **extra) {
    if (s->used)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    const uint32_t cols = (s->info.width + NATIVE_TILE - 1) / NATIVE_TILE;
    const uint32_t rows = (s->info.height + NATIVE_TILE - 1) / NATIVE_TILE;
    const uint32_t base = NATIVE_HEADER + 2 * rows * cols;
    if (extra_words > UINT32_MAX - base)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    uint32_t *p;
    optics_gfx_result r = reserve_words(s, base + extra_words, &p);
    if (r != OPTICS_GFX_OK)
        return r;
    p[0] = s->info.width;
    p[1] = s->info.height;
    p[2] = (s->info.width + 63u) & ~63u;
    if (s->info.format == OPTICS_GFX_FORMAT_RGBA8_UNORM)
        p[2] |= NATIVE_RGBA;
    p[3] = cols;
    if (extra)
        *extra = p + base;
    return OPTICS_GFX_OK;
}

static uint32_t *reserve(optics_gfx_canvas *c, uint32_t words) {
    uint32_t *p = nullptr;
    optics_gfx_result r = reserve_words(c->surface, words, &p);
    if (r != OPTICS_GFX_OK)
        canvas_fail(c, r, "native stream allocation");
    return p;
}
static optics_gfx_recti intersect(optics_gfx_recti r, float x, float y, float right, float bottom) {
    float x0 = fmaxf(r.x, floorf(x)), y0 = fmaxf(r.y, floorf(y));
    float x1 = fminf(r.x + (float)r.w, ceilf(right)), y1 = fminf(r.y + (float)r.h, ceilf(bottom));
    if (x1 <= x0 || y1 <= y0)
        return (optics_gfx_recti){};
    return (optics_gfx_recti){(int32_t)x0, (int32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0)};
}

static void emit(optics_gfx_canvas *c, optics_gfx_recti box, uint32_t op, uint32_t blend,
                 const optics_gfx_canvas_push *pc, const native_quad *quad, uint32_t color_or_image,
                 uint32_t mask) {
    batch *b = c->backend_data;
    optics_gfx_surface *s = c->surface;
    for (uint32_t i = 0; i < b->count; i++) {
        optics_gfx_recti r;
        if (!canvas_intersect_pixels(b->damage[i], box, &r))
            continue;
        uint32_t x0 = r.x / NATIVE_TILE, y0 = r.y / NATIVE_TILE, x1 = (r.x + r.w - 1) / NATIVE_TILE,
                 y1 = (r.y + r.h - 1) / NATIVE_TILE;
        uint32_t off = s->used;
        const uint32_t words = quad ? NATIVE_PACKET : pc ? NATIVE_QUAD : NATIVE_PUSH;
        uint32_t *packet = reserve(c, words + 2 * (x1 - x0 + 1) * (y1 - y0 + 1));
        if (!packet)
            return;
        packet[0] = r.x;
        packet[1] = r.y;
        packet[2] = r.x + r.w;
        packet[3] = r.y + r.h;
        packet[4] = op;
        packet[5] = blend;
        packet[6] = color_or_image;
        packet[7] = mask;
        if (pc)
            memcpy(packet + NATIVE_PUSH, pc, sizeof *pc);
        if (quad)
            memcpy(packet + NATIVE_QUAD, quad, sizeof *quad);
        uint32_t link = off + words;
        for (uint32_t y = y0; y <= y1; y++)
            for (uint32_t x = x0; x <= x1; x++) {
                uint32_t *tile = s->words + NATIVE_HEADER + 2 * (y * s->words[3] + x);
                if (tile[1])
                    s->words[tile[1]] = link;
                else
                    tile[0] = link;
                tile[1] = link;
                s->words[link + 1] = off;
                link += 2;
            }
    }
}

static optics_gfx_result init(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    c->backend_data = optics_gfx_internal_alloc(c->device, sizeof(batch));
    return c->backend_data ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_OUT_OF_MEMORY;
}
static void destroy(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    optics_gfx_internal_free(c->device, c->backend_data);
}
static optics_gfx_result begin(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                               optics_gfx_frame *f, optics_gfx_image *target,
                               const canvas_pass_config *config) {
    if (target)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (!f || f->pass || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_surface *s = f->surface;
    c->fb_width = s->info.width;
    c->fb_height = s->info.height;
    c->pass_damage = *config;
    if (!canvas_pass_render_bounds(config, c->fb_width, c->fb_height, &c->states[0].scissor))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    batch *b = c->backend_data;
    b->count =
        canvas_pass_areas(config, c->fb_width, c->fb_height, b->damage, OPTICS_GFX_DAMAGE_CAPACITY);
    if (!b->count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!s->used) {
        optics_gfx_result r = native_stream_begin(s, 0, nullptr);
        if (r != OPTICS_GFX_OK) {
            canvas_fail(c, r, "native stream allocation");
            return r;
        }
        const optics_gfx_recti area = b->damage[0];
        if (config->clear_color && b->count == 1 && !area.x && !area.y && area.w == c->fb_width &&
            area.h == c->fb_height)
            s->words[2] |= NATIVE_RESET;
    }
    if (config->clear_color)
        emit(c, c->states[0].scissor, NATIVE_RECT, OPTICS_GFX_BLEND_SRC, nullptr, nullptr,
             *config->clear_color, 0);
    if (c->pass_error != OPTICS_GFX_OK)
        return f->error = c->pass_error;
    f->pass = true;
    return OPTICS_GFX_OK;
}
static void end(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    c->frame->pass = false;
    if (c->pass_error == OPTICS_GFX_OK)
        c->recorded_draws++;
    if (c->pass_error != OPTICS_GFX_OK)
        c->frame->error = c->pass_error;
}
static uint32_t texture(optics_gfx_canvas *c, uint32_t handle) {
    optics_gfx_frame *f = c->frame;
    for (size_t k = 0; k < f->count; k++) {
        native_ref *r = &f->refs[k];
        if (!handle || r->image != handle)
            continue;
        if (r->offset)
            return r->offset;
        optics_gfx_image *i = r->object;
        if (i->atlas)
            i = i->atlas;
        size_t bytes = optics_gfx_image_size_bytes(i);
        uint32_t offset = c->surface->used;
        uint32_t *p = reserve(c, NATIVE_IMAGE_HEADER + (bytes + 3) / 4);
        if (!p)
            return 0;
        p[0] = i->width;
        p[1] = i->height;
        p[2] = i->format;
        static_assert(sizeof i->to_srgb == (NATIVE_IMAGE_HEADER - 3) * 4);
        memcpy(p + 3, &i->to_srgb, sizeof i->to_srgb);
        optics_gfx_platform_mutex_lock(&i->device->lock);
        if (i->gpu_dirty && i->gpu_tex.resource) {
            if (native_bindless_image_readback(i->device->gpu, &i->gpu_tex, i->width, i->height,
                                               i->bpp, i->format, i->pixels) == OPTICS_GFX_OK) {
                i->gpu_dirty = false;
            }
        }
        memcpy(p + NATIVE_IMAGE_HEADER, i->pixels, bytes);
        optics_gfx_platform_mutex_unlock(&i->device->lock);
        return r->offset = offset;
    }
    canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unbound sampled image");
    return 0;
}
static bool fill_rect(optics_gfx_canvas *c, optics_gfx_recti box, optics_gfx_color color,
                      optics_gfx_blend_mode blend) {
    c->submit_calls++;
    emit(c, box, NATIVE_RECT, blend, nullptr, nullptr, color, 0);
    return true;
}

/* Orient a boundary from its upper endpoint, breaking horizontal ties
 * from the right. Adjacent quads then project from exactly the same point
 * with the same normal. Only the side that includes a tie differs. */
static void prepare_edge(native_quad *quad, unsigned index, const float a[2], const float b[2],
                         bool reflected) {
    const bool forward = a[1] < b[1] || (a[1] == b[1] && a[0] > b[0]);
    const float *start = forward ? a : b;
    const float *end = forward ? b : a;
    quad->edges[index] = (native_edge){
        .point = {start[0], start[1]},
        .normal = {end[1] - start[1], start[0] - end[0]},
    };
    if (forward != reflected)
        quad->inclusive |= 1u << index;
}

static bool prepare_quad(const optics_gfx_canvas_vertex v[6], native_quad *out) {
    const float *a = v[0].pos, *b = v[1].pos, *c = v[2].pos, *d = v[5].pos;
    const float area = (b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0]);
    if (!isfinite(area) || fabsf(area) < 1e-10f)
        return false;
    *out = (native_quad){
        .inv_area = 1.0f / fabsf(area),
        .uv = {v[0]._pad, v[2]._pad},
        .tint = v[0].color,
    };
    /* Edges at u=0 and v=0 supply the affine map. Use the actual endpoints
     * for u=1 and v=1, since opposite sides can round differently. */
    prepare_edge(out, 0, a, d, area < 0);
    prepare_edge(out, 1, b, a, area < 0);
    prepare_edge(out, 2, c, b, area < 0);
    prepare_edge(out, 3, d, c, area < 0);
    return true;
}

static void submit(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c, canvas_pipe_id id,
                   const optics_gfx_canvas_push *pc, const optics_gfx_canvas_vertex *v,
                   uint32_t count) {
    c->submit_calls++;
    if (count % 6 != 0) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_STATE, "incomplete native canvas quad");
        return;
    }
    if (id == CANVAS_PIPE_SDF) {
        /* emit_sdf_bounds emits axis-aligned quads with a constant color.
         * Half-open pixel-center bounds keep adjacent stroke bands disjoint
         * and avoid a floating-point shared edge through the shape. */
        const optics_gfx_recti clip = c->states[c->state_top].scissor;
        for (; count >= 6 && c->pass_error == OPTICS_GFX_OK; v += 6, count -= 6) {
            optics_gfx_recti box =
                intersect(clip, ceilf(v[0].pos[0] - 0.5f), ceilf(v[0].pos[1] - 0.5f),
                          ceilf(v[2].pos[0] - 0.5f), ceilf(v[2].pos[1] - 0.5f));
            emit(c, box, NATIVE_SDF, c->pending_blend, pc, nullptr, v[0].color, 0);
        }
        return;
    }
    uint32_t im = 0;
    if (id == CANVAS_PIPE_IMAGE || id == CANVAS_PIPE_GLYPH)
        im = texture(c, pc->image_handle);
    for (; count >= 6 && c->pass_error == OPTICS_GFX_OK; v += 6, count -= 6) {
        native_quad quad;
        if (!prepare_quad(v, &quad))
            continue;
        const float x0 = fminf(fminf(v[0].pos[0], v[1].pos[0]), fminf(v[2].pos[0], v[5].pos[0]));
        const float x1 = fmaxf(fmaxf(v[0].pos[0], v[1].pos[0]), fmaxf(v[2].pos[0], v[5].pos[0]));
        const float y0 = fminf(fminf(v[0].pos[1], v[1].pos[1]), fminf(v[2].pos[1], v[5].pos[1]));
        const float y1 = fmaxf(fmaxf(v[0].pos[1], v[1].pos[1]), fmaxf(v[2].pos[1], v[5].pos[1]));
        emit(c, intersect(c->states[c->state_top].scissor, x0, y0, x1, y1), id, c->pending_blend,
             pc, &quad, im, 0);
    }
}

static optics_gfx_result cover(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                               const optics_gfx_point *pts, const optics_gfx_canvas_contour *cons,
                               uint32_t count, optics_gfx_fill_rule rule, const canvas_paint *paint,
                               optics_gfx_recti clip) {
    float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (uint32_t k = 0; k < count; k++)
        for (uint32_t j = 0; j < cons[k].count; j++) {
            optics_gfx_point p = pts[cons[k].start + j];
            x0 = fminf(x0, p.x);
            y0 = fminf(y0, p.y);
            x1 = fmaxf(x1, p.x);
            y1 = fmaxf(y1, p.y);
        }
    optics_gfx_recti box = intersect(clip, x0, y0, x1, y1);
    if (!box.w || !box.h)
        return OPTICS_GFX_OK;
    optics_gfx_canvas_push pc;
    build_push(c, paint, &pc);
    uint32_t im = 0;
    if (paint->kind == CANVAS_PAINT_IMAGE) {
        if (!canvas_track_foreign_image(c, paint->gradient.image.image) ||
            !canvas_track_sampler(c, paint->gradient.image.sampler))
            return c->pass_error;
        im = texture(c, pc.vector.image_handle);
        if (!im)
            return c->pass_error;
    }
    uint32_t off = c->surface->used;
    uint32_t *mask = reserve(c, 4 + box.w * box.h);
    if (!mask)
        return c->pass_error;
    mask[0] = box.x;
    mask[1] = box.y;
    mask[2] = box.w;
    mask[3] = paint->color;
    optics_gfx_result r = canvas_coverage_rasterize(pts, cons, count, rule, box.x, box.y, box.w,
                                                    box.h, (float *)(mask + 4));
    if (r != OPTICS_GFX_OK)
        return r;
    emit(c, box, CANVAS_PIPE_VECTOR, paint->blend, &pc, nullptr, im, off);
    return c->pass_error;
}
static optics_gfx_result save(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c,
                              const optics_gfx_recti *bounds, float opacity,
                              const optics_gfx_layer_clip *clip) {
    optics_gfx_canvas_push pc = {};
    pc.sdf.aa = opacity;
    if (bounds) {
        pc.kind = 1;
        pc.sdf.inv[0] = bounds->x;
        pc.sdf.inv[1] = bounds->y;
        pc.sdf.inv[2] = bounds->x + (float)bounds->w;
        pc.sdf.inv[3] = bounds->y + (float)bounds->h;
    }
    if (clip) {
        pc.sdf.box[0] = clip->rect.x + clip->rect.w / 2;
        pc.sdf.box[1] = clip->rect.y + clip->rect.h / 2;
        pc.sdf.box[2] = clip->rect.w / 2;
        pc.sdf.box[3] = clip->rect.h / 2;
        memcpy(pc.sdf.radii, &clip->radii, sizeof pc.sdf.radii);
        pc.sdf.curvature = clip->curvature;
    }
    emit(c, c->pass_scissor, NATIVE_SAVE, 0, &pc, nullptr, 0, 0);
    return c->pass_error;
}
static void restore(const optics_gfx_canvas_backend *self, optics_gfx_canvas *c) {
    emit(c, c->pass_scissor, NATIVE_RESTORE, 0, nullptr, nullptr, 0, 0);
}
const optics_gfx_canvas_backend *optics_gfx_canvas_backend_gpu(void) {
    static const optics_gfx_canvas_backend gpu = {.name = "native",
                                                  .canvas_init = init,
                                                  .canvas_destroy = destroy,
                                                  .begin_pass = begin,
                                                  .end_pass = end,
                                                  .save_layer = save,
                                                  .restore_layer = restore,
                                                  .fill_rect = fill_rect,
                                                  .submit = submit,
                                                  .submit_cover = cover};
    return &gpu;
}
