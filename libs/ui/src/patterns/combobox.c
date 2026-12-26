/* combobox.c — trigger + popup exclusive choice (ADR-0188). */

#include "../internal.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <stdio.h>

typedef struct combobox_state {
    int32_t highlight; /* keyboard row; -1 = none */
    bool init;         /* zeroed state reads as highlight 0 without this */
} combobox_state;

static int32_t combobox_next(const optics_ui_combobox_item *items, uint32_t count, int32_t from,
                             int32_t dir) {
    for (uint32_t step = 1; step <= count; step++) {
        int32_t i = (from + dir * (int32_t)step) % (int32_t)count;
        if (i < 0)
            i += (int32_t)count;
        if (!items[i].disabled)
            return i;
    }
    return from;
}

OPTICS_UI_API optics_ui_combobox_result optics_ui_combobox(optics_ui *ui,
                                                           const optics_ui_combobox_opts *opts) {
    optics_ui_combobox_result out = {};
    if (!ui || !opts || !opts->items || opts->item_count == 0 || !opts->selected)
        return out;

    /* Every part is scoped under the caller's id on the id stack, like the
     * other patterns: no string concatenation, no length limit. */
    optics_ui_push_id(ui, opts->id ? opts->id : "combobox");
    const char *trig_id = "trigger";
    const char *popup_id = "popup";

    /* The popup's open state is the engine's transient set, not a second
     * host-side flag: Escape and click-outside dismissal therefore close it
     * with no cooperation from the caller. */
    bool open = optics_ui_place_is_open(ui, popup_id);

    int32_t sel = *opts->selected;
    if (sel >= (int32_t)opts->item_count)
        sel = (int32_t)opts->item_count - 1;
    if (sel < -1)
        sel = -1;
    *opts->selected = sel;

    const float item_h =
        opts->item_height > 0.0f ? opts->item_height : optics_ui__control_height(ui, 28.0f);
    const float trigger_w = opts->box.width > 0.0f ? opts->box.width : 200.0f;
    const float popup_w = opts->popup_width > 0.0f ? opts->popup_width : trigger_w;
    const char *shown = sel >= 0 && opts->items[sel].label
                            ? opts->items[sel].label
                            : (opts->placeholder ? opts->placeholder : "");

    optics_ui_box trig_box = opts->box;
    trig_box.id = trig_id;
    if (trig_box.width <= 0.0f)
        trig_box.width = trigger_w;
    if (trig_box.height <= 0.0f)
        trig_box.height = optics_ui__control_height(ui, 32.0f);

    const float pad_x = ui->theme.padding > 0.0f ? ui->theme.padding : 12.0f;
    const optics_gfx_color trig_bg =
        (open && ui->theme.border_width == 0.0f && (ui->theme.color_surface_elevated >> 24) != 0)
            ? ui->theme.color_surface_elevated
            : ui->theme.color_surface_sunken;
    optics_ui_response trigger = optics_ui_pressable_begin(
        ui, &(optics_ui_pressable_opts){.label = shown,
                                        .layout = {.box = trig_box,
                                                   .gap = 6.0f,
                                                   .padding = optics_ui_insets_xy(pad_x, 5.0f),
                                                   .cross = OPTICS_UI_CENTER,
                                                   .bg = trig_bg,
                                                   .border = ui->theme.color_border,
                                                   .border_width = ui->theme.border_width,
                                                   .corner_radii = optics_gfx_corner_radii_uniform(
                                                       ui->theme.corner_radius)}});
    /* The trigger is a disclosure: it expands and collapses the list below it,
     * and says which way it currently is (ADR-0035). */
    optics_ui__node_retag(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_DISCLOSURE, shown,
                          open ? OPTICS_UI_A11Y_EXPANDED : 0u);
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.flex = 1.0f}, .text = shown});
    optics_ui_icon(ui, &(optics_ui_icon_opts){
                           .id = open ? OPTICS_UI_ICON_CHEVRON_UP : OPTICS_UI_ICON_CHEVRON_DOWN,
                           .size = 14.0f,
                       });
    optics_ui_pressable_end(ui);

    /* A dedicated state node: node state is one slot per node, so it never
     * shares the trigger's (ADR-0188 patterns convention). */
    optics_ui_node *sn = optics_ui__store_touch(ui, optics_ui_current_id(ui, "state"));
    combobox_state *st =
        sn ? (combobox_state *)optics_ui_node_state(sn, sizeof(combobox_state), nullptr) : nullptr;
    if (st && (!st->init || st->highlight < -1 || st->highlight >= (int32_t)opts->item_count)) {
        st->highlight = sel;
        st->init = true;
    }

    /* Keyboard while open: the trigger keeps focus, so the list does not need
     * its own focusable rows. */
    int32_t activated = -1;
    if (open) {
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            const optics_ui_key_event ev = ui->input.keys[k];
            if (!ev.pressed)
                continue;
            if (ev.key == OPTICS_UI_KEY_DOWN && st) {
                st->highlight = combobox_next(opts->items, opts->item_count,
                                              st->highlight < 0 ? -1 : st->highlight, 1);
                optics_ui_consume_key(ui, OPTICS_UI_KEY_DOWN);
            } else if (ev.key == OPTICS_UI_KEY_UP && st) {
                st->highlight = combobox_next(
                    opts->items, opts->item_count,
                    st->highlight < 0 ? (int32_t)opts->item_count : st->highlight, -1);
                optics_ui_consume_key(ui, OPTICS_UI_KEY_UP);
            } else if (ev.key == OPTICS_UI_KEY_RETURN || ev.key == ' ') {
                if (st && st->highlight >= 0 && st->highlight < (int32_t)opts->item_count &&
                    !opts->items[st->highlight].disabled) {
                    activated = st->highlight;
                }
                optics_ui_consume_key(ui, ev.key);
            }
        }
    }

    if (trigger.clicked) {
        if (open) {
            optics_ui_place_close(ui, popup_id);
        } else {
            optics_ui_place_open(ui, popup_id);
            /* Opening starts the keyboard at the current choice, not at
             * wherever the pointer last hovered. */
            if (st)
                st->highlight = sel;
        }
        open = !open;
    }

    bool changed = false;
    if (activated >= 0) {
        changed = *opts->selected != activated;
        *opts->selected = activated;
        optics_ui_place_close(ui, popup_id);
    }

    if (open) {
        const optics_gfx_rect anchor = {trigger.rect.x, trigger.rect.y + trigger.rect.h, popup_w,
                                        0.0f};
        const float popup_r =
            (ui->theme.corner_radius > 0.0f ? ui->theme.corner_radius : 6.0f) + 2.0f;
        const float row_r = fmaxf(popup_r - 4.0f, 2.0f);
        const optics_gfx_color hot_bg = optics_ui__row_highlight_bg(&ui->theme);
        if (optics_ui_place_begin(
                ui, &(optics_ui_place_opts){
                        .band = OPTICS_UI_BAND_POPUP,
                        /* EXACT, not ANCHORED: a zero-height anchor would let
                         * the placement centered-mode put the list on top of
                         * the trigger (and the pointer) instead of below it. */
                        .mode = OPTICS_UI_PLACE_EXACT,
                        .rect = anchor,
                        .transient = true,
                        .interactive = true,
                        .layout = {.box = {.id = popup_id, .width = popup_w},
                                   .bg = ui->theme.color_surface_elevated,
                                   .border = ui->theme.color_border,
                                   .border_width = ui->theme.border_width,
                                   .corner_radii = optics_gfx_corner_radii_uniform(popup_r),
                                   .shadow = ui->theme.shadow_overlay,
                                   .padding = optics_ui_insets_all(4.0f),
                                   .gap = 2.0f}})) {
            optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_MENU,
                                      popup_id, nullptr, 0);
            int32_t picked = -1;
            for (uint32_t i = 0; i < opts->item_count; i++) {
                const optics_ui_combobox_item *it = &opts->items[i];
                char item_id[32];
                snprintf(item_id, sizeof item_id, "cb_%u", i);
                const bool hot = st && st->highlight == (int32_t)i;
                optics_ui_response r = optics_ui_pressable_begin(
                    ui, &(optics_ui_pressable_opts){
                            .label = it->label ? it->label : item_id,
                            /* Arrow keys walk the list; Tab does not enter it. */
                            .skip_tab = true,
                            .layout = {.box = {.id = item_id,
                                               .width = popup_w - 8.0f,
                                               .height = item_h,
                                               .disabled = it->disabled},
                                       .gap = 6.0f,
                                       .padding = optics_ui_insets_xy(8.0f, 4.0f),
                                       .bg = (hot && !it->disabled) ? hot_bg : (optics_gfx_color){},
                                       .corner_radii = optics_gfx_corner_radii_uniform(row_r),
                                       .cross = OPTICS_UI_CENTER}});
                /* A combobox row is both a menu item and the current choice. */
                optics_ui__node_retag(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_MENUITEM,
                                      it->label, sel == (int32_t)i ? OPTICS_UI_A11Y_SELECTED : 0u);
                if (r.hovered && st && !it->disabled)
                    st->highlight = (int32_t)i;
                if (it->icon != OPTICS_UI_ICON_NONE)
                    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = it->icon, .size = 14.0f});
                optics_ui_label_opts lbl = {
                    .box = {.flex = 1.0f},
                    .text = it->label ? it->label : "",
                };
                if (it->disabled) {
                    lbl.box.style.fields = OPTICS_UI_STYLE_FG;
                    lbl.box.style.fg = ui->theme.color_disabled;
                }
                optics_ui_label(ui, &lbl);
                if (sel == (int32_t)i)
                    optics_ui_icon(
                        ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHECK, .size = 14.0f});
                optics_ui_pressable_end(ui);
                if (r.clicked && !it->disabled)
                    picked = (int32_t)i;
            }
            optics_ui_place_end(ui);

            if (picked >= 0) {
                changed = *opts->selected != picked;
                *opts->selected = picked;
                optics_ui_place_close(ui, popup_id);
            }
        }
    }

    out.id = trigger.id;
    out.trigger = trigger.rect;
    out.open = optics_ui_place_is_open(ui, popup_id);
    out.changed = changed;
    optics_ui_pop_id(ui);
    return out;
}
