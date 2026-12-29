/* Encode one local draw list for a live node or a frozen ghost. */
#include "../internal.h"
#include "../style/style.h"
#include "icon_mask.h"
#include "icon_registry.h"
#include "paint_bounds.h"
#include "replay.h"
#include <math.h>

/* Snap a logical rect to the device-pixel grid so sharp edges (1 px
 * borders, glyph bitmaps) map cleanly to physical pixels.  Keeps the
 * right/bottom edge invariant so adjacent widgets don't drift apart. */
static optics_gfx_rect snap_rect(optics_gfx_rect r, float scale) {
    /* Snapping moves the leading edge to the device grid and preserves the
     * trailing edge. For an extent smaller than one device pixel the leading
     * edge can round past the trailing edge, which would turn a legitimate
     * sub-pixel sliver into a negative width. gfx rejects the whole command
     * stream on a negative rect, so the snapped extent must be clamped: a
     * command with zero area simply draws nothing. */
    if (scale <= 0.0f || scale == 1.0f) {
        float x = roundf(r.x);
        float y = roundf(r.y);
        return (optics_gfx_rect){x, y, fmaxf(0.0f, r.w + r.x - x), fmaxf(0.0f, r.h + r.y - y)};
    }
    float inv = 1.0f / scale;
    float x = roundf(r.x * scale) * inv;
    float y = roundf(r.y * scale) * inv;
    return (optics_gfx_rect){x, y, fmaxf(0.0f, r.w + r.x - x), fmaxf(0.0f, r.h + r.y - y)};
}

static inline bool rect_overlaps(optics_gfx_rect a, optics_gfx_rect b) {
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}

