/* scroll.c — scrollable container (ADR-0031). */

#include "../layout/scroll.h"
#include "../input/input.h"
#include "../internal.h"
#include "../layout/geometry.h"

#define OPTICS_UI_SCROLL_SPEED 40.0f

bool optics_ui_scroll_begin(optics_ui *ui, const optics_ui_scroll_opts *opts) {
    optics_ui_scroll_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    ui->next_disabled = false;
    ui->next_error = false;
    ui->next_style = (optics_ui_style){};
    const optics_ui_theme *t = &ui->theme;
    optics_ui_id fid = optics_ui__gen_id(ui, opts->box.id, nullptr, "scroll");
    optics_ui_node *n = optics_ui__store_touch(ui, fid);
    if (!n)
        return false;
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);

    n->is_container = true;
    n->is_scroll = true;
    n->scroll_anchor_end = opts->anchor == OPTICS_UI_SCROLL_ANCHOR_END;
    n->axis = OPTICS_UI_COLUMN;
    n->gap = t->gap;
    n->pad = optics_ui__insets_sanitize(opts->padding);
    n->cross = OPTICS_UI_STRETCH;

    if (opts->box.max_width > 0.0f)
        n->max_w = opts->box.max_width;
    if (opts->box.max_height > 0.0f)
        n->max_h = opts->box.max_height;

    bool occluded = n->has_prev && (optics_ui__widget_occluded(ui, n) ||
                                    optics_ui__snapshot_point_clipped(n, ui->input.cursor));
    if (n->has_prev && !occluded && optics_ui__point_in(ui->input.cursor, n->prev_rect)) {
        ui->scroll_hot_id = n->id;
    }

    optics_ui_scroll_state *ss =
        (optics_ui_scroll_state *)optics_ui_node_state(n, sizeof(optics_ui_scroll_state), nullptr);
    if (ss) {
        optics_ui_scroll_geometry presented = {};
        bool have_bar = optics_ui__snapshot_scroll_geometry(n, &presented) && presented.thumb.h > 0;
        optics_gfx_rect thumb_rect = presented.thumb;
        optics_gfx_rect track_rect = presented.track;
        if (have_bar) {
            const int L = OPTICS_UI_MOUSE_LEFT;
            if (ui->active_id == n->id) {
                if (ui->input.mouse_down[L] && ss->dragging) {
                    float dy = ui->input.cursor.y - ss->drag_start_y;
                    float dscroll = dy * ss->drag_ratio;
                    ss->offset_y = ss->drag_start_offset + dscroll;
                    ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                    optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_DEFAULT);
                } else if (!ui->input.mouse_down[L]) {
                    ui->active_id = 0;
                    ss->dragging = false;
                }
            } else if (!occluded && optics_ui__point_in(ui->input.cursor, thumb_rect) &&
                       ui->input.mouse_pressed[L]) {
                ui->active_id = n->id;
                ss->dragging = true;
                ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                ss->drag_start_offset = presented.offset_y;
                ss->drag_ratio =
                    presented.track_len > 0 ? presented.scroll_range / presented.track_len : 0;
                ss->drag_start_y = ui->input.cursor.y;
                ui->input.mouse_pressed[L] = false;
                optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_DEFAULT);
            } else if (!occluded && optics_ui__point_in(ui->input.cursor, track_rect) &&
                       ui->input.mouse_pressed[L]) {
                float page = track_rect.h * 0.9f;
                if (ui->input.cursor.y < thumb_rect.y)
                    ss->offset_y -= page;
                else
                    ss->offset_y += page;
                ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                ui->input.mouse_pressed[L] = false;
            }
        }

        ss->hovering = ss->dragging ||
                       (have_bar && !occluded && optics_ui__point_in(ui->input.cursor, track_rect));

        n->scroll_x = ss->offset_x;
        n->scroll_y = ss->offset_y;
    }

    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_SCROLLAREA, nullptr, nullptr, 0);
    optics_ui__open_container_push(ui, n);
    return true;
}

float optics_ui__scroll_rows_y(optics_ui *ui, float stride) {
    const optics_ui_node *viewport = optics_ui__open_container(ui);
    if (ui->scroll_hot_id != viewport->id)
        return viewport->scroll_y;

    /* Wheel detents advance whole rows. Preserve touchpad pixels and let
     * scroll_end consume the combined delta once. */
    ui->input.scroll_pixels_y += ui->input.scroll_y * stride;
    ui->input.scroll_y = 0;
    return viewport->scroll_y - ui->input.scroll_pixels_y;
}

