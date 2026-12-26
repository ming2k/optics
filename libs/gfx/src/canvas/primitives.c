/* Draw dispatch and resource retention for geometry, images and glyph runs. */
#include "../core/backend.h"
#include "backend.h"
#ifndef OPTICS_GFX_NATIVE
#include "../vulkan/image_internal.h"
#endif

#include <math.h>
#include <string.h>

static bool canvas_rect_is_pixel_aligned(const optics_gfx_canvas *c, optics_gfx_rect r) {
    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    optics_gfx_point tp0 = optics_gfx_mat3x2_transform_point(tx, (optics_gfx_point){r.x, r.y});
    optics_gfx_point tp1 =
        optics_gfx_mat3x2_transform_point(tx, (optics_gfx_point){r.x + r.w, r.y});
    optics_gfx_point tp2 =
        optics_gfx_mat3x2_transform_point(tx, (optics_gfx_point){r.x + r.w, r.y + r.h});
    optics_gfx_point tp3 =
        optics_gfx_mat3x2_transform_point(tx, (optics_gfx_point){r.x, r.y + r.h});
    bool axis_aligned = (fabsf(tp0.y - tp1.y) < 1e-4f && fabsf(tp1.x - tp2.x) < 1e-4f &&
                         fabsf(tp2.y - tp3.y) < 1e-4f && fabsf(tp3.x - tp0.x) < 1e-4f) ||
                        (fabsf(tp0.x - tp1.x) < 1e-4f && fabsf(tp1.y - tp2.y) < 1e-4f &&
                         fabsf(tp2.x - tp3.x) < 1e-4f && fabsf(tp3.y - tp0.y) < 1e-4f);
    if (!axis_aligned)
        return false;
    return fabsf(tp0.x - roundf(tp0.x)) < 1e-4f && fabsf(tp0.y - roundf(tp0.y)) < 1e-4f &&
           fabsf(tp2.x - roundf(tp2.x)) < 1e-4f && fabsf(tp2.y - roundf(tp2.y)) < 1e-4f;
}

/* Preserve the triangle stream for capture and replay. Only exact physical
 * edges can bypass the general transform and analytic coverage paths. */
static bool canvas_solid_rect(optics_gfx_canvas *c, optics_gfx_rect r, optics_gfx_color color,
                              optics_gfx_blend_mode blend) {
    if (!c->backend->fill_rect || c->record_depth)
        return false;
    const optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    if (tx.m[1] != 0 || tx.m[2] != 0)
        return false;
    float x = tx.m[0] * r.x + tx.m[4], y = tx.m[3] * r.y + tx.m[5];
    float right = tx.m[0] * (r.x + r.w) + tx.m[4], bottom = tx.m[3] * (r.y + r.h) + tx.m[5];
    if (!(x < right && y < bottom) || x != floorf(x) || y != floorf(y) || right != floorf(right) ||
        bottom != floorf(bottom))
        return false;
    const optics_gfx_recti clip = c->states[c->state_top].scissor;
    x = fmaxf(x, clip.x);
    y = fmaxf(y, clip.y);
    right = fminf(right, clip.x + (float)clip.w);
    bottom = fminf(bottom, clip.y + (float)clip.h);
    if (right <= x || bottom <= y)
        return true;
    const optics_gfx_recti box = {(int32_t)x, (int32_t)y, (uint32_t)(right - x),
                                  (uint32_t)(bottom - y)};
    return c->backend->fill_rect(c, box, color, blend);
}

static void canvas_fill_rect_internal(optics_gfx_canvas *c, optics_gfx_rect r,
                                      const canvas_paint *paint) {
    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    optics_gfx_color vc = paint->color;

    optics_gfx_point p0 = {r.x, r.y};
    optics_gfx_point p1 = {r.x + r.w, r.y};
    optics_gfx_point p2 = {r.x + r.w, r.y + r.h};
    optics_gfx_point p3 = {r.x, r.y + r.h};

    bool is_img = paint->kind == CANVAS_PAINT_IMAGE;
    if ((is_img || !canvas_rect_is_pixel_aligned(c, r)) && c->backend && c->backend->submit_cover) {
        optics_gfx_point quad_pts[4] = {
            optics_gfx_mat3x2_transform_point(tx, p0),
            optics_gfx_mat3x2_transform_point(tx, p1),
            optics_gfx_mat3x2_transform_point(tx, p2),
            optics_gfx_mat3x2_transform_point(tx, p3),
        };
        optics_gfx_canvas_contour con = {.start = 0, .count = 4, .closed = true};
        optics_gfx_recti sc = c->states[c->state_top].scissor;
        if (c->backend->submit_cover(c->backend, c, quad_pts, &con, 1, OPTICS_GFX_FILL_NON_ZERO,
                                     paint, sc) == OPTICS_GFX_OK)
            return;
        if (is_img)
            return;
    }

    optics_gfx_canvas_vertex v[6];
    push_vertex(&v[0], p0, tx, vc);
    push_vertex(&v[1], p1, tx, vc);
    push_vertex(&v[2], p2, tx, vc);
    push_vertex(&v[3], p0, tx, vc);
    push_vertex(&v[4], p2, tx, vc);
    push_vertex(&v[5], p3, tx, vc);
    submit_triangles(c, paint, v, 6);
}

/* Pack a normalised UV pair into the vertex `_pad` field as unorm16x2.
 * canvas_solid.vert expands it into v_uv for both image quads and glyphs. */
static uint32_t pack_uv(float u, float v) {
    uint32_t pu = (uint32_t)(fminf(fmaxf(u, 0.0f), 1.0f) * 65535.0f + 0.5f);
    uint32_t pv = (uint32_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 65535.0f + 0.5f);
    return pu | (pv << 16);
}

/* Reject image quads fully outside the active physical-pixel scissor before
 * retaining/tracking an imported dma-buf. This is more than a draw-call
 * optimisation: foreign-image tracking records queue-family ownership
 * transfers and acquire-fence waits, all of which are unnecessary when the
 * rasterizer cannot touch a pixel of the image. Non-finite geometry preserves
 * the old backend-validation path instead of being silently culled. */
