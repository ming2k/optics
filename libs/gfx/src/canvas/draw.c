#include "backend.h"
#ifdef OPTICS_GFX_NATIVE
#include "../native/state.h"
#else
#include "../vulkan/image_internal.h"
#endif
#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Draw helpers                                                      */
/* ------------------------------------------------------------------ */

void push_vertex(optics_gfx_canvas_vertex *v, optics_gfx_point p, optics_gfx_mat3x2 tx,
                 optics_gfx_color c) {
    optics_gfx_point t = optics_gfx_mat3x2_transform_point(tx, p);
    v->pos[0] = t.x;
    v->pos[1] = t.y;
    v->color = c;
    v->_pad = 0;
}

/* A quad and an image-pattern path sample the same image representation.
 * Handles without image metadata refer to already-linear layer textures. */
void canvas_set_image_color(optics_gfx_canvas_push *out, const optics_gfx_image *img,
                            uint32_t kind) {
    out->kind = kind;
#ifndef OPTICS_GFX_NATIVE
    out->color_params_address = img && img->color ? img->color->color_params_address : 0;
    out->chroma_handle = 0;
    if (!img)
        return;

    if (img->ycbcr != OPTICS_GFX_YCBCR_NONE) {
        out->chroma_handle = img->bindless_chroma;
        out->kind |= OPTICS_GFX_CANVAS_PUSH_YCBCR;
        if (img->ycbcr == OPTICS_GFX_YCBCR_BT601)
            out->kind |= OPTICS_GFX_CANVAS_PUSH_YCBCR_BT601;
        if (img->ycbcr == OPTICS_GFX_YCBCR_BT2020)
            out->kind |= OPTICS_GFX_CANVAS_PUSH_YCBCR_BT2020;
        if (img->ycbcr_full_range)
            out->kind |= OPTICS_GFX_CANVAS_PUSH_YCBCR_FULL;
        if (img->format == OPTICS_GFX_FORMAT_P010)
            out->kind |= OPTICS_GFX_CANVAS_PUSH_YCBCR_P010;
    }

    /* Untagged video and RGB UNORM yield encoded RGB. Hardware sRGB views,
     * linear float images and coverage masks (kind 4) need no conversion. */
    if (out->color_params_address)
        out->kind |= OPTICS_GFX_CANVAS_PUSH_HAS_COLOR_PARAMS;
    else if (kind != 4u &&
             (img->ycbcr != OPTICS_GFX_YCBCR_NONE || img->format == OPTICS_GFX_FORMAT_RGBA8_UNORM ||
              img->format == OPTICS_GFX_FORMAT_BGRA8_UNORM ||
              img->format == OPTICS_GFX_FORMAT_RGB10A2_UNORM))
        out->kind |= OPTICS_GFX_CANVAS_PUSH_DECODE_SRGB;
#else
    (void)img;
#endif
}

/* Fill an optics_gfx_canvas_push from the active paint. For solid paints
 * the gradient fields are zeroed (the solid shader ignores them).
 * For gradients, copies endpoint + stops, converting the parameters
 * into framebuffer pixel space with the current transform — the
 * shaders evaluate gradients per fragment in pixel space, matching
 * the SDF path's draw_sdf_rrect handling. */
