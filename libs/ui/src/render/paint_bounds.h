#ifndef OPTICS_UI_RENDER_PAINT_BOUNDS_H
#define OPTICS_UI_RENDER_PAINT_BOUNDS_H

#include "../layout/geometry.h"
#include "../layout/scroll.h"
#include "drawlist.h"

/* Resolve one draw command's `rel` geometry against the node box it was emitted
 * in — the single definition of "where does this command paint", shared by
 * replay (which rasterises it) and damage tracking (which must report exactly
 * the pixels replay writes). Keeping one implementation is what stops the two
 * from disagreeing about the bounds of an edited label. */
static inline optics_gfx_rect optics_ui__offset_rel(optics_gfx_rect box, optics_gfx_rect rel) {
    float w = rel.w > 0 ? rel.w : box.w - 2.0f * rel.x;
    float h = rel.h > 0 ? rel.h : box.h - 2.0f * rel.y;
    if (w < 0)
        w = 0;
    if (h < 0)
        h = 0;
    float x = (rel.x < 0.0f && rel.w > 0.0f) ? box.x + box.w + rel.x - w : box.x + rel.x;
    return (optics_gfx_rect){x, box.y + rel.y, w, h};
}

/* Command-aware variant of `optics_ui__offset_rel`.
 *
 * For boxes/rects/borders/clips, `rel.w == 0` / `rel.h == 0` denotes a
 * symmetrically inset fill (`box.w - 2 * rel.x`, `box.h - 2 * rel.y`).
 * For `OPTICS_UI_DRAW_TEXT`, `rel.w == 0` / `rel.h == 0` instead places the
 * text origin at `(rel.x, rel.y)` and runs to the trailing edge of `box`
 * (`box.w - rel.x`, `box.h - rel.y`): subtracting `2 * rel.x` or `2 * rel.y`
 * collapsed right-aligned labels (`OPTICS_UI_END`), narrow icon+label rows,
 * and the bottom half of wrapped/multiline text to zero extent. Negative
 * `rel.w`/`rel.h` keep symmetric centering margins. */
static inline optics_gfx_rect optics_ui__cmd_rel_rect(optics_gfx_rect box,
                                                      const optics_ui_draw_cmd *c) {
    if (!c)
        return box;
    if (c->kind == OPTICS_UI_DRAW_CLIP_PUSH && c->clip_insets)
        return (optics_gfx_rect){box.x + c->rel.x, box.y + c->rel.y,
                                 fmaxf(box.w - c->rel.x - c->rel.w, 0.0f),
                                 fmaxf(box.h - c->rel.y - c->rel.h, 0.0f)};
    if (c->kind != OPTICS_UI_DRAW_TEXT) {
        optics_gfx_rect r = optics_ui__offset_rel(box, c->rel);
        if (c->anchor_end && c->rel.w > 0.0f)
            r.x = box.x + box.w - c->rel.x - r.w;
        if (c->center_x)
            r.x = box.x + (box.w - r.w) * 0.5f + c->rel.x;
        if (c->center_y)
            r.y = box.y + (box.h - r.h) * 0.5f + c->rel.y;
        if (c->clamp_to_box)
            r = optics_ui__rect_intersect(r, box);
        return r;
    }
    const optics_gfx_rect rel = c->rel;
    /* A scrolled run may start more than a box width off the left edge.
     * Its unmeasured extent must still reach the viewport or replay culls it. */
    float w = rel.w > 0.0f ? rel.w : (rel.w < 0.0f ? box.w - 2.0f * rel.x : box.w - rel.x);
    float h = rel.h > 0.0f ? rel.h : (rel.h < 0.0f ? box.h - 2.0f * rel.y : box.h - rel.y);
    if (w < 0.0f)
        w = 0.0f;
    if (h < 0.0f)
        h = 0.0f;
    float x = c->text_anchor_end               ? box.x + box.w - rel.x - w
              : (rel.x < 0.0f && rel.w > 0.0f) ? box.x + box.w + rel.x - w
                                               : box.x + rel.x;
    return (optics_gfx_rect){x, box.y + rel.y, w, h};
}