static bool image_quad_intersects_scissor(const optics_gfx_canvas *c,
                                          const optics_gfx_canvas_vertex *v) {
    optics_gfx_recti scissor = c->states[c->state_top].scissor;
    if (scissor.w == 0 || scissor.h == 0)
        return false;
    float min_x = v[0].pos[0], max_x = v[0].pos[0];
    float min_y = v[0].pos[1], max_y = v[0].pos[1];
    for (uint32_t i = 0; i < 6; ++i) {
        float x = v[i].pos[0];
        float y = v[i].pos[1];
        if (!isfinite(x) || !isfinite(y))
            return true;
        min_x = fminf(min_x, x);
        max_x = fmaxf(max_x, x);
        min_y = fminf(min_y, y);
        max_y = fmaxf(max_y, y);
    }
    float right = (float)((int64_t)scissor.x + scissor.w);
    float bottom = (float)((int64_t)scissor.y + scissor.h);
    return max_x > (float)scissor.x && min_x < right && max_y > (float)scissor.y && min_y < bottom;
}

static void *frame_retain_image(void *resource) {
    return optics_gfx_image_retain(resource);
}

static void frame_release_image(void *resource) {
    optics_gfx_image_release(resource);
}

/* ADR-0089 1B-2B: a Canvas draw that samples an image produced inside this
 * plan (an UPLOAD node, an earlier Canvas target, an EFFECT output) must name
 * that producer. External images have no writer in this plan and need no edge:
 * their upload completed before the frame began (optics_gfx_surface_begin_frame
 * flushes the upload batch). A pass that exhausts the frame's access
 * budget fails closed; silently under-declaring is exactly the hidden
 * read this stage exists to remove. */
static bool canvas_plan_note_read(optics_gfx_canvas *c, optics_gfx_image *img) {
    if (!c || !img || !c->frame || !c->frame->surface || c->plan_node == UINT32_MAX)
        return true;
    optics_gfx_render_plan *plan = &c->frame->render_plan;
    if (c->plan_node >= plan->node_count)
        return true;
    const void *handle = optics_gfx_image_plan_handle(img);
    uint32_t producer = optics_gfx_render_plan_last_writer(plan, handle);
    if (producer == UINT32_MAX)
        return true;
    optics_gfx_render_node *node = &plan->nodes[c->plan_node];
    for (uint32_t i = 0; i < node->access_count; ++i) {
        const optics_gfx_render_access *existing = optics_gfx_render_plan_access(plan, node, i);
        if (existing->resource.kind == OPTICS_GFX_RENDER_RESOURCE_IMAGE &&
            existing->resource.handle == handle)
            return true;
    }
    const optics_gfx_render_access access = {
        .resource = {OPTICS_GFX_RENDER_RESOURCE_IMAGE, handle, 0},
        .mode = OPTICS_GFX_RENDER_ACCESS_READ,
        .region = {.full = true},
    };
    optics_gfx_result r =
        optics_gfx_render_plan_node_add_read(plan, c->plan_node, &access, producer);
    if (r != OPTICS_GFX_OK) {
        canvas_fail(c, r, "Canvas sampled an image the RenderPlan cannot order");
        return false;
    }
    return true;
}

bool canvas_track_foreign_image(optics_gfx_canvas *c, optics_gfx_image *img) {
    if (!c || !img)
        return false;
#ifndef OPTICS_GFX_NATIVE
    bool *foreign_owned = img->imported ? &img->foreign_owned : nullptr;
    if (!optics_gfx_frame_track_foreign_image(c->frame, img->image, img, frame_retain_image,
                                              frame_release_image, foreign_owned))
        return false;
#else
    if (img->device != c->device ||
        !optics_gfx_frame_track_resource(c->frame, img, frame_retain_image, frame_release_image))
        return false;
    for (size_t i = 0; i < c->frame->count; i++)
        if (c->frame->refs[i].object == img)
            c->frame->refs[i].image = img->bindless;
#endif
    return canvas_plan_note_read(c, img);
}

static void *frame_retain_sampler(void *resource) {
    return optics_gfx_sampler_retain(resource);
}

static void frame_release_sampler(void *resource) {
    optics_gfx_sampler_release(resource);
}

bool canvas_track_sampler(optics_gfx_canvas *c, optics_gfx_sampler *sampler) {
    if (!c || !sampler)
        return true;
    if (!c->frame)
        return true;
    return optics_gfx_frame_track_resource(c->frame, sampler, frame_retain_sampler,
                                           frame_release_sampler);
}

static void *frame_retain_display_list(void *resource) {
    return optics_gfx_display_list_retain(resource);
}

static void frame_release_display_list(void *resource) {
    optics_gfx_display_list_release(resource);
}

bool canvas_track_display_list(optics_gfx_canvas *c, const optics_gfx_display_list *list) {
    if (!c || !list)
        return true;
    if (!c->frame)
        return true;
    return optics_gfx_frame_track_resource(c->frame, (void *)list, frame_retain_display_list,
                                           frame_release_display_list);
}

void draw_image_with_sampler_handle(optics_gfx_canvas *c, optics_gfx_image *img,
                                    uint32_t image_handle, optics_gfx_sampler *sampler,
                                    optics_gfx_bindless_handle sh, optics_gfx_rect dst,
                                    optics_gfx_rect src, optics_gfx_color tint,
                                    optics_gfx_blend_mode blend, uint32_t kind, float clip_radius) {
    /* Image draws need a GPU-resident texture (img->bindless or image_handle): unsupported on
     * a headless CPU canvas. */
    if (!c->device || sh == OPTICS_GFX_BINDLESS_INVALID)
        return;
    /* ADR-0147: sampling a deferred pass output is legal only after the
     * producer has been materialized — and materializing requires a pass
     * boundary, which this draw, by definition, is not inside of. A host that
     * wants a blur composed by the canvas must therefore materialize it
     * before beginning the pass that draws it. Rejecting the draw keeps the
     * failure at the caller's line instead of presenting an unwritten image. */
#ifndef OPTICS_GFX_NATIVE
    if (img && c->frame && optics_gfx_plan_image_pending(&c->frame->plan, img)) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_STATE,
            "canvas sampled a deferred effect output inside a pass; call "
            "optics_gfx_frame_materialize_image before optics_gfx_canvas_begin (ADR-0147)");
        return;
    }
