/* scroll.c — scrollable container (ADR-0031). */

#include "../layout/scroll.h"
#include "../input/input.h"
#include "../internal.h"
#include "../layout/geometry.h"

#define OPTICS_UI_SCROLL_SPEED 40.0f
#define OPTICS_UI_TOUCH_SLOP_PX 8.0f
#define OPTICS_UI_FLING_MIN_START_VEL 80.0f
#define OPTICS_UI_FLING_STOP_VEL 12.0f
#define OPTICS_UI_FLING_MAX_VEL 6000.0f
#define OPTICS_UI_FLING_DECAY_RATE 4.5f

static float clamp_vel(float v) {
    if (!isfinite(v))
        return 0.0f;
    if (v > OPTICS_UI_FLING_MAX_VEL)
        return OPTICS_UI_FLING_MAX_VEL;
    if (v < -OPTICS_UI_FLING_MAX_VEL)
        return -OPTICS_UI_FLING_MAX_VEL;
    return v;
}

#define OPTICS_UI_SCROLL_AXIS_X (1u << 0)
#define OPTICS_UI_SCROLL_AXIS_Y (1u << 1)

static void scroll_update_touch(optics_ui *ui, optics_ui_node *n, optics_ui_scroll_state *ss,
                                bool occluded) {
    const int L = OPTICS_UI_MOUSE_LEFT;
    const bool is_touch = ui->input.pointer_kind == OPTICS_UI_POINTER_TOUCH;
    const bool can_x = ss->max_scroll_x > OPTICS_UI_SCROLL_OVERFLOW_EPS;
    const bool can_y = ss->max_scroll_y > OPTICS_UI_SCROLL_OVERFLOW_EPS;
    const float dt = (ui->input.dt_seconds > 0.0f && isfinite(ui->input.dt_seconds))
                         ? fminf(ui->input.dt_seconds, 1.0f / 30.0f)
                         : 0.0f;

    const bool pressed = ui->input.mouse_pressed[L];
    if (ss->touch_axes && (!is_touch || pressed || !ui->input.mouse_down[L])) {
        const bool coast = is_touch && !pressed && ss->touch_scrolling;
        if (ss->touch_scrolling && ui->active_id == n->id)
            ui->active_id = 0;
        if (!coast || !can_x || fabsf(ss->vel_x) < OPTICS_UI_FLING_MIN_START_VEL)
            ss->vel_x = 0.0f;
        if (!coast || !can_y || fabsf(ss->vel_y) < OPTICS_UI_FLING_MIN_START_VEL)
            ss->vel_y = 0.0f;
        ss->touch_scrolling = false;
        ss->touch_axes = 0;
    }

    /* Stop momentum before child hit testing, leaving the press available
     * for a tap. scroll_end claims axes from the innermost viewport out. */
    if (pressed && n->has_prev && !occluded &&
        optics_ui__point_in(ui->input.cursor, n->prev_rect)) {
        ss->vel_x = ss->vel_y = 0.0f;
    }

    if (ss->touch_axes) {
        const bool track_x = can_x && (ss->touch_axes & OPTICS_UI_SCROLL_AXIS_X);
        const bool track_y = can_y && (ss->touch_axes & OPTICS_UI_SCROLL_AXIS_Y);
        float dx = ui->input.cursor.x - ss->touch_last_x;
        float dy = ui->input.cursor.y - ss->touch_last_y;
        if (!ss->touch_scrolling) {
            const float travel = fmaxf(fabsf(dx), fabsf(dy));
            if (travel < OPTICS_UI_TOUCH_SLOP_PX)
                return;
            /* Resolve diagonal ties once, even for nested orthogonal axes. */
            if (fabsf(dy) >= fabsf(dx) ? !track_y : !track_x) {
                ss->touch_axes = 0;
                return;
            }
            ss->touch_scrolling = true;
            ui->active_id = n->id;
            /* Keep the part of a coalesced move beyond the slop boundary. */
            const float fraction = (travel - OPTICS_UI_TOUCH_SLOP_PX) / travel;
            dx *= fraction;
            dy *= fraction;
        }
        if (track_x)
            ss->offset_x -= dx;
        if (track_y)
            ss->offset_y -= dy;
        if (dt > 0.0005f) {
            if (track_x)
                ss->vel_x = clamp_vel(ss->vel_x * 0.55f - (dx / dt) * 0.45f);
            if (track_y)
                ss->vel_y = clamp_vel(ss->vel_y * 0.55f - (dy / dt) * 0.45f);
        }
        ss->touch_last_x = ui->input.cursor.x;
        ss->touch_last_y = ui->input.cursor.y;
        ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
        return;
    }

    /* Post-release momentum fling with exponential decay. */
    if (ss->vel_x != 0.0f || ss->vel_y != 0.0f) {
        if (ui->reduced_motion) {
            ss->vel_x = 0.0f;
            ss->vel_y = 0.0f;
        } else if (dt > 0.0f) {
            if (can_x)
                ss->offset_x += ss->vel_x * dt;
            else
                ss->vel_x = 0.0f;
            if (can_y)
                ss->offset_y += ss->vel_y * dt;
            else
                ss->vel_y = 0.0f;
            const float decay = expf(-dt * OPTICS_UI_FLING_DECAY_RATE);
            ss->vel_x *= decay;
            ss->vel_y *= decay;
            if (fabsf(ss->vel_x) < OPTICS_UI_FLING_STOP_VEL)
                ss->vel_x = 0.0f;
            if (fabsf(ss->vel_y) < OPTICS_UI_FLING_STOP_VEL)
                ss->vel_y = 0.0f;
            if (ss->vel_x != 0.0f || ss->vel_y != 0.0f) {
                ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                ui->anim_pending = true;
            }
        } else {
            ui->anim_pending = true;
        }
    }
}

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
        const bool is_touch = ui->input.pointer_kind == OPTICS_UI_POINTER_TOUCH;
        if (have_bar && !is_touch) {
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
        } else if (is_touch && ss->dragging) {
            if (ui->active_id == n->id)
                ui->active_id = 0;
            ss->dragging = false;
        }

        scroll_update_touch(ui, n, ss, occluded);

        ss->hovering = ss->dragging || (have_bar && !occluded &&
                                        ui->input.pointer_kind != OPTICS_UI_POINTER_TOUCH &&
                                        optics_ui__point_in(ui->input.cursor, track_rect));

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
    if (n && n->is_scroll) {
        optics_ui_scroll_state *ss = (optics_ui_scroll_state *)optics_ui_node_state(
            n, sizeof(optics_ui_scroll_state), nullptr);
        if (ss && ui->input.pointer_kind == OPTICS_UI_POINTER_TOUCH && !ss->dragging &&
            ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT] &&
            ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
            const bool occluded =
                n->has_prev && (optics_ui__widget_occluded(ui, n) ||
                                optics_ui__snapshot_point_clipped(n, ui->input.cursor));
            const bool in_box =
                n->has_prev && !occluded && optics_ui__point_in(ui->input.cursor, n->prev_rect);
            if (in_box) {
                const uint8_t want_axes =
                    (ss->max_scroll_x > OPTICS_UI_SCROLL_OVERFLOW_EPS ? OPTICS_UI_SCROLL_AXIS_X
                                                                      : 0u) |
                    (ss->max_scroll_y > OPTICS_UI_SCROLL_OVERFLOW_EPS ? OPTICS_UI_SCROLL_AXIS_Y
                                                                      : 0u);
                const uint8_t unclaimed = want_axes & (uint8_t)~ui->touch_scroll_claimed_axes;
                if (unclaimed != 0u) {
                    ss->touch_scrolling = false;
                    ss->touch_axes = unclaimed;
                    ss->touch_last_x = ui->input.cursor.x;
                    ss->touch_last_y = ui->input.cursor.y;
                    ui->touch_scroll_claimed_axes |= unclaimed;
                }
            }
        }
        if (ui->scroll_hot_id == n->id) {
            if (ss) {
                const bool wheel_active =
                    ui->input.scroll_y != 0.0f || ui->input.scroll_x != 0.0f ||
                    ui->input.scroll_pixels_y != 0.0f || ui->input.scroll_pixels_x != 0.0f;
                if (wheel_active)
                    ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
                ss->offset_y -=
                    ui->input.scroll_y * OPTICS_UI_SCROLL_SPEED + ui->input.scroll_pixels_y;
                ss->offset_x -=
                    ui->input.scroll_x * OPTICS_UI_SCROLL_SPEED + ui->input.scroll_pixels_x;
                n->scroll_y = ss->offset_y;
                n->scroll_x = ss->offset_x;
            }
            ui->input.scroll_y = 0.0f;
            ui->input.scroll_x = 0.0f;
            ui->input.scroll_pixels_y = 0.0f;
            ui->input.scroll_pixels_x = 0.0f;
            ui->scroll_hot_id = 0;
        }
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
        ss->vel_x = 0.0f;
        ss->vel_y = 0.0f;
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
    if (off != ss->offset_y) {
        ss->vel_y = 0.0f;
        ss->activity_hold_s = OPTICS_UI_SCROLLBAR_HOLD_S;
    }
    ss->offset_y = off; /* the post-arrange clamp bounds it to the content */
    s->scroll_y = off;
    return true;
}
