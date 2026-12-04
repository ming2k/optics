/* split_pane.c — interactive split divider pattern (ADR-0188).
 *
 * The handle is a pressable hit strip `handle_width + 2 * hit_expand` thick
 * with the visible hairline centred in it, so a 1px seam is still easy to
 * grab. Dragging is relative: the pane keeps the size it had at press plus the
 * cursor travel since, which holds wherever the panes sit in the window.
 * Focused, it follows the WAI-ARIA window-splitter pattern: the arrow keys
 * along its axis move it by OPTICS_UI_SPLIT_KEY_STEP, Home/End jump to the
 * limits. */

#include "../internal.h"
#include <optics/ui/patterns.h>

#define OPTICS_UI_SPLIT_KEY_STEP 8.0f

typedef struct split_drag {
    float start_cursor;
    float start_size;
    bool dragging;
} split_drag;

bool optics_ui_split_handle(optics_ui *ui, const char *id, float *size,
                            const optics_ui_split_opts *opts) {
    if (!ui || !size)
        return false;
    const optics_ui_split_opts o = opts ? *opts : (optics_ui_split_opts){};
    const bool side_by_side = o.axis != OPTICS_UI_COLUMN;
    const float min_s = o.min_size > 0.0f ? o.min_size : 120.0f;
    const float max_s = o.max_size > min_s ? o.max_size : 600.0f;
    const float line = o.handle_width > 0.0f ? o.handle_width : 1.0f;
    const float slop = o.hit_expand > 0.0f ? o.hit_expand : 3.0f;
    const float strip = line + 2.0f * slop;

    optics_ui_push_id(ui, id ? id : "split");
    const optics_ui_response r = optics_ui_pressable_begin(
        ui, &(optics_ui_pressable_opts){
                .box = side_by_side ? (optics_ui_box){.id = "split_hit", .width = strip}
                                    : (optics_ui_box){.id = "split_hit", .height = strip},
                .label = "Resize",
                .layout =
                    {
                        .align = OPTICS_UI_CENTER,
                        .cross = side_by_side ? OPTICS_UI_STRETCH : OPTICS_UI_CENTER,
                    },
            });
    optics_ui_node *hit = optics_ui__open_container(ui);
    split_drag *drag = hit ? optics_ui_node_state(hit, sizeof(split_drag), nullptr) : nullptr;

    (void)optics_ui_separator(ui,
                              &(optics_ui_separator_opts){
                                  .box = {.id = "split_bar", .flex = side_by_side ? 0.0f : 1.0f},
                                  .axis = side_by_side ? OPTICS_UI_COLUMN : OPTICS_UI_ROW,
                                  .thickness = line,
                              });

    const float cursor = side_by_side ? ui->input.cursor.x : ui->input.cursor.y;
    bool changed = false;
    if (drag && r.pressed) {
        if (!drag->dragging) {
            *drag = (split_drag){.start_cursor = cursor, .start_size = *size, .dragging = true};
        }
        float s = drag->start_size + (cursor - drag->start_cursor);
        s = s < min_s ? min_s : (s > max_s ? max_s : s);
        if (s != *size) {
            *size = s;
            changed = true;
        }
    } else if (drag) {
        drag->dragging = false;
    }
    if (r.focused && !r.pressed) {
        const int less = side_by_side ? OPTICS_UI_KEY_LEFT : OPTICS_UI_KEY_UP;
        const int more = side_by_side ? OPTICS_UI_KEY_RIGHT : OPTICS_UI_KEY_DOWN;
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            const optics_ui_key_event ev = ui->input.keys[k];
            if (!ev.pressed || ui->key_consumed[k])
                continue;
            float s = *size;
            if (ev.key == less)
                s -= OPTICS_UI_SPLIT_KEY_STEP;
            else if (ev.key == more)
                s += OPTICS_UI_SPLIT_KEY_STEP;
            else if (ev.key == OPTICS_UI_KEY_HOME)
                s = min_s;
            else if (ev.key == OPTICS_UI_KEY_END)
                s = max_s;
            else
                continue;
            ui->key_consumed[k] = 1;
            s = s < min_s ? min_s : (s > max_s ? max_s : s);
            if (s != *size) {
                *size = s;
                changed = true;
            }
        }
    }
    if (r.hovered || r.pressed)
        ui->cursor_hint = side_by_side ? OPTICS_UI_CURSOR_RESIZE_EW : OPTICS_UI_CURSOR_RESIZE_NS;

    optics_ui_pressable_end(ui);
    optics_ui_pop_id(ui);
    return changed;
}