#endif
    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    optics_gfx_point p0 = {dst.x, dst.y};
    optics_gfx_point p1 = {dst.x + dst.w, dst.y};
    optics_gfx_point p2 = {dst.x + dst.w, dst.y + dst.h};
    optics_gfx_point p3 = {dst.x, dst.y + dst.h};

    /* UVs live on the vertices instead of being reconstructed from the
     * destination's screen-space AABB. That keeps sampling correct under
     * every affine canvas transform, including rotation and skew. The colour
     * carries a straight sRGB tint for plain images and coverage glyphs. */
    optics_gfx_canvas_vertex v[6];
    push_vertex(&v[0], p0, tx, tint);
    push_vertex(&v[1], p1, tx, tint);
    push_vertex(&v[2], p2, tx, tint);
    push_vertex(&v[3], p0, tx, tint);
    push_vertex(&v[4], p2, tx, tint);
    push_vertex(&v[5], p3, tx, tint);
    if (!image_quad_intersects_scissor(c, v))
        return;
    if (img && !canvas_track_foreign_image(c, img))
        return;
    if (sampler && !canvas_track_sampler(c, sampler))
        return;
    /* Bake unit-range sub-rect UVs directly into the vertex attributes so
     * consecutive draws of the same image/sampler share identical push
     * constants and coalesce into one batched vkCmdDraw. Out-of-unit UVs
     * (tiling/wrap) fall back to pc.image_src. */
    const bool unit_src = clip_radius == 0.0f && src.x >= 0.0f && src.y >= 0.0f && src.w >= 0.0f &&
                          src.h >= 0.0f && src.x + src.w <= 1.0f && src.y + src.h <= 1.0f;
    const float u0 = unit_src ? src.x : 0.0f;
    const float v0 = unit_src ? src.y : 0.0f;
    const float u1 = unit_src ? src.x + src.w : 1.0f;
    const float v1 = unit_src ? src.y + src.h : 1.0f;
    v[0]._pad = pack_uv(u0, v0);
    v[1]._pad = pack_uv(u1, v0);
    v[2]._pad = pack_uv(u1, v1);
    v[3]._pad = pack_uv(u0, v0);
    v[4]._pad = pack_uv(u1, v1);
    v[5]._pad = pack_uv(u0, v1);

    optics_gfx_canvas_push pc;
    build_push(c, nullptr, &pc);
    canvas_set_image_color(&pc, img, kind);
    pc.image_handle = img ? img->bindless : image_handle;
    pc.sampler_handle = sh;
    /* For a matching, pixel-aligned clip the quad bounds are exact.
     * Keep the all-zero unclipped push batchable across destinations. */
    if (clip_radius > 0.0f) {
        pc.grad_radius = clip_radius;
        pc.image_dst[0] = (v[0].pos[0] + v[2].pos[0]) * 0.5f;
        pc.image_dst[1] = (v[0].pos[1] + v[2].pos[1]) * 0.5f;
        pc.image_dst[2] = fabsf(v[2].pos[0] - v[0].pos[0]) * 0.5f;
        pc.image_dst[3] = fabsf(v[2].pos[1] - v[0].pos[1]) * 0.5f;
    }
    pc.image_src[0] = unit_src ? 0.0f : src.x;
    pc.image_src[1] = unit_src ? 0.0f : src.y;
    pc.image_src[2] = unit_src ? 1.0f : src.w;
    pc.image_src[3] = unit_src ? 1.0f : src.h;

    if (img)
        canvas_record_retain_image(c, img);
    canvas_record_retain_sampler(c, sampler);
    c->pending_blend = blend;
    canvas_emit(c, CANVAS_PIPE_IMAGE, &pc, v, 6);
}

/* ------------------------------------------------------------------ */
/*  SDF rounded rectangles / circles                                  */
/* ------------------------------------------------------------------ */

/* True when the transform's linear part is a similarity: equal-length,
 * orthogonal columns with a positive determinant (rotation x uniform scale).
 * The SDF path is exact for these — a rigid motion plus a uniform scale
 * preserves distances, so shape-space evaluation and screen-space evaluation
 * agree — and it also covers the historical axis-aligned case. Shear and
 * anisotropic scale are NOT similarities (distances distort), so those go
 * through the path-coverage route rather than an approximated field. */
static bool canvas_sdf_similarity(const optics_gfx_canvas *c) {
    optics_gfx_mat3x2 t = c->states[c->state_top].transform;
    float s0 = t.m[0] * t.m[0] + t.m[1] * t.m[1];
    float s1 = t.m[2] * t.m[2] + t.m[3] * t.m[3];
    float dot = t.m[0] * t.m[2] + t.m[1] * t.m[3];
    float det = t.m[0] * t.m[3] - t.m[2] * t.m[1];
    if (!(s0 > 0.0f) || det <= 0.0f)
        return false;
    return fabsf(s0 - s1) <= 1e-6f * s0 && fabsf(dot) <= 1e-6f * s0;
}

static void sdf_quad(optics_gfx_canvas_vertex v[6], float x0, float y0, float x1, float y1,
                     optics_gfx_color color) {
    const optics_gfx_canvas_vertex quad[6] = {
        {{x0, y0}, color, 0}, {{x1, y0}, color, 0}, {{x1, y1}, color, 0},
        {{x0, y0}, color, 0}, {{x1, y1}, color, 0}, {{x0, y1}, color, 0},
    };
    memcpy(v, quad, sizeof quad);
}

/* Strokes and outer shadows have zero coverage deep inside the caster.
 * Intersect that hole with the actual draw bounds: a shifted shadow can
 * overlap only part of the caster. Keep all four bands in one instance. */