/* The box a text command paints into, in absolute coordinates, from the advance
 * its widget recorded.
 *
 * A text run is the one command kind whose painted extent is not its `rel`
 * rectangle: negative `rel` extents centre the run inside the box, and `rel.w ==
 * 0` leaves it at the left edge but still stops at the advance. A rect taken from
 * the box corner therefore describes pixels the glyphs never touch and omits the
 * ones they do — a centred label in a 380px box paints at x ≈ 191 while its
 * corner-based rect claims x = 0.
 *
 * `advance` is the run's shaped width, recorded at emit time. Both replay and the
 * damage walk read it, so the two cannot disagree and neither re-shapes:
 * `optics_text_measure` outside a frame mutates cache state the next submit depends on.
 * Falls back to the command rectangle when no advance was recorded. */
static inline optics_gfx_rect optics_ui__text_bounds(optics_gfx_rect rel_rect, float advance,
                                                     float text_height, bool centre_w,
                                                     bool centre_h) {
    if (!(advance > 0.0f) || rel_rect.w <= 0.0f || rel_rect.h <= 0.0f)
        return rel_rect;
    float x = rel_rect.x;
    if (centre_w)
        x = rel_rect.x + (rel_rect.w - advance) * 0.5f;
    /* Never spill past the box the run was measured against, and never retreat
     * past its origin: an over-wide advance must not report pixels outside the
     * widget it belongs to. */
    if (x < rel_rect.x)
        x = rel_rect.x;
    float w = advance;
    if (x + w > rel_rect.x + rel_rect.w)
        w = rel_rect.x + rel_rect.w - x;
    if (!(w > 0.0f))
        return rel_rect;
    float y = rel_rect.y;
    float h = rel_rect.h;
    if (centre_h && text_height > 0.0f) {
        y = rel_rect.y + fmaxf((rel_rect.h - text_height) * 0.5f, 0.0f);
        h = text_height < rel_rect.h ? text_height : rel_rect.h;
    }
    return (optics_gfx_rect){x, y, w, h};
}

/* The clip a node imposes on its own children, resolved from layout state alone.
 *
 * Shared by replay (which installs it) and change detection (which compares it),
 * so the two cannot disagree about where a scrolling viewport ends. A node that
 * scrolls narrows to its padded viewport minus the scrollbar gutter; everything
 * else clips nothing of its own and reports its box, which is the "no narrower
 * clip" answer in a form that can be compared between frames. */
static inline optics_gfx_rect optics_ui__node_child_clip(const optics_ui_node *n) {
    if (!n)
        return (optics_gfx_rect){};
    optics_gfx_rect clip = n->has_frame_clip ? n->frame_clip : n->final_rect;
    if (!n->is_scroll || !n->first_child)
        return clip;
    optics_gfx_rect viewport = optics_ui__scroll_clip_rect(n->final_rect, n->scroll_gutter);
    return optics_ui__rect_intersect(clip, viewport);
}

/* The pixels ONE command paints, in absolute coordinates, resolved against the
 * node box it was emitted in.
 *
 * This is the single definition of "where does this command paint", shared by
 * replay (which rasterises it) and the damage walk (which must report exactly
 * those pixels). The two cannot disagree about an edited label, an outlined
 * image, or a tab that reaches outside its box — and they cannot drift apart when
 * a new command kind is added, because replay's own `switch` and this function
 * are checked against each other by `libs/ui/tests/render/test_repaint.c`.
 *
 * Three kinds paint outside the `rel` rectangle and would leave stale pixels if
 * damage reported `rel`:
 *
 *   - `OPTICS_UI_DRAW_BORDER`      straddles the path by `width`, so half of it lies
 *                             outside on every side.
 *   - `OPTICS_UI_DRAW_IMAGE`       draws an outline underlay expanded by
 *                             `outline_width` on all four sides.
 *   - `OPTICS_UI_DRAW_ICON`        blits a baked coverage mask that carries a halo for
 *                             the stroke and its AA fringe.
 *
 * Over-reporting is safe (a scissored repaint is idempotent); under-reporting
 * freezes pixels, which is the failure this exists to prevent. So each expansion
 * is derived from the same value replay uses and biased outward. */
