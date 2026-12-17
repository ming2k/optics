/* skin/scrollbar.c — scrollbar chrome as a post-layout emission step
 * (ADR-0059).
 *
 * Layout must not emit: scroll_clamp_node (layout/solve.c) only clamps
 * offsets and shifts content. This file is the drawlist-finalize walk that
 * draws scrollbars — it runs from optics_ui_end after the whole tree (placed
 * subtrees included, ADR-0060) has been measured, arranged, and placed, so
 * every rect it reads is final for the frame. The geometry math is the
 * pre-skin code moved verbatim; the walk also stores pending thumb geometry
 * for snapshot capture. Input reads the geometry activated after presentation. */

#include "../internal.h"

/* Draw one scroll container's scrollbar and persist its thumb geometry.
 * Reads solved geometry only: the container's final_rect and its arranged
 * flow children. Nodes that are is_scroll but self-manage scrolling with
 * their own state type (the table's virtualized grid, ADR-0042) have no
 * optics_ui_scroll_state — they draw their own chrome, so this pass leaves
 * them alone. */
static void optics_ui__skin_scrollbar(optics_ui *ui, optics_ui_node *n) {
    /* Content extent is the union of the FLOW child rects, seeded from the
     * first flow child — ABS children are placed outside the flow
     * (ADR-0060) and never count toward scrollable content (same rule as
     * the clamp pass: seeding from the viewport inflates the union when a
     * large single-frame delta flings every child past the viewport edge). */
    optics_ui_node *seed = nullptr;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_FLOW) {
            seed = c;
            break;
        }
    }
    if (!seed)
        return;
    optics_ui_scroll_state *ss =
        (optics_ui_scroll_state *)optics_ui_node_state(n, sizeof(optics_ui_scroll_state), nullptr);
    if (!ss)
        return; /* self-scrolling node (table): not scroll.c-managed chrome */

    float min_x = seed->final_rect.x;
    float min_y = seed->final_rect.y;
    float max_x = min_x + seed->final_rect.w;
    float max_y = min_y + seed->final_rect.h;
    for (optics_ui_node *c = seed->next_sibling; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        optics_gfx_rect r = c->final_rect;
        if (r.x < min_x)
            min_x = r.x;
        if (r.y < min_y)
            min_y = r.y;
        if (r.x + r.w > max_x)
            max_x = r.x + r.w;
        if (r.y + r.h > max_y)
            max_y = r.y + r.h;
    }
    float content_h = max_y - min_y;
    float viewport_h = n->final_rect.h - optics_ui__insets_v(n->pad);

    if (ss->has_prev_offset && (fabsf(n->scroll_x - ss->prev_offset_x) > 0.5f ||
                                fabsf(n->scroll_y - ss->prev_offset_y) > 0.5f)) {
        ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
    }
    ss->prev_offset_x = n->scroll_x;
    ss->prev_offset_y = n->scroll_y;
    ss->has_prev_offset = true;

    /* Scrollbar geometry (used for both drawing and thumb hit-testing).
     * Every dimension and colour comes from the theme so a consumer can
     * tune the bar to its chrome without touching widget internals. */
    float thumb_h = 0.0f, track_len = 0.0f, scroll_range = 0.0f, thumb_pos = 0.0f;
    bool hovering = ss->hovering;
    bool dragging = ss->dragging;
    if (content_h > viewport_h && viewport_h > 4.0f) {
        const optics_ui_theme *t = &ui->theme;
        float sb_w = t->scrollbar_width;
        float min_thumb = t->scrollbar_min_thumb_h;
        thumb_h = viewport_h * viewport_h / content_h;
        if (thumb_h < min_thumb)
            thumb_h = min_thumb;
        if (thumb_h > viewport_h)
            thumb_h = viewport_h;
        track_len = viewport_h - thumb_h;
        scroll_range = content_h - viewport_h;
        thumb_pos = (scroll_range > 0.0f ? n->scroll_y / scroll_range : 0.0f) * track_len;
        const float sb_margin = optics_ui__scrollbar_margin(t);
        float sb_x = fmaxf(n->final_rect.w - sb_w - sb_margin, 0.0f);
        float sb_y = thumb_pos;
        float radius = t->scrollbar_radius;

        float vis = 1.0f;
        if (t->scrollbar_auto_hide) {
            /* Clamp dt so waking from a long static idle never burns through
             * the hold window or pops straight to full opacity in one frame. */
            const float raw_dt = ui->input.dt_seconds > 0.0f ? ui->input.dt_seconds : 0.0f;
            const float dt = fminf(raw_dt, 0.05f);
            float target = 0.0f;
            if (dragging || hovering) {
                ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                target = 1.0f;
            } else if (ss->activity_hold_s > 0.0f) {
                if (ss->visibility > 0.0f)
                    ss->activity_hold_s = fmaxf(0.0f, ss->activity_hold_s - dt);
                target = 1.0f;
                ui->anim_pending = true;
            }
            const float fade_dt =
                (ss->visibility <= 0.0f && target > 0.0f) ? fminf(dt, 1.0f / 60.0f) : dt;
            const float rate = target > ss->visibility ? 18.0f : 7.0f;
            ss->visibility = optics_ui__approach(ui, ss->visibility, target, fade_dt, rate);
            vis = ss->visibility;
        }

        if (vis > 0.0f) {
            /* track: drawn only when its colour is non-transparent, so a
             * consumer can opt out of the range hint entirely. */
            if (t->color_scrollbar_track & 0xff000000u) {
                optics_ui__drawlist_push(
                    ui, n,
                    (optics_ui_draw_cmd){
                        .kind = OPTICS_UI_DRAW_RECT,
                        .rel = {sb_x, 0.0f, sb_w, viewport_h},
                        .color = optics_ui__opacity_color(t->color_scrollbar_track, vis),
                        .corner_radii = optics_gfx_corner_radii_uniform(radius)});
            }
            /* thumb: rest / hover / drag colour picked by interaction state */
            optics_gfx_color thumb_color = dragging   ? t->color_scrollbar_thumb_active
                                           : hovering ? t->color_scrollbar_thumb_hover
                                                      : t->color_scrollbar_thumb;
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {sb_x, sb_y, sb_w, thumb_h},
                                     .color = optics_ui__opacity_color(thumb_color, vis),
                                     .corner_radii = optics_gfx_corner_radii_uniform(radius)});
        }
    } else {
        ss->activity_hold_s = 0.0f;
        ss->visibility = 0.0f;
    }

    /* Store pending thumb geometry for snapshot capture (the clamped
     * offsets are layout state; the clamp pass keeps those) */
    ss->thumb_y = thumb_pos;
    ss->thumb_h = thumb_h;
    ss->track_len = track_len;
    ss->scroll_range = scroll_range;
}

static void scrollbar_emit_node(optics_ui *ui, optics_ui_node *n) {
    if (!n)
        return;
    if (n->is_scroll)
        optics_ui__skin_scrollbar(ui, n);
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling)
        scrollbar_emit_node(ui, c);
}

void optics_ui__scrollbars_emit(optics_ui *ui) {
    /* One tree (ADR-0060): the walk reaches placed subtrees — a dropdown's
     * option list — through their parent chain; no separate pass needed. */
    scrollbar_emit_node(ui, ui->root);
}