static void emit_sdf_bounds(optics_gfx_canvas *c, const optics_gfx_canvas_push *pc,
                            optics_gfx_color color, optics_gfx_rect bounds) {
    optics_gfx_canvas_vertex v[24];
    const float x0 = bounds.x, y0 = bounds.y, x1 = x0 + bounds.w, y1 = y0 + bounds.h;
    const optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    c->pending_blend = OPTICS_GFX_BLEND_SRC_OVER;
    if ((pc->sdf.stroke_hw > 0.0f || pc->sdf.shadow[0] > 0.0f) && tx.m[1] == 0.0f &&
        tx.m[2] == 0.0f) {
        const float *r = pc->sdf.radii;
        const float radius = fmaxf(fmaxf(r[0], r[1]), fmaxf(r[2], r[3]));
        /* The diagonal of a circular corner meets the edge inset at
         * r * (1 - 1/sqrt(2)). L4 corners contain the circular arc.
         * Round the coefficient up and keep the stroke and AA guard. */
        const float inset = radius * 0.292894f + pc->sdf.stroke_hw + fmaxf(pc->sdf.aa, 1e-4f);
        const float *box = pc->sdf.box;
        const float hx = (box[2] - inset) * fabsf(tx.m[0]) - 1.0f;
        const float hy = (box[3] - inset) * fabsf(tx.m[3]) - 1.0f;
        const float left = fmaxf(x0, box[0] - hx), top = fmaxf(y0, box[1] - hy);
        const float right = fminf(x1, box[0] + hx), bottom = fminf(y1, box[1] + hy);
        if (left < right && top < bottom) {
            sdf_quad(&v[0], x0, y0, x1, top, color);
            sdf_quad(&v[6], x0, top, left, bottom, color);
            sdf_quad(&v[12], right, top, x1, bottom, color);
            sdf_quad(&v[18], x0, bottom, x1, y1, color);
            canvas_emit(c, CANVAS_PIPE_SDF, pc, v, 24);
            return;
        }
    }
    sdf_quad(v, x0, y0, x1, y1, color);
    canvas_emit(c, CANVAS_PIPE_SDF, pc, v, 6);
}

/* Draw a rounded rect / squircle (or, with stroke_hw > 0, its ring border)
 * through the SDF pipeline: resolution-independent analytic AA. The shape is
 * evaluated in its OWN space (translation away), with the fragment mapped back
 * through the inverse of the transform's linear part, so a rotated shape gets
 * an exact field instead of an axis-aligned stand-in. The mapping is exact for
 * any similarity, which is what `canvas_sdf_similarity` admits.
 *
 * `curvature` selects the corner-arc family (ADR-0118): 0 is a circular-corner
 * rounded rectangle, 1 is the L4 "G2 squircle", and the field blends between
 * them. Curvature rides `image_src[2]`, the inverse linear part rides the
 * otherwise-unused `grad_from`/`grad_to` slots and the shape-unit pixel size
 * rides `image_src[3]`, so adding the squircle variant and rotation support
 * costs no ABI change and no extra pipeline. */
static void draw_sdf_shape(optics_gfx_canvas *c, optics_gfx_rect r, optics_gfx_corner_radii radii,
                           float curvature, optics_gfx_color color, float stroke_hw) {
    if (!c || !c->recording || r.w <= 0.0f || r.h <= 0.0f)
        return;

    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    float det = tx.m[0] * tx.m[3] - tx.m[2] * tx.m[1];
    if (fabsf(det) < 1e-20f)
        return;

    /* Shape-space half extents and per-corner radii stay in canvas units: the
     * field is evaluated before the transform is applied. CSS/Skia proportional
     * normalisation ensures adjacent radii never exceed their shared edge. */
    float hx = r.w * 0.5f;
    float hy = r.h * 0.5f;
    optics_gfx_corner_radii cr = optics_gfx_corner_radii_normalize(radii, r.w, r.h);
    float hw = stroke_hw > 0.0f ? stroke_hw : 0.0f;
    float curv = curvature;
    if (!(curv > 0.0f))
        curv = 0.0f;
    if (curv > 1.0f)
        curv = 1.0f;

    optics_gfx_point center = {r.x + hx, r.y + hy};
    optics_gfx_point cs = optics_gfx_mat3x2_transform_point(tx, center);

    /* Screen-space AABB of the transformed corner box, plus the AA fringe and
     * (when stroking) the ring's outer half-width in screen pixels. */
    float s = sqrtf(tx.m[0] * tx.m[0] + tx.m[1] * tx.m[1]);
    float fringe = 1.5f + hw * s;
    float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
    for (int i = 0; i < 4; ++i) {
        optics_gfx_point corner = {center.x + ((i == 1 || i == 2) ? hx : -hx),
                                   center.y + ((i >= 2) ? hy : -hy)};
        optics_gfx_point sp = optics_gfx_mat3x2_transform_point(tx, corner);
        if (sp.x < minx)
            minx = sp.x;
        if (sp.x > maxx)
            maxx = sp.x;
        if (sp.y < miny)
            miny = sp.y;
        if (sp.y > maxy)
            maxy = sp.y;
    }

    optics_gfx_canvas_push pc;
    build_push(c, nullptr, &pc);
    pc.sdf.inv[0] = tx.m[3] / det;
    pc.sdf.inv[1] = -tx.m[2] / det;
    pc.sdf.inv[2] = -tx.m[1] / det;
    pc.sdf.inv[3] = tx.m[0] / det;
    pc.sdf.radii[0] = cr.tl;
    pc.sdf.radii[1] = cr.tr;
    pc.sdf.radii[2] = cr.br;
    pc.sdf.radii[3] = cr.bl;
    pc.sdf.box[0] = cs.x;
    pc.sdf.box[1] = cs.y;
    pc.sdf.box[2] = hx;
    pc.sdf.box[3] = hy;
    pc.sdf.stroke_hw = hw;
    pc.sdf.curvature = curv;
    pc.sdf.aa = s > 0.0f ? 1.0f / s : 1.0f;

    emit_sdf_bounds(c, &pc, color,
                    (optics_gfx_rect){minx - fringe, miny - fringe, maxx - minx + 2 * fringe,
                                      maxy - miny + 2 * fringe});
}