static inline optics_gfx_rect optics_ui__cmd_paint_extent(optics_gfx_rect box,
                                                          const optics_ui_draw_cmd *c) {
    const optics_gfx_rect rel_rect = optics_ui__cmd_rel_rect(box, c);
    if (!c)
        return rel_rect;
    switch (c->kind) {
    case OPTICS_UI_DRAW_CLIP_PUSH:
    case OPTICS_UI_DRAW_CLIP_POP:
        /* Paint nothing themselves; including them would re-widen every clipped
         * subtree to its clip rectangle. */
        return (optics_gfx_rect){};
    case OPTICS_UI_DRAW_TEXT: {
        /* Positioned from the advance its widget recorded, exactly as replay
         * positions it. Neither consumer shapes here. */
        optics_gfx_rect tb = optics_ui__text_bounds(rel_rect, c->text_advance, c->text_height,
                                                    c->rel.w < 0.0f, c->rel.h < 0.0f);
        if (tb.w > 0.0f && tb.h > 0.0f && c->outline_width > 0.0f &&
            (c->outline_color >> 24) != 0) {
            const float e = c->outline_width;
            tb = (optics_gfx_rect){tb.x - e, tb.y - e, tb.w + 2.0f * e, tb.h + 2.0f * e};
        }
        return tb;
    }
    case OPTICS_UI_DRAW_BORDER: {
        if (!(c->width > 0.0f) || (c->color >> 24) == 0)
            return (optics_gfx_rect){};
        /* Half the stroke sits outside the box, plus 1 logical px to absorb
         * replay's `snap_rect` shift and SDF/path AA fringe at any scale. */
        const float e = c->width * 0.5f + 1.0f;
        return (optics_gfx_rect){rel_rect.x - e, rel_rect.y - e, rel_rect.w + 2.0f * e,
                                 rel_rect.h + 2.0f * e};
    }
    case OPTICS_UI_DRAW_IMAGE: {
        const float e = c->outline_width > 0.0f ? c->outline_width : 0.0f;
        return (optics_gfx_rect){rel_rect.x - e, rel_rect.y - e, rel_rect.w + 2.0f * e,
                                 rel_rect.h + 2.0f * e};
    }
    case OPTICS_UI_DRAW_ICON: {
        /* replay blits the mask at `origin - halo` with extent `px + 2*halo`, where
         * the halo covers half the stroke, the full outline twice over, and the AA
         * fringe (render/icon_mask.c). Halos are computed in device pixels
         * but scale 1:1 with logical units inside a node, so the same expression
         * holds here. The +2 absorbs the fringe rounding. */
        const float stroke = c->width > 0.0f ? c->width : 0.0f;
        const float outline = c->outline_width > 0.0f ? c->outline_width : 0.0f;
        const float e = stroke * 0.5f + outline * 2.0f + 2.0f;
        return (optics_gfx_rect){rel_rect.x - e, rel_rect.y - e, rel_rect.w + 2.0f * e,
                                 rel_rect.h + 2.0f * e};
    }
    case OPTICS_UI_DRAW_SHADOW: {
        if (!(c->shadow.blur > 0.0f) || (c->shadow.color >> 24) == 0)
            return (optics_gfx_rect){};
        const float expand =
            1.5f * fmaxf(c->shadow.blur, 0.0f) + fmaxf(c->shadow.spread, 0.0f) + 2.0f;
        return (optics_gfx_rect){rel_rect.x + c->shadow.offset_x - expand,
                                 rel_rect.y + c->shadow.offset_y - expand,
                                 rel_rect.w + 2.0f * expand, rel_rect.h + 2.0f * expand};
    }
    case OPTICS_UI_DRAW_DISPLAY_LIST:
    case OPTICS_UI_DRAW_RECT:
    default:
        return rel_rect;
    }
}

static inline optics_gfx_rect optics_ui__node_paint_bounds(const optics_ui_node *n) {
    if (!n || !n->cmds)
        return (optics_gfx_rect){};
    optics_gfx_rect d = {};
    for (uint32_t i = 0; i < n->cmd_count; i++) {
        const optics_ui_draw_cmd *c = &n->cmds[i];
        if (c->kind == OPTICS_UI_DRAW_CLIP_PUSH || c->kind == OPTICS_UI_DRAW_CLIP_POP)
            continue;
        const optics_gfx_rect paint = optics_ui__cmd_paint_extent(n->final_rect, c);
        if (d.w <= 0.0f || d.h <= 0.0f) {
            d = paint;
        } else if (paint.w > 0.0f && paint.h > 0.0f) {
            const float x0 = fminf(d.x, paint.x);
            const float y0 = fminf(d.y, paint.y);
            const float x1 = fmaxf(d.x + d.w, paint.x + paint.w);
            const float y1 = fmaxf(d.y + d.h, paint.y + paint.h);
            d = (optics_gfx_rect){x0, y0, x1 - x0, y1 - y0};
        }
    }
    if (n->has_frame_clip)
        d = optics_ui__rect_intersect(d, n->frame_clip);
    return d;
}

#endif