void build_push(optics_gfx_canvas *c, const canvas_paint *paint, optics_gfx_canvas_push *out) {
    *out = (optics_gfx_canvas_push){
        .inv_window_size = {2.0f / (float)c->fb_width, 2.0f / (float)c->fb_height},
        .kind = (uint32_t)(paint ? paint->kind : CANVAS_PAINT_SOLID),
    };
    if (!paint)
        return;

    const optics_gfx_gradient_stops *stops = nullptr;
    optics_gfx_point from = {0, 0};
    optics_gfx_point to = {0, 0};
    float radius = 0.0f;
    const optics_gfx_mat3x2 tx = c->states[c->state_top].transform;
    const float pixel_scale = optics_gfx_canvas_mat3x2_pixel_scale(tx);
    switch (paint->kind) {
    case CANVAS_PAINT_SOLID:
        return;
    case CANVAS_PAINT_LINEAR_GRADIENT:
        from = optics_gfx_mat3x2_transform_point(tx, paint->gradient.linear.from);
        to = optics_gfx_mat3x2_transform_point(tx, paint->gradient.linear.to);
        stops = &paint->gradient.linear.stops;
        break;
    case CANVAS_PAINT_RADIAL_GRADIENT:
        from = optics_gfx_mat3x2_transform_point(tx, paint->gradient.radial.center);
        radius = paint->gradient.radial.radius * pixel_scale;
        stops = &paint->gradient.radial.stops;
        break;
    case CANVAS_PAINT_IMAGE: {
        optics_gfx_image *img = paint->gradient.image.image;
        optics_gfx_rect dst = paint->gradient.image.dst_rect;
        optics_gfx_rect src = paint->gradient.image.src_rect;
        canvas_set_image_color(out, img, paint->gradient.image.opaque_only ? 6u : 3u);
        out->vector.image_handle = img ? img->bindless : paint->gradient.image.image_handle;
        out->vector.sampler_handle = paint->gradient.image.sampler_handle;

        float det = tx.m[0] * tx.m[3] - tx.m[2] * tx.m[1];
        if (fabsf(det) > 1e-20f && dst.w > 0.0f && dst.h > 0.0f) {
            float inv_det = 1.0f / det;
            float im0 = tx.m[3] * inv_det;
            float im1 = -tx.m[1] * inv_det;
            float im2 = -tx.m[2] * inv_det;
            float im3 = tx.m[0] * inv_det;
            float im4 = -(im0 * tx.m[4] + im2 * tx.m[5]);
            float im5 = -(im1 * tx.m[4] + im3 * tx.m[5]);
            float sx_w = src.w / dst.w;
            float sy_h = src.h / dst.h;
            out->vector.uv_row0[0] = sx_w * im0;
            out->vector.uv_row0[1] = sx_w * im2;
            out->vector.uv_row1[0] = sy_h * im1;
            out->vector.uv_row1[1] = sy_h * im3;
            out->vector.uv_off[0] = src.x + (im4 - dst.x) * sx_w;
            out->vector.uv_off[1] = src.y + (im5 - dst.y) * sy_h;
        }
        return;
    }
    }

    out->num_stops = stops ? stops->count : 0u;
    if (out->num_stops > OPTICS_GFX_GRADIENT_MAX_STOPS)
        out->num_stops = OPTICS_GFX_GRADIENT_MAX_STOPS;
    out->grad_from[0] = from.x;
    out->grad_from[1] = from.y;
    out->grad_to[0] = to.x;
    out->grad_to[1] = to.y;
    out->grad_radius = radius;
    if (stops) {
        for (uint32_t i = 0; i < out->num_stops; ++i) {
            out->stops[i].t = stops->stops[i].t;
            out->stops[i].color = stops->stops[i].color;
        }
    }
}

/* Front end for a triangle batch: assemble the backend-neutral push block
 * from the paint and hand the batch to the active backend, which owns vertex
 * transport and the draw itself. The paint's blend mode is forwarded to
 * c->pending_blend so the GPU backend can key into the per-blend pipeline
 * cache; paint == nullptr keeps the current blend (used by the stencil write
 * pass, which ignores blend entirely). */
void submit_triangles_id(optics_gfx_canvas *c, const canvas_paint *paint, canvas_pipe_id id,
                         const optics_gfx_canvas_vertex *verts, uint32_t vertex_count) {
    if (!c->recording || vertex_count == 0)
        return;
    if (paint)
        c->pending_blend = paint->blend;
    optics_gfx_canvas_push pc;
    build_push(c, paint, &pc);
    canvas_emit(c, id, &pc, verts, vertex_count);
}

void submit_triangles(optics_gfx_canvas *c, const canvas_paint *paint,
                      const optics_gfx_canvas_vertex *verts, uint32_t vertex_count) {
    canvas_paint_kind kind = paint ? paint->kind : CANVAS_PAINT_SOLID;
    canvas_pipe_id id = CANVAS_PIPE_SOLID;
    if (kind == CANVAS_PAINT_LINEAR_GRADIENT || kind == CANVAS_PAINT_RADIAL_GRADIENT)
        id = CANVAS_PIPE_GRADIENT;
    submit_triangles_id(c, paint, id, verts, vertex_count);
}