void optics_gfx_canvas_draw_rrect_shadow(optics_gfx_canvas *c,
                                         const optics_gfx_rrect_shadow_opts *opts) {
    if (!c || !c->recording || !opts)
        return;
    optics_gfx_rect r = opts->rect;
    if (!(r.w > 0.0f) || !(r.h > 0.0f) || !(opts->blur > 0.0f) || (opts->color >> 24) == 0)
        return;
    if (!isfinite(r.x) || !isfinite(r.y) || !isfinite(r.w) || !isfinite(r.h) ||
        !isfinite(opts->radii.tl) || !isfinite(opts->radii.tr) || !isfinite(opts->radii.br) ||
        !isfinite(opts->radii.bl) || !isfinite(opts->curvature) || !isfinite(opts->offset_x) ||
        !isfinite(opts->offset_y) || !isfinite(opts->blur) || !isfinite(opts->spread))
        return;

    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    float det = tx.m[0] * tx.m[3] - tx.m[2] * tx.m[1];
    if (fabsf(det) < 1e-20f)
        return;

    float hx = r.w * 0.5f;
    float hy = r.h * 0.5f;
    optics_gfx_corner_radii cr = optics_gfx_corner_radii_normalize(opts->radii, r.w, r.h);
    float curv = opts->curvature;
    if (!(curv > 0.0f))
        curv = 0.0f;
    if (curv > 1.0f)
        curv = 1.0f;

    optics_gfx_point center = {r.x + hx, r.y + hy};
    optics_gfx_point cs = optics_gfx_mat3x2_transform_point(tx, center);

    /* Quad covers the shifted, spread, and 3-sigma blurred shadow bounds. */
    float grow = (opts->spread > 0.0f ? opts->spread : 0.0f) + 1.5f * opts->blur;
    float sx = hx + grow;
    float sy = hy + grow;
    float ox = opts->offset_x;
    float oy = opts->offset_y;
    float s = sqrtf(tx.m[0] * tx.m[0] + tx.m[1] * tx.m[1]);
    float fringe = 1.5f;
    float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
    for (int i = 0; i < 4; ++i) {
        optics_gfx_point corner = {center.x + ox + ((i == 1 || i == 2) ? sx : -sx),
                                   center.y + oy + ((i >= 2) ? sy : -sy)};
        optics_gfx_point sp = optics_gfx_mat3x2_transform_point(tx, corner);
        if (sp.x < minx)
            minx = sp.x;
        if (sp.x > maxx)
            maxx = sp.x;
        if (sp.y < miny)
            miny = sp.y;
        if (sp.y > maxy)
            maxy = sp.y;
    }

    optics_gfx_canvas_push pc;
    build_push(c, nullptr, &pc);
    pc.sdf.inv[0] = tx.m[3] / det;
    pc.sdf.inv[1] = -tx.m[2] / det;
    pc.sdf.inv[2] = -tx.m[1] / det;
    pc.sdf.inv[3] = tx.m[0] / det;
    pc.sdf.shadow[0] = opts->blur;
    pc.sdf.shadow[1] = opts->spread;
    pc.sdf.shadow[2] = ox;
    pc.sdf.shadow[3] = oy;
    pc.sdf.radii[0] = cr.tl;
    pc.sdf.radii[1] = cr.tr;
    pc.sdf.radii[2] = cr.br;
    pc.sdf.radii[3] = cr.bl;
    pc.sdf.box[0] = cs.x;
    pc.sdf.box[1] = cs.y;
    pc.sdf.box[2] = hx;
    pc.sdf.box[3] = hy;
    pc.sdf.stroke_hw = 0.0f;
    pc.sdf.curvature = curv;
    pc.sdf.aa = s > 0.0f ? 1.0f / s : 1.0f;

    emit_sdf_bounds(c, &pc, opts->color,
                    (optics_gfx_rect){minx - fringe, miny - fringe, maxx - minx + 2 * fringe,
                                      maxy - miny + 2 * fringe});
}

/* Whole-image sub-rect: sample the entire texture across dst. */
static const optics_gfx_rect OPTICS_GFX_SRC_WHOLE = {0.0f, 0.0f, 1.0f, 1.0f};

/* ------------------------------------------------------------------ */
/*  Glyph runs (ADR-0010)                                             */
/* ------------------------------------------------------------------ */