optics_gfx_result optics_ui__compile_commands(optics_ui *ui, optics_gfx_encoder *enc,
                                              const optics_ui_replay_batch *batch) {
    const optics_gfx_rect box = batch->box;
    const optics_ui_draw_cmd *cmds = batch->cmds;
    const uint32_t cmd_count = batch->count;
    const float alpha = batch->alpha;
    float scale = ui->scale > 0.0f ? ui->scale : 1.0f;
    optics_gfx_rect command_clip = batch->clip;
    optics_gfx_rect command_clip_stack[16];
    uint32_t command_clip_depth = 0;

    for (uint32_t i = 0; i < cmd_count; i++) {
        size_t arena_mark = ui->arena.used;
        const optics_ui_draw_cmd *c = &cmds[i];
        optics_gfx_rect r = optics_ui__cmd_rel_rect(box, c);
        r = snap_rect(r, scale);

        bool is_clip_cmd =
            (c->kind == OPTICS_UI_DRAW_CLIP_PUSH || c->kind == OPTICS_UI_DRAW_CLIP_POP);
        optics_gfx_rect overlap_r =
            (c->kind == OPTICS_UI_DRAW_SHADOW) ? optics_ui__cmd_paint_extent(box, c) : r;
        if (!is_clip_cmd && !rect_overlaps(overlap_r, command_clip))
            continue;

        optics_gfx_corner_radii cr_init = c->corner_radii;
        bool uniform_circle = cr_init.tl == cr_init.tr && cr_init.tr == cr_init.br &&
                              cr_init.br == cr_init.bl && cr_init.tl > 0.5f &&
                              cr_init.tl >= fminf(r.w, r.h) * 0.5f - 0.001f;
        if (uniform_circle && c->rel.w > 0.0f && c->rel.h > 0.0f &&
            fabsf(c->rel.w - c->rel.h) < 0.5f) {
            float side = fminf(r.w, r.h);
            r.x += (r.w - side) * 0.5f;
            r.y += (r.h - side) * 0.5f;
            r.w = side;
            r.h = side;
        }

        optics_ui_draw_cmd faded;
        if (alpha < 1.0f) {
            faded = *c;
            faded.color = optics_ui__opacity_color(faded.color, alpha);
            faded.outline_color = optics_ui__opacity_color(faded.outline_color, alpha);
            faded.shadow.color = optics_ui__opacity_color(faded.shadow.color, alpha);
            c = &faded;
        }

        switch (c->kind) {
        case OPTICS_UI_DRAW_SHADOW: {
            if (!(c->shadow.blur > 0.0f) || (c->shadow.color >> 24) == 0)
                break;
            /* Single-pass analytic outer-only Gaussian drop shadow: strictly
             * transparent inside `r`, zero offscreen passes, GPU/CPU parity,
             * and respects per-corner radii and squircle curvature. */
            optics_gfx_encoder_draw_rrect_shadow(enc, &(optics_gfx_rrect_shadow_opts){
                                                          .rect = r,
                                                          .radii = c->corner_radii,
                                                          .curvature = c->corner_curvature,
                                                          .offset_x = c->shadow.offset_x,
                                                          .offset_y = c->shadow.offset_y,
                                                          .blur = c->shadow.blur,
                                                          .spread = c->shadow.spread,
                                                          .color = c->shadow.color,
                                                      });
            break;
        }
        case OPTICS_UI_DRAW_RECT:
        case OPTICS_UI_DRAW_BORDER: {
            if (c->kind == OPTICS_UI_DRAW_BORDER && (c->width <= 0.0f || (c->color >> 24) == 0))
                break;
            if (c->kind == OPTICS_UI_DRAW_BORDER && c->border_edges != 0 &&
                (c->border_edges & OPTICS_UI_EDGE_ALL) != OPTICS_UI_EDGE_ALL) {
                float bw = c->width;
                optics_gfx_brush b = optics_gfx_brush_solid(c->color);
                if (c->border_edges & OPTICS_UI_EDGE_TOP) {
                    optics_gfx_geometry g =
                        optics_gfx_geom_rect((optics_gfx_rect){r.x, r.y, r.w, bw});
                    optics_gfx_encoder_draw_geometry(
                        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
                }
                if (c->border_edges & OPTICS_UI_EDGE_BOTTOM) {
                    optics_gfx_geometry g =
                        optics_gfx_geom_rect((optics_gfx_rect){r.x, r.y + r.h - bw, r.w, bw});
                    optics_gfx_encoder_draw_geometry(
                        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
                }
                if (c->border_edges & OPTICS_UI_EDGE_LEFT) {
                    optics_gfx_geometry g =
                        optics_gfx_geom_rect((optics_gfx_rect){r.x, r.y, bw, r.h});
                    optics_gfx_encoder_draw_geometry(
                        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
                }
                if (c->border_edges & OPTICS_UI_EDGE_RIGHT) {
                    optics_gfx_geometry g =
                        optics_gfx_geom_rect((optics_gfx_rect){r.x + r.w - bw, r.y, bw, r.h});
                    optics_gfx_encoder_draw_geometry(
                        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
                }
                break;
            }
            optics_gfx_corner_radii cr = c->corner_radii;
            bool has_radius = cr.tl > 0.0f || cr.tr > 0.0f || cr.br > 0.0f || cr.bl > 0.0f;
            optics_gfx_geometry g = has_radius ? optics_gfx_geom_rrect(r, cr, c->corner_curvature)
                                               : optics_gfx_geom_rect(r);
            if (c->kind == OPTICS_UI_DRAW_BORDER)
                g.stroke.width = c->width;
            optics_gfx_brush b = optics_gfx_brush_solid(c->color);
            optics_gfx_encoder_draw_geometry(
                enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
            break;
        }
        case OPTICS_UI_DRAW_IMAGE: {
            if (c->image) {
                optics_gfx_rect dst = r;
                optics_gfx_rect src = {0.0f, 0.0f, 0.0f, 0.0f};
                if (c->image_fit != OPTICS_UI_IMAGE_FILL && r.w > 0.0f && r.h > 0.0f) {
                    const float iw = (float)optics_gfx_image_width(c->image);
                    const float ih = (float)optics_gfx_image_height(c->image);
                    if (iw > 0.0f && ih > 0.0f) {
                        const float img_aspect = iw / ih;
                        const float box_aspect = r.w / r.h;
                        if (c->image_fit == OPTICS_UI_IMAGE_CONTAIN) {
                            if (img_aspect > box_aspect) {
                                dst.w = r.w;
                                dst.h = r.w / img_aspect;
                                dst.y = r.y + (r.h - dst.h) * 0.5f;
                            } else {
                                dst.h = r.h;
                                dst.w = r.h * img_aspect;
                                dst.x = r.x + (r.w - dst.w) * 0.5f;
                            }
                        } else if (c->image_fit == OPTICS_UI_IMAGE_COVER) {
                            if (img_aspect > box_aspect) {
                                const float du = box_aspect / img_aspect;
                                src = (optics_gfx_rect){(1.0f - du) * 0.5f, 0.0f, du, 1.0f};
                            } else {
                                const float dv = img_aspect / box_aspect;
                                src = (optics_gfx_rect){0.0f, (1.0f - dv) * 0.5f, 1.0f, dv};
                            }
                        }
                    }
                }
                const bool rounded = c->corner_radii.tl > 0.0f || c->corner_radii.tr > 0.0f ||
                                     c->corner_radii.br > 0.0f || c->corner_radii.bl > 0.0f;
                optics_gfx_geometry g =
                    rounded ? optics_gfx_geom_rrect(dst, c->corner_radii, c->corner_curvature)
                            : optics_gfx_geom_rect(dst);
                optics_gfx_brush b = (optics_gfx_brush){
                    .kind = OPTICS_GFX_BRUSH_IMAGE_PATTERN,
                    .image = {.image = c->image, .src_rect = src, .tint = c->color},
                    .opacity = 1.0f,
                };
                if (c->outline_width > 0.0f && c->outline_color != 0) {
                    float edge = c->outline_width;
                    optics_gfx_geometry underlay = optics_gfx_geom_rect((optics_gfx_rect){
                        dst.x - edge, dst.y - edge, dst.w + edge * 2.0f, dst.h + edge * 2.0f});
                    optics_gfx_brush outline = b;
                    outline.image.tint = c->outline_color;
                    optics_gfx_encoder_draw_geometry(
                        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &underlay,
                                                                      .brush = &outline});
                }
                optics_gfx_encoder_draw_geometry(
                    enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
            }
            break;
        }
        case OPTICS_UI_DRAW_ICON: {
            if (c->icon_id == OPTICS_UI_ICON_NONE)
                break;
            const optics_ui_icon_desc *desc = optics_ui__icon_desc(ui, c->icon_id);
            if (!desc || !desc->cmds || desc->count == 0)
                break;

            optics_ui__icon_run_span spans[OPTICS_UI_ICON_MAX_RUNS];
            uint32_t span_count = optics_ui__icon_run_spans(desc, spans, OPTICS_UI_ICON_MAX_RUNS);
            if (span_count == 0)
                break;

            /* Device-space geometry. A mask is baked at one texel per device
             * pixel and blitted 1:1, so both the box edge and the origin must
             * be whole device pixels — a fractional origin would resample the
             * mask and blur exactly what it exists to keep crisp. The origin is
             * therefore snapped in *device* space: at scale 1.25/1.5 rounding a
             * logical coordinate lands between device pixels. */
            float dev_scale = scale > 0.0f ? scale : 1.0f;
            float icon_dim = c->rel.w > 0.0f ? c->rel.w : r.w;
            float dev_px_f = roundf(icon_dim * dev_scale);
            if (dev_px_f < 1.0f)
                dev_px_f = 1.0f;
            uint32_t dev_px = (uint32_t)dev_px_f;
            float dev_origin_x = floorf(r.x * dev_scale + 0.5f);
            float dev_origin_y = floorf(r.y * dev_scale + 0.5f);

            /* Stroke width in device pixels. Skins derive it as 2*(size/24);
             * scaling here keeps HiDPI honest instead of baking a line thinner
             * than the widget asked for. */
            float stroke_logical = c->width > 0.0f ? c->width : 2.0f * (icon_dim / 24.0f);
            float stroke_dev = stroke_logical * dev_scale;
            bool has_outline = c->outline_width > 0.0f && (c->outline_color >> 24) != 0;
            float outline_dev = has_outline ? c->outline_width * dev_scale : 0.0f;

            /* Coverage-mask path. Every layer of every run must bake, or none
             * does: a partially masked icon would mix two rasterisations inside
             * one glyph. Cache the acquired masks for the common small-span
             * case so the emission loop does not hash-probe each run twice. */
            enum : uint32_t { ICON_MASK_STACK_CAP = 16 };
            optics_ui__icon_mask *body_masks[ICON_MASK_STACK_CAP];
            optics_ui__icon_mask *outline_masks[ICON_MASK_STACK_CAP];
            bool all_masks = true;
            for (uint32_t run = 0; run < span_count && all_masks; ++run) {
                optics_ui__icon_mask *bm = optics_ui__icon_mask_acquire(
                    ui, c->icon_id, dev_px, stroke_dev, 0.0f, run, OPTICS_UI_ICON_MASK_BODY);
                if (!bm) {
                    all_masks = false;
                } else {
                    if (run < ICON_MASK_STACK_CAP)
                        body_masks[run] = bm;
                    if (has_outline) {
                        optics_ui__icon_mask *om = optics_ui__icon_mask_acquire(
                            ui, c->icon_id, dev_px, stroke_dev, outline_dev, run,
                            OPTICS_UI_ICON_MASK_OUTLINE);
                        if (!om)
                            all_masks = false;
                        else if (run < ICON_MASK_STACK_CAP)
                            outline_masks[run] = om;
                    }
                }
            }

            if (all_masks) {
                optics_gfx_sampler *sampler = optics_ui__icon_mask_sampler(ui);
                for (uint32_t run = 0; run < span_count; ++run) {
                    optics_gfx_color body_tint = optics_ui__opacity_color(
                        optics_ui__icon_run_color(spans[run].color, c->color), alpha);
                    optics_gfx_color outline_tint =
                        optics_ui__opacity_color(c->outline_color, alpha);
                    /* Outline first, body over it — the outline is painted
                     * beneath the body, exactly like the vector path. */
                    for (int pass = 0; pass < 2; ++pass) {
                        bool outline_pass = pass == 0;
                        if (outline_pass && !has_outline)
                            continue;
                        optics_ui__icon_mask *m =
                            run < ICON_MASK_STACK_CAP
                                ? (outline_pass ? outline_masks[run] : body_masks[run])
                                : optics_ui__icon_mask_acquire(
                                      ui, c->icon_id, dev_px, stroke_dev,
                                      outline_pass ? outline_dev : 0.0f, run,
                                      outline_pass ? OPTICS_UI_ICON_MASK_OUTLINE
                                                   : OPTICS_UI_ICON_MASK_BODY);
                        if (!m)
                            continue;
                        optics_gfx_glyph_quad quad = {
                            .sx = (dev_origin_x - (float)m->halo) / dev_scale,
                            .sy = (dev_origin_y - (float)m->halo) / dev_scale,
                            .sw = (float)m->w / dev_scale,
                            .sh = (float)m->h / dev_scale,
                            .ax = 0,
                            .ay = 0,
                            .aw = (uint16_t)m->w,
                            .ah = (uint16_t)m->h,
                            .color = outline_pass ? outline_tint : body_tint,
                        };
                        optics_gfx_glyph_run_desc gd = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
                        gd.atlas = m->image;
                        gd.host_coverage = m->host;
                        gd.host_atlas_w = m->host ? m->w : 0;
                        gd.host_atlas_h = m->host ? m->h : 0;
                        gd.sampler = sampler;
                        gd.quads = &quad;
                        gd.quad_count = 1;
                        optics_gfx_encoder_draw_glyph_run(enc, &gd);
                    }
                }
                break;
            }

            /* Vector fallback: reached only when a bake is impossible. It must
             * render the icon *exactly as described* — per-run colour, per-run
             * fill/stroke, and the outline underlay — because a fallback that
             * collapses the stream to one paint silently discards every colour
             * an SVG declares. */
            float ox = dev_origin_x / dev_scale;
            float oy = dev_origin_y / dev_scale;
            float s = icon_dim / 24.0f;

            for (uint32_t run = 0; run < span_count; ++run) {
                optics_gfx_path *p = nullptr;
                if (optics_gfx_path_create(&p, &ui->arena) != OPTICS_GFX_OK)
                    return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                optics_ui__emit_run_path(p, desc->cmds, spans[run].first_cmd, spans[run].count, s,
                                         ox, oy);

                optics_gfx_geometry g = {.kind = OPTICS_GFX_GEOM_PATH, .path = {.path = p}};
                if (!spans[run].fill) {
                    g.stroke.width = stroke_logical;
                    g.stroke.cap = OPTICS_GFX_CAP_ROUND;
                    g.stroke.join = OPTICS_GFX_JOIN_ROUND;
                }
                optics_gfx_color body = optics_ui__opacity_color(
                    optics_ui__icon_run_color(spans[run].color, c->color), alpha);
                if (has_outline) {
                    optics_gfx_geometry outline = g;
                    outline.stroke.width = g.stroke.width + c->outline_width * 2.0f;
                    optics_gfx_brush ob =
                        optics_gfx_brush_solid(optics_ui__opacity_color(c->outline_color, alpha));
                    optics_gfx_encoder_draw_geometry(enc, &(optics_gfx_encoder_draw_geometry_opts){
                                                              .geom = &outline, .brush = &ob});
                }
                optics_gfx_brush bb = optics_gfx_brush_solid(body);
                optics_gfx_encoder_draw_geometry(
                    enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &bb});
            }
            break;
        }
        case OPTICS_UI_DRAW_CLIP_PUSH: {
            if (command_clip_depth >= 16)
                return OPTICS_GFX_ERROR_OUT_OF_RANGE;
            {
                command_clip_stack[command_clip_depth++] = command_clip;
                command_clip = optics_ui__rect_intersect(command_clip, r);
                optics_gfx_encoder_save(enc);
                optics_gfx_encoder_clip_rect(enc, command_clip);
            }
            break;
        }
        case OPTICS_UI_DRAW_CLIP_POP: {
            if (!command_clip_depth)
                return OPTICS_GFX_ERROR_INVALID_STATE;
            {
                optics_gfx_encoder_restore(enc);
                command_clip = command_clip_stack[--command_clip_depth];
            }
            break;
        }
        case OPTICS_UI_DRAW_TEXT: {
            /* Placement of the glyph run is resolved once, in
             * `optics_ui__text_bounds`, because damage tracking must report exactly
             * these pixels: the centered/edge-aligned sentinels in `rel` mean the
             * run is not at the command's corner. */
            if (ui->text && c->text && c->text[0]) {
                const size_t vlen = strlen(c->text);
                if (vlen) {
                    const optics_text_style style = {
                        .size_px = c->text_size,
                        .weight = c->text_weight,
                        .color = c->color,
                        .family = (optics_text_family)c->text_family,
                        .italic = c->text_italic,
                    };
                    /* Positioned from the advance the widget recorded: replay
                     * and the damage walk must agree on these pixels without
                     * either of them re-shaping. */
                    const optics_gfx_rect run = optics_ui__text_bounds(
                        r, c->text_advance, c->text_height, c->rel.w < 0.0f, c->rel.h < 0.0f);
                    /* A run never paints past the horizontal extent the damage
                     * walk reports for it (ADR-0185): an advance wider than that
                     * extent is cut at its edge. A run that fits takes no clip. */
                    const bool cut = c->text_advance > run.w + 0.5f;
                    if (cut) {
                        const optics_gfx_rect keep = optics_ui__rect_intersect(
                            command_clip,
                            (optics_gfx_rect){run.x, command_clip.y, run.w, command_clip.h});
                        if (keep.w <= 0.0f || keep.h <= 0.0f)
                            break;
                        optics_gfx_encoder_save(enc);
                        optics_gfx_encoder_clip_rect(enc, keep);
                    }
                    optics_gfx_result result = optics_text_record(
                        ui->text, &(optics_text_record_opts){.encoder = enc,
                                                             .x = run.x,
                                                             .y = run.y,
                                                             .utf8 = c->text,
                                                             .len = vlen,
                                                             .style = style,
                                                             .outline_color = c->outline_color,
                                                             .outline_width = c->outline_width});
                    if (cut)
                        optics_gfx_encoder_restore(enc);
                    if (result != OPTICS_GFX_OK)
                        return result;
                }
            }
            break;
        }
        case OPTICS_UI_DRAW_DISPLAY_LIST: {
            if (!c->display_list)
                break;
            /* Clipped to the viewport rect — the extent damage tracking
             * reports for this command — so no pixel escapes the region the
             * frame declares changed. When `corner_radii` is non-zero, isolate
             * into a pooled rounded-rect layer so the display list clips to
             * the declared rounded silhouette (not just a sharp scissor rect). */
            optics_gfx_rect dl_clip = optics_ui__rect_intersect(r, command_clip);
            if (dl_clip.w <= 0.0f || dl_clip.h <= 0.0f)
                break;
            bool rounded = c->corner_radii.tl > 0.0f || c->corner_radii.tr > 0.0f ||
                           c->corner_radii.br > 0.0f || c->corner_radii.bl > 0.0f;
            if (rounded) {
                optics_gfx_encoder_save_layer(enc, &(optics_gfx_encoder_save_layer_opts){
                                                       .bounds = &r,
                                                       .opacity = 1.0f,
                                                       .corner_radii = c->corner_radii,
                                                       .corner_curvature = c->corner_curvature,
                                                   });
            } else {
                optics_gfx_encoder_save(enc);
            }
            optics_gfx_encoder_clip_rect(enc, dl_clip);
            optics_gfx_encoder_translate(enc,
                                         &(optics_gfx_encoder_translate_opts){.x = r.x, .y = r.y});
            optics_gfx_result dl_res = optics_gfx_encoder_draw_display_list(enc, c->display_list);
            optics_gfx_encoder_restore(enc);
            if (dl_res != OPTICS_GFX_OK)
                return dl_res;
            break;
        }
        default:
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        ui->arena.used = arena_mark;
    }
    if (command_clip_depth)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    return OPTICS_GFX_OK;
}
