/* tab_strip.c — tab strip interaction pattern. */

#include "../internal.h"
#include "../layout/geometry.h"
#include "../render/drawlist.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <stdio.h>

#define TAB_DRAG_THRESHOLD_SQ 196.0f /* 14px Euclidean movement threshold (ADR-0086 parity) */

/* Persistent per-strip drag state, stored via optics_ui_node_state on a retained
 * node keyed by the strip identity (ADR-0027: zeroed on first touch, lives
 * with the node). The host reorders its model on MOVE; between presses every
 * frame is rebuilt from the caller's tab array, so nothing here owns tab
 * identity — only the in-flight drag is remembered. */
typedef struct tab_strip_drag {
    bool active;            /* pointer captured and past the drag threshold */
    bool armed;             /* a press is held and may still cross the threshold */
    uint32_t from;          /* index of the tab being dragged */
    uint32_t hover;         /* current predicted insertion slot (0..tab_count-1) */
    uint32_t count;         /* tab_count captured at press, to detect model drift */
    optics_gfx_point press; /* pointer position at press */
    bool close_pressed;     /* press captured on a tab's close button */
    uint32_t close_index;   /* index of the tab whose close button is pressed */
} tab_strip_drag;

optics_ui_tab_action optics_ui_tab_strip(optics_ui *ui, const optics_ui_tab_strip_opts *opts) {
    if (!opts)
        return (optics_ui_tab_action){};
    const char *id_str = opts->id;
    const optics_ui_tab_item *tabs = opts->tabs;
    const uint32_t tab_count = opts->tab_count;
    const uint32_t active_index = opts->active_index;

    optics_ui_tab_action action = {.kind = OPTICS_UI_TAB_ACTION_NONE, .index = 0, .to = 0};
    if (!ui || !tabs || tab_count == 0)
        return action;

    optics_ui_push_id(ui, id_str ? id_str : "tab_strip");

    float h = (opts && opts->height > 0.0f) ? opts->height : optics_ui__control_height(ui, 36.0f);
    float tab_h = h - 6.0f;
    float min_w = (opts && opts->min_tab_width > 0.0f) ? opts->min_tab_width : 80.0f;
    float max_w = (opts && opts->max_tab_width > 0.0f) ? opts->max_tab_width : 200.0f;

    optics_ui_layout_opts strip_opts = {
        .box =
            {
                .height = h,
            },
        .gap = 4.0f,
        .padding = optics_ui_insets_all(3.0f),
        .cross = OPTICS_UI_STRETCH,
        .bg = (optics_gfx_color){},
    };

    optics_ui_row_begin(ui, &strip_opts);

    /* Drag state hangs on a stable id derived from the strip identity so it
     * survives frame-to-frame rebuilds of the tab list. */
    optics_ui_id drag_state_id = optics_ui_current_id(ui, "drag_state");
    optics_ui_node *drag_node = optics_ui__store_touch(ui, drag_state_id);
    tab_strip_drag *drag =
        drag_node
            ? (tab_strip_drag *)optics_ui_node_state(drag_node, sizeof(tab_strip_drag), nullptr)
            : nullptr;

    /* Model drift (close/new/reorder between press and release) invalidates
     * the armed drag: drop it rather than move a stale index. */
    if (drag && drag->count != tab_count)
        drag->active = false;

    /* Predicted insertion slot scan state (filled while walking the tabs). */
    bool slot_decided = false;
    uint32_t pre_slot = 0;

    for (uint32_t i = 0; i < tab_count; i++) {
        const optics_ui_tab_item *tab = &tabs[i];
        bool is_active = (i == active_index);
        char tab_id[32];
        snprintf(tab_id, sizeof(tab_id), "tab_%u", i);

        optics_ui_selectable_opts sel = {
            .box =
                {
                    .id = tab_id,
                    .min_width = min_w,
                    .max_width = max_w,
                },
            .label = tab->title,
            .selected = is_active,
            .icon = tab->icon,
            .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
        };

        optics_ui_response resp = optics_ui_selectable(ui, &sel);

        /* Close button geometry relative to tab rect (progressive disclosure) */
        float close_size = 16.0f;
        float pad_right = 6.0f;

        /* A closable tab reserves the close slot whether or not the button is
         * showing, so the title neither runs under it nor re-truncates on
         * hover: the slot widens the intrinsic size (min/max still clamp) and
         * narrows the space the title is ellipsized into (ADR-0185). */
        if (tab->closable) {
            optics_ui_node *tn = optics_ui__store_touch(ui, resp.id);
            if (tn) {
                const float slot = close_size + pad_right;
                if (!(tn->fixed_w > 0))
                    tn->measured.x += slot;
                for (uint32_t k = 0; k < tn->cmd_count; k++) {
                    if (tn->cmds[k].kind == OPTICS_UI_DRAW_TEXT)
                        tn->cmds[k].text_fit_inset += slot;
                }
            }
        }
        optics_gfx_rect r = resp.rect;
        optics_gfx_rect close_rect = {
            .x = r.x + r.w - close_size - pad_right,
            .y = r.y + (r.h - close_size) * 0.5f,
            .w = close_size,
            .h = close_size,
        };

        bool close_hovered =
            tab->closable && (r.w > 0.0f) && optics_ui__point_in(ui->input.cursor, close_rect);
        bool tab_hovered = resp.hovered;

        /* Press / click on the close button */
        bool close_clicked = false;
        if (tab->closable) {
            if (ui->input.mouse_pressed[0] && close_hovered) {
                if (drag) {
                    drag->close_pressed = true;
                    drag->close_index = i;
                    drag->armed = false;
                }
                action.pressed_on_tab = true;
            }

            if (drag && drag->close_pressed && drag->close_index == i) {
                if (ui->input.mouse_released[0]) {
                    if (close_hovered) {
                        close_clicked = true;
                        action.kind = OPTICS_UI_TAB_ACTION_CLOSE;
                        action.index = i;
                    }
                    drag->close_pressed = false;
                }
            }
        }

        if (resp.clicked && !is_active && !close_clicked && !close_hovered) {
            action.kind = OPTICS_UI_TAB_ACTION_SELECT;
            action.index = i;
        }
        /* Press landing on the tab must not turn into a CSD window drag. */
        if (resp.pressed && ui->input.mouse_pressed[0])
            action.pressed_on_tab = true;

        /* --- Drag-to-reorder state machine ------------------------------- */
        if (drag) {
            /* Arm: press captured on this tab records the drag candidate.
             * The candidate belongs to the gesture that pressed it and dies
             * with the button release — so a later gesture can never inherit
             * a stale `from` and cross the threshold from the old press. */
            if (ui->input.mouse_pressed[0] && resp.pressed && !close_hovered &&
                !(drag->close_pressed && drag->close_index == i)) {
                drag->armed = true;
                drag->active = false;
                drag->from = i;
                drag->hover = i;
                drag->count = tab_count;
                drag->press = ui->input.cursor;
            }

            bool mine = drag->armed && drag->from == i && drag->count == tab_count;
            if (mine && !drag->active && ui->input.mouse_down[0]) {
                float dx = (float)(ui->input.cursor.x - drag->press.x);
                float dy = (float)(ui->input.cursor.y - drag->press.y);
                if (dx * dx + dy * dy >= TAB_DRAG_THRESHOLD_SQ)
                    drag->active = true; /* preview slot starts at the origin */
            }

            if (drag->active && drag->count == tab_count && !slot_decided && i != drag->from) {
                /* Predicted insertion slot from last-frame rects: the first
                 * tab whose midpoint sits right of the cursor marks the slot
                 * boundary. Tab rects ascend in x, so the first hit wins;
                 * if none, the slot is past the last tab (append). The slot
                 * is reported in post-removal coordinates (remove(from)
                 * first, then insert(to)), so the host applies the move
                 * without index gymnastics. */
                float mid = r.x + r.w * 0.5f;
                if (ui->input.cursor.x < mid) {
                    slot_decided = true;
                    pre_slot = i;
                }
            }

            if (mine && drag->active)
                optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_POINTER);
        }

        /* Draw close button inside tab pill (progressive disclosure: visible on hover) */
        bool show_close = tab->closable &&
                          (tab_hovered || (drag && drag->close_pressed && drag->close_index == i));
        if (show_close) {
            optics_ui_node *n = optics_ui__store_touch(ui, resp.id);
            if (n) {
                optics_gfx_rect rel_close = {
                    .x = -pad_right,
                    .y = (tab_h - close_size) * 0.5f,
                    .w = close_size,
                    .h = close_size,
                };

                if (close_hovered) {
                    optics_gfx_color hover_bg = ui->theme.color_hover;
                    optics_ui__drawlist_push(
                        ui, n,
                        (optics_ui_draw_cmd){
                            .kind = OPTICS_UI_DRAW_RECT,
                            .rel = rel_close,
                            .color = hover_bg,
                            .corner_radii = optics_gfx_corner_radii_uniform(close_size * 0.5f),
                        });
                }

                optics_gfx_color close_fg =
                    close_hovered ? ui->theme.color_fg
                                  : optics_ui__opacity_color(ui->theme.color_fg, 0.65f);
                if (opts && opts->close_icon != OPTICS_UI_ICON_NONE) {
                    optics_ui__drawlist_push(ui, n,
                                             (optics_ui_draw_cmd){
                                                 .kind = OPTICS_UI_DRAW_ICON,
                                                 .rel =
                                                     {
                                                         .x = -pad_right - 2.0f,
                                                         .y = (tab_h - (close_size - 4.0f)) * 0.5f,
                                                         .w = close_size - 4.0f,
                                                         .h = close_size - 4.0f,
                                                     },
                                                 .color = close_fg,
                                                 .icon_id = opts->close_icon,
                                                 .width = 1.5f,
                                             });
                } else {
                    optics_ui__drawlist_push(ui, n,
                                             (optics_ui_draw_cmd){
                                                 .kind = OPTICS_UI_DRAW_TEXT,
                                                 .rel =
                                                     {
                                                         .x = -pad_right,
                                                         .y = (tab_h - 12.0f) * 0.5f - 1.0f,
                                                         .w = close_size,
                                                         .h = close_size,
                                                     },
                                                 .color = close_fg,
                                                 .text = "×",
                                                 .text_size = 12.0f,
                                             });
                }
            }
        }
    }

    /* Resolve the predicted slot (post-removal coordinates) and finish the
     * drag on release. Done after the loop so the scan sees every tab. */
    if (drag && drag->active && drag->count == tab_count) {
        uint32_t slot = slot_decided ? pre_slot : tab_count - 1;
        drag->hover = slot;
        if (ui->input.mouse_released[0]) {
            /* A tab cannot move onto its own removal slot. */
            if (slot != drag->from && slot < tab_count) {
                action.kind = OPTICS_UI_TAB_ACTION_MOVE;
                action.index = drag->from;
                action.to = slot;
            }
            drag->active = false;
        }
    }
    /* Release ends the gesture itself: even without a drag, the armed
     * candidate must not survive into the next press. */
    if (drag && ui->input.mouse_released[0]) {
        drag->armed = false;
        drag->active = false;
        drag->close_pressed = false;
    }

    /* Trailing New Tab Button */
    if (opts && opts->show_new_button) {
        optics_ui_button_opts new_btn = {
            .box =
                {
                    .id = "btn_new_tab",
                    .width = tab_h,
                },
            .icon = opts->new_icon,
            .label = (opts->new_icon != OPTICS_UI_ICON_NONE) ? nullptr : "+",
            .variant = OPTICS_UI_BUTTON_SUBTLE,
        };

        optics_ui_response new_resp = optics_ui_button(ui, &new_btn);
        if (new_resp.clicked) {
            action.kind = OPTICS_UI_TAB_ACTION_NEW;
        }
        if (new_resp.pressed && ui->input.mouse_pressed[0])
            action.pressed_on_tab = true;
    }

    optics_ui_row_end(ui); /* end strip container */
    optics_ui_pop_id(ui);

    return action;
}