void optics_ui_scroll_end(optics_ui *ui) {
    optics_ui_node *n = optics_ui__open_container(ui);
    if (n && n->is_scroll && ui->scroll_hot_id == n->id) {
        optics_ui_scroll_state *ss = (optics_ui_scroll_state *)optics_ui_node_state(
            n, sizeof(optics_ui_scroll_state), nullptr);
        if (ss) {
            const bool wheel_active = ui->input.scroll_y != 0.0f || ui->input.scroll_x != 0.0f ||
                                      ui->input.scroll_pixels_y != 0.0f ||
                                      ui->input.scroll_pixels_x != 0.0f;
            if (wheel_active)
                ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
            ss->offset_y -= ui->input.scroll_y * OPTICS_UI_SCROLL_SPEED + ui->input.scroll_pixels_y;
            ss->offset_x -= ui->input.scroll_x * OPTICS_UI_SCROLL_SPEED + ui->input.scroll_pixels_x;
            n->scroll_y = ss->offset_y;
            n->scroll_x = ss->offset_x;
        }
        ui->input.scroll_y = 0.0f;
        ui->input.scroll_x = 0.0f;
        ui->input.scroll_pixels_y = 0.0f;
        ui->input.scroll_pixels_x = 0.0f;
        ui->scroll_hot_id = 0;
    }
    optics_ui__open_container_pop(ui);
}

bool optics_ui_scroll_offset(const optics_ui *ui, const optics_ui_scroll_offset_opts *opts) {
    if (!ui || !opts || !opts->id)
        return false;
    optics_ui_id fid = optics_ui_current_id(ui, opts->id);
    optics_ui_node *n = optics_ui_find((optics_ui *)ui, fid);
    if (!n || !n->is_scroll)
        return false;
    optics_ui_scroll_state *ss =
        (optics_ui_scroll_state *)optics_ui_node_state(n, sizeof(optics_ui_scroll_state), nullptr);
    if (!ss)
        return false;
    if (opts->out_x)
        *opts->out_x = ss->offset_x;
    if (opts->out_y)
        *opts->out_y = ss->offset_y;
    return true;
}

void optics_ui_scroll_to(optics_ui *ui, const optics_ui_scroll_to_opts *opts) {
    if (!ui || !opts || !opts->id)
        return;
    optics_ui_id fid = optics_ui_current_id(ui, opts->id);
    optics_ui_node *n = optics_ui_find(ui, fid);
    if (!n || !n->is_scroll)
        return;
    optics_ui_scroll_state *ss =
        (optics_ui_scroll_state *)optics_ui_node_state(n, sizeof(optics_ui_scroll_state), nullptr);
    if (ss) {
        ss->offset_x = opts->x;
        ss->offset_y = opts->y;
        n->scroll_x = opts->x;
        n->scroll_y = opts->y;
    }
}

bool optics_ui__scroll_reveal(optics_ui *ui, const optics_ui_node *n) {
    if (!ui || !n || !n->has_render_rect)
        return false;
    optics_ui_node *s = n->parent;
    while (s && !s->is_scroll)
        s = s->parent;
    if (!s)
        return true; /* nothing scrolls it out of view */
    optics_ui_scroll_geometry presented = {};
    if (!s->has_render_rect || !optics_ui__snapshot_scroll_geometry(s, &presented))
        return false;
    optics_ui_scroll_state *ss = optics_ui_node_state(s, sizeof(optics_ui_scroll_state), nullptr);
    if (!ss)
        return false;
    /* Both rects come from the same presented frame, laid out at its offset. */
    const float top = n->render_rect.y - s->render_rect.y + presented.offset_y;
    const float bottom = top + n->render_rect.h;
    const float view = s->render_rect.h;
    float off = ss->offset_y;
    if (top < off)
        off = top;
    else if (bottom > off + view)
        off = bottom - view;
    if (off != ss->offset_y)
        ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
    ss->offset_y = off; /* the post-arrange clamp bounds it to the content */
    s->scroll_y = off;
    return true;
}