void optics_gfx_canvas_draw_glyph_run(optics_gfx_canvas *c, const optics_gfx_glyph_run_desc *desc) {
    if (!c || !c->recording || !desc)
        return;
    if (desc->type != OPTICS_GFX_TYPE_GLYPH_RUN_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_GLYPH_RUN_DESC");
        return;
    }
    if (desc->quad_count == 0)
        return;
    if (!desc->quads) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "glyph run needs quads");
        return;
    }

    /* Two atlas sources (ADR-0019, extended by ADR-0112):
     *   - GPU:   `atlas` (optics_gfx_image, bindless). Requires a device.
     *   - Host:  `host_coverage` (R8 buffer). Device-less CPU canvas.
     * When a caller provides both (e.g. an icon mask cache or multi-backend
     * display list), the canvas backend chooses its native source rather than
     * rejecting the dual payload. */
    const bool host = (c->device == nullptr);

    /* Optional producer generation for a host coverage buffer
     * (optics_gfx_glyph_run_host_atlas_desc): recorded with each batch so replay
     * of a segment captured before an in-place atlas rearrange is refused
     * instead of sampling moved texels. Unknown extensions are ignored for
     * forward compatibility, matching the pass-desc pNext parser. */
    uint64_t host_atlas_gen = OPTICS_GFX_HOST_ATLAS_UNVERSIONED;
    const optics_gfx_glyph_run_host_atlas_desc *ext = desc->next;
    while (ext) {
        if (ext->type == OPTICS_GFX_TYPE_GLYPH_RUN_HOST_ATLAS_DESC) {
            host_atlas_gen = ext->generation;
            break;
        }
        ext = ext->next;
    }

    optics_gfx_bindless_handle sh = OPTICS_GFX_BINDLESS_INVALID;
    uint32_t atlas_w = 0, atlas_h = 0;

    if (host) {
        if (!desc->host_coverage || !desc->host_atlas_w || !desc->host_atlas_h) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "device-less canvas requires host_coverage in glyph run");
            return;
        }
        atlas_w = desc->host_atlas_w;
        atlas_h = desc->host_atlas_h;
        c->pending_host_atlas = desc->host_coverage;
        c->pending_host_atlas_w = atlas_w;
        c->pending_host_atlas_h = atlas_h;
        c->pending_host_atlas_gen = host_atlas_gen;
        if (host_atlas_gen != OPTICS_GFX_HOST_ATLAS_UNVERSIONED)
            canvas_host_atlas_gen_track(c, desc->host_coverage, host_atlas_gen);
    } else {
        /* GPU path needs a device + a bindless atlas image. */
        if (!desc->atlas) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "GPU canvas requires atlas image in glyph run");
            return;
        }
        /* Ownership: the atlas must live on the canvas's device, else the
         * batch would carry a bindless handle from a foreign heap. Void
         * entry point, so the failure surfaces through the pass's sticky
         * error (first error wins) as well as optics_gfx_get_last_error. */
        if (desc->atlas->device != c->device) {
            if (c->pass_error == OPTICS_GFX_OK)
                c->pass_error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "glyph run atlas belongs to a different device than the canvas");
            return;
        }
        sh = desc->sampler ? optics_gfx_sampler_bindless_handle(desc->sampler)
                           : optics_gfx_device_default_sampler_handle(c->device);
        if (sh == OPTICS_GFX_BINDLESS_INVALID ||
            desc->atlas->bindless == OPTICS_GFX_BINDLESS_INVALID)
            return;
        atlas_w = desc->atlas->width;
        atlas_h = desc->atlas->height;
        if (!canvas_track_foreign_image(c, desc->atlas))
            return;
        if (desc->sampler && !canvas_track_sampler(c, desc->sampler))
            return;
    }

    optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    float inv_w = 1.0f / (float)atlas_w;
    float inv_h = 1.0f / (float)atlas_h;

    optics_gfx_canvas_push pc;
    build_push(c, nullptr, &pc);
    if (!host) {
        pc.image_handle = desc->atlas->bindless;
        pc.sampler_handle = sh;
    }

    /* Chunked so a run of any length works within the scratch vertex
     * buffer; each chunk is still one draw. */
    const uint32_t max_quads = (c->scratch_verts_cap) / 6;
    for (uint32_t base = 0; base < desc->quad_count; base += max_quads) {
        uint32_t n = desc->quad_count - base;
        if (n > max_quads)
            n = max_quads;

        optics_gfx_canvas_vertex *verts = c->scratch_verts;
        uint32_t v_count = 0;
        for (uint32_t i = 0; i < n; ++i) {
            const optics_gfx_glyph_quad *q = &desc->quads[base + i];
            float u0 = (float)q->ax * inv_w, v0 = (float)q->ay * inv_h;
            float u1 = (float)(q->ax + q->aw) * inv_w;
            float v1 = (float)(q->ay + q->ah) * inv_h;

            optics_gfx_point p0 = {q->sx, q->sy};
            optics_gfx_point p1 = {q->sx + q->sw, q->sy};
            optics_gfx_point p2 = {q->sx + q->sw, q->sy + q->sh};
            optics_gfx_point p3 = {q->sx, q->sy + q->sh};

            push_vertex(&verts[v_count], p0, tx, q->color);
            push_vertex(&verts[v_count + 1], p1, tx, q->color);
            push_vertex(&verts[v_count + 2], p2, tx, q->color);
            push_vertex(&verts[v_count + 3], p0, tx, q->color);
            push_vertex(&verts[v_count + 4], p2, tx, q->color);
            push_vertex(&verts[v_count + 5], p3, tx, q->color);
            verts[v_count]._pad = pack_uv(u0, v0);
            verts[v_count + 1]._pad = pack_uv(u1, v0);
            verts[v_count + 2]._pad = pack_uv(u1, v1);
            verts[v_count + 3]._pad = pack_uv(u0, v0);
            verts[v_count + 4]._pad = pack_uv(u1, v1);
            verts[v_count + 5]._pad = pack_uv(u0, v1);
            v_count += 6;
        }

        /* Glyph quads likewise have fixed SRC_OVER semantics; the tint only
         * controls colour/coverage and carries no blend mode. */
        c->pending_blend = OPTICS_GFX_BLEND_SRC_OVER;
        canvas_emit(c, CANVAS_PIPE_GLYPH, &pc, verts, v_count);
    }

    if (!host) {
        canvas_record_retain_image(c, desc->atlas);
        canvas_record_retain_sampler(c, desc->sampler);
    }

    if (host) {
        /* Drop the borrow so a subsequent non-glyph draw never sees a stale
         * host atlas pointer. */
        c->pending_host_atlas = nullptr;
        c->pending_host_atlas_w = 0;
        c->pending_host_atlas_h = 0;
        c->pending_host_atlas_gen = OPTICS_GFX_HOST_ATLAS_UNVERSIONED;
    }
}

static inline optics_gfx_color canvas_scale_color_alpha(optics_gfx_color color, float alpha_scale) {
    if (alpha_scale >= 1.0f)
        return color;
    uint32_t a = (uint32_t)(((color >> 24) & 0xFFu) * alpha_scale + 0.5f);
    return a == 0u ? 0u : ((a << 24) | (color & 0x00FFFFFFu));
}

void optics_gfx_canvas_draw_geometry(optics_gfx_canvas *c,
                                     const optics_gfx_canvas_draw_geometry_opts *opts) {
    if (!c || !c->recording) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "draw requires an active Canvas pass");
        return;
    }
    if (!opts || !opts->geom) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "draw requires geometry");
        return;
    }
    const optics_gfx_geometry *geom = opts->geom;
    const optics_gfx_brush *brush = opts->brush;
    if (!isfinite(geom->stroke.width) || geom->stroke.width < 0.0f) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid stroke width");
        return;
    }

    if (!canvas_valid_geometry(geom) || (brush && !canvas_valid_brush(brush))) {
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid geometry or brush");
        return;
    }
    const optics_gfx_brush b = brush ? *brush : optics_gfx_brush_solid(0xff000000u);
    const float alpha_scale = b.opacity;
    const optics_gfx_color color = b.kind == OPTICS_GFX_BRUSH_SOLID
                                       ? canvas_scale_color_alpha(b.solid.color, alpha_scale)
                                       : 0xff000000u;
    if (geom->kind == OPTICS_GFX_GEOM_RECT && geom->stroke.width == 0 &&
        b.kind == OPTICS_GFX_BRUSH_SOLID && canvas_solid_rect(c, geom->rect.rect, color, b.blend))
        return;

    canvas_paint p = {.kind = CANVAS_PAINT_SOLID,
                      .color = color,
                      .blend = b.blend,
                      .stroke_width = geom->stroke.width,
                      .miter_limit = geom->stroke.miter_limit,
                      .cap = geom->stroke.cap,
                      .join = geom->stroke.join,
                      .fill_rule = OPTICS_GFX_FILL_NON_ZERO};

    if (b.kind == OPTICS_GFX_BRUSH_IMAGE_PATTERN) {
        if (!b.image.image) {
            canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "image brush requires an image");
            return;
        }
        if (!c->device) {
            canvas_fail(c, OPTICS_GFX_ERROR_UNSUPPORTED, "image draws require GPU canvas");
            return;
        }
        if (b.image.image->device != c->device ||
            (b.image.sampler && optics_gfx_sampler_owner(b.image.sampler) != c->device)) {
            canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "image/sampler device mismatch");
            return;
        }

        optics_gfx_rect src = b.image.src_rect;
        if (src.w == 0.0f && src.h == 0.0f)
            src = OPTICS_GFX_SRC_WHOLE;
        if (src.w <= 0.0f || src.h <= 0.0f) {
            canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid image source rectangle");
            return;
        }

        optics_gfx_rect uv_dst;
        switch (geom->kind) {
        case OPTICS_GFX_GEOM_RECT:
            uv_dst = geom->rect.rect;
            break;
        case OPTICS_GFX_GEOM_RRECT:
            uv_dst = geom->rrect.rect;
            break;
        case OPTICS_GFX_GEOM_CIRCLE:
            uv_dst = (optics_gfx_rect){geom->circle.cx - geom->circle.radius,
                                       geom->circle.cy - geom->circle.radius,
                                       geom->circle.radius * 2.0f, geom->circle.radius * 2.0f};
            break;
        default:
            uv_dst = (optics_gfx_rect){0.0f, 0.0f, (float)b.image.image->width,
                                       (float)b.image.image->height};
            break;
        }

        optics_gfx_bindless_handle sh = b.image.sampler
                                            ? optics_gfx_sampler_bindless_handle(b.image.sampler)
                                            : optics_gfx_device_default_sampler_handle(c->device);
        uint32_t tint_color = canvas_scale_color_alpha(b.image.tint, alpha_scale);

        bool clipped = b.image.clip_rect.w > 0.0f && b.image.clip_rect.h > 0.0f;
        /* A pixel-aligned circular-corner clip under uniform scale needs only
         * image sampling and analytic corner coverage, no vector binning.
         * SRC replacement cannot preserve the destination outside the arc. */
        if (geom->kind == OPTICS_GFX_GEOM_RECT && geom->stroke.width <= 0.0f &&
            canvas_rect_is_pixel_aligned(c, uv_dst)) {
            optics_gfx_rect clip = b.image.clip_rect;
            optics_gfx_corner_radii r = b.image.clip_radii;
            optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
            bool matching = clip.x == uv_dst.x && clip.y == uv_dst.y && clip.w == uv_dst.w &&
                            clip.h == uv_dst.h;
            bool simple = !b.image.opaque_only && b.blend == OPTICS_GFX_BLEND_SRC_OVER &&
                          b.image.clip_curvature == 0.0f && r.tl == r.tr && r.tl == r.br &&
                          r.tl == r.bl && tx.m[1] == 0.0f && tx.m[2] == 0.0f &&
                          fabsf(tx.m[0]) == fabsf(tx.m[3]);
            if (clipped && simple && !matching) {
                /* The clip defines coverage, while the original destination
                 * defines sampling. Rebase the same affine UV map onto the
                 * clip quad, including extrapolation beyond the destination.
                 * Never clamp here: addressing belongs to the sampler. */
                simple = uv_dst.w > 0 && uv_dst.h > 0 && r.tl > 0 &&
                         canvas_rect_is_pixel_aligned(c, clip);
                if (simple) {
                    float sx = src.w / uv_dst.w, sy = src.h / uv_dst.h;
                    optics_gfx_rect mapped = {src.x + (clip.x - uv_dst.x) * sx,
                                              src.y + (clip.y - uv_dst.y) * sy, clip.w * sx,
                                              clip.h * sy};
                    simple = isfinite(mapped.x) && isfinite(mapped.y) && isfinite(mapped.w) &&
                             isfinite(mapped.h) && mapped.w > 0 && mapped.h > 0;
                    if (simple) {
                        src = mapped;
                        uv_dst = clip;
                    }
                }
            }
            if (!clipped || simple) {
                float radius = clipped ? optics_gfx_corner_radii_normalize(r, clip.w, clip.h).tl *
                                             fabsf(tx.m[0])
                                       : 0.0f;
                draw_image_with_sampler_handle(c, b.image.image, b.image.image->bindless,
                                               b.image.sampler, sh, uv_dst, src, tint_color,
                                               b.image.opaque_only ? OPTICS_GFX_BLEND_SRC : b.blend,
                                               b.image.opaque_only ? 6u : 3u, radius);
                return;
            }
        }

        p.kind = CANVAS_PAINT_IMAGE;
        p.color = tint_color;
        p.gradient.image.image = b.image.image;
        p.gradient.image.sampler = b.image.sampler;
        p.gradient.image.dst_rect = uv_dst;
        p.gradient.image.src_rect = src;
        p.gradient.image.sampler_handle = sh;
        p.gradient.image.opaque_only = b.image.opaque_only;

        if (clipped && geom->stroke.width <= 0.0f &&
            (geom->kind == OPTICS_GFX_GEOM_RECT || geom->kind == OPTICS_GFX_GEOM_RRECT)) {
            optics_gfx_path_segment segs[24];
            optics_gfx_path path = {.segments = segs, .capacity = 24};
            optics_gfx_path_add_rrect(&path, b.image.clip_rect, b.image.clip_radii,
                                      b.image.clip_curvature);
            canvas_fill_path_internal(c, &path, &p);
            return;
        }
    } else if (b.kind == OPTICS_GFX_BRUSH_LINEAR_GRADIENT) {
        p.kind = CANVAS_PAINT_LINEAR_GRADIENT;
        p.gradient.linear.from = b.gradient.start;
        p.gradient.linear.to = b.gradient.end;
        p.gradient.linear.stops = b.gradient.stops;
        if (alpha_scale < 1.0f) {
            for (uint32_t i = 0; i < p.gradient.linear.stops.count && i < 8; ++i) {
                p.gradient.linear.stops.stops[i].color =
                    canvas_scale_color_alpha(p.gradient.linear.stops.stops[i].color, alpha_scale);
            }
        }
    } else if (b.kind == OPTICS_GFX_BRUSH_RADIAL_GRADIENT) {
        p.kind = CANVAS_PAINT_RADIAL_GRADIENT;
        p.gradient.radial.center = b.gradient.start;
        p.gradient.radial.radius = b.gradient.radius;
        p.gradient.radial.stops = b.gradient.stops;
        if (alpha_scale < 1.0f) {
            for (uint32_t i = 0; i < p.gradient.radial.stops.count && i < 8; ++i) {
                p.gradient.radial.stops.stops[i].color =
                    canvas_scale_color_alpha(p.gradient.radial.stops.stops[i].color, alpha_scale);
            }
        }
    }

    switch (geom->kind) {
    case OPTICS_GFX_GEOM_RECT:
        if (geom->stroke.width <= 0.0f) {
            canvas_fill_rect_internal(c, geom->rect.rect, &p);
        } else {
            optics_gfx_path_segment segs[5];
            optics_gfx_path path = {.segments = segs, .capacity = 5};
            optics_gfx_path_add_rect(&path, geom->rect.rect);
            canvas_stroke_path_internal(c, &path, &p);
        }
        break;
    case OPTICS_GFX_GEOM_RRECT: {
        optics_gfx_rect r = geom->rrect.rect;
        /* Every rounded rectangle and continuous-curvature squircle (uniform or
         * per-corner) has an exact distance field (`optics_gfx_sdf_rrect`,
         * ADR-0118 / ADR-0175), so solid SRC_OVER draws under similarity
         * transforms evaluate analytically without flattening or tessellation. */
        if (p.kind == CANVAS_PAINT_SOLID && p.blend == OPTICS_GFX_BLEND_SRC_OVER &&
            canvas_sdf_similarity(c)) {
            draw_sdf_shape(c, r, geom->rrect.radii, geom->rrect.curvature, p.color,
                           geom->stroke.width * 0.5f);
            return;
        }
        optics_gfx_path_segment segs[24];
        optics_gfx_path path = {.segments = segs, .capacity = 24};
        optics_gfx_path_add_rrect(&path, r, geom->rrect.radii, geom->rrect.curvature);
        if (geom->stroke.width <= 0.0f) {
            canvas_fill_path_internal(c, &path, &p);
        } else {
            canvas_stroke_path_internal(c, &path, &p);
        }
        break;
    }
    case OPTICS_GFX_GEOM_CIRCLE: {
        float cx = geom->circle.cx;
        float cy = geom->circle.cy;
        float rad = geom->circle.radius;
        optics_gfx_rect r = {cx - rad, cy - rad, rad * 2.0f, rad * 2.0f};
        if (p.kind == CANVAS_PAINT_SOLID && p.blend == OPTICS_GFX_BLEND_SRC_OVER &&
            canvas_sdf_similarity(c)) {
            draw_sdf_shape(c, r, optics_gfx_corner_radii_uniform(rad), 0.0f, p.color,
                           geom->stroke.width * 0.5f);
            return;
        }
        optics_gfx_path_segment segs[16];
        optics_gfx_path path = {.segments = segs, .capacity = 16};
        optics_gfx_path_add_circle(&path, cx, cy, rad);
        if (geom->stroke.width <= 0.0f) {
            canvas_fill_path_internal(c, &path, &p);
        } else {
            canvas_stroke_path_internal(c, &path, &p);
        }
        break;
    }
    case OPTICS_GFX_GEOM_LINE: {
        if (geom->stroke.width <= 0.0f) {
            canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "line requires positive stroke width");
            return;
        }
        optics_gfx_path_segment segs[3];
        optics_gfx_path path = {.segments = segs, .capacity = 3};
        optics_gfx_path_move_to(&path, geom->line.x0, geom->line.y0);
        optics_gfx_path_line_to(&path, geom->line.x1, geom->line.y1);
        p.stroke_width = geom->stroke.width;
        canvas_stroke_path_internal(c, &path, &p);
        break;
    }
    case OPTICS_GFX_GEOM_PATH:
        if (!geom->path.path) {
            canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "path geometry requires a path");
            return;
        }
        p.fill_rule = geom->path.fill_rule;
        if (geom->stroke.width <= 0.0f) {
            canvas_fill_path_internal(c, geom->path.path, &p);
        } else {
            canvas_stroke_path_internal(c, geom->path.path, &p);
        }
        break;
    default:
        canvas_fail(c, OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown geometry kind");
        break;
    }
}
