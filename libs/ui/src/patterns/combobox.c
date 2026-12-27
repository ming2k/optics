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

/* The search field and results share a single inset popup surface. */
static const float search_inset = 8.0f;
static const float search_gap = 6.0f;
static const float search_clearance = 6.0f;

typedef struct search_state {
    bool keyboard;
    optics_gfx_point pointer;
    char query[256];
    optics_ui_id field;
    int32_t highlight;
} search_state;

typedef struct result_window {
    uint32_t *rows;
    uint32_t first, end;
    float tail, target;
    bool scrolling;
} result_window;

/* Begin a virtual result list. Scroll offsets are resolved in the popup's
 * scope, before entering and after leaving the scroll node. */
static int32_t search_begin(optics_ui *ui, const optics_ui_search_select_opts *search,
                            optics_gfx_rect anchor, float width, float row_h, bool opening,
                            search_state *state, result_window *list) {
    const optics_ui_combobox_opts *opts = &search->combo;
    const float available = fmaxf(anchor.y, ui->input.display_size.y - anchor.y - anchor.h);
    uint32_t *rows = list->rows;
    if (opening) {
        state->query[0] = 0;
        state->highlight = *opts->selected;
        state->field = optics_ui_current_id(ui, "query");
        state->keyboard = ui->focus_visible;
        state->pointer = ui->input.cursor;
        optics_ui_set_focus(ui, state->field);
        ui->focus_visible = state->keyboard;
    }
    int dir = 0;
    if (!opening && optics_ui_focused(ui, state->field) && !ui->input.preedit_utf8[0]) {
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            optics_ui_key_event ev = ui->input.keys[k];
            if (!ui->key_consumed[k] && ev.pressed &&
                (ev.key == OPTICS_UI_KEY_UP || ev.key == OPTICS_UI_KEY_DOWN)) {
                dir = ev.key == OPTICS_UI_KEY_DOWN ? 1 : -1;
                optics_ui_consume_key(ui, ev.key);
            }
        }
    }
    if (state->pointer.x != ui->input.cursor.x || state->pointer.y != ui->input.cursor.y) {
        state->pointer = ui->input.cursor;
        state->keyboard = false;
    }
    /* Pointer-opened searches already show the caret inside a distinct well.
     * Preserve the keyboard ring and high-contrast field borders. */
    const float ring = ui->theme.focus_ring_width;
    const bool quiet = !ui->focus_visible && (ui->theme.color_border >> 24) == 0;
    if (quiet)
        ui->theme.focus_ring_width = 0.0f;
    const float query_h = optics_ui__control_height(ui, 32.0f);
    optics_ui_response edit = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){
                .box = {.id = "query",
                        .width = width,
                        .height = query_h,
                        .style = {.fields = OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_BORDER_WIDTH,
                                  .bg = ui->theme.color_surface_sunken,
                                  .border_width = quiet ? 0.0f : ui->theme.border_width}},
                .buf = state->query,
                .cap = sizeof state->query,
                .placeholder = search->search_hint,
                .leading_icon = search->search_icon,
                .submit_on_enter = true,
            });

    ui->theme.focus_ring_width = ring;
    if (edit.changed || dir)
        state->keyboard = true;
    uint32_t count = 0;
    int32_t pos = -1, first_enabled = -1;
    for (uint32_t i = 0; i < opts->item_count; i++) {
        const optics_ui_combobox_item *item = &opts->items[i];
        if (!optics_ui__filter_matches(item->label, state->query))
            continue;
        if (!item->disabled) {
            if ((int32_t)i == state->highlight)
                pos = (int32_t)count;
            if (first_enabled < 0)
                first_enabled = (int32_t)count;
        }
        rows[count++] = i;
    }
    if (edit.changed || pos < 0)
        pos = first_enabled;
    if (dir && pos >= 0) {
        do {
            pos = (pos + dir + (int32_t)count) % (int32_t)count;
        } while (opts->items[rows[pos]].disabled);
    }
    state->highlight = pos < 0 ? -1 : (int32_t)rows[pos];
    /* Keep the field stationary as the filter narrows, including above its
     * owner. An odd number of whole rows centers the initial selection. */
    const float capacity =
        fmaxf(1.0f, floorf((available - query_h - 2.0f * search_inset - search_gap) / row_h));
    const float height = row_h * fminf(capacity, fminf(5.0f, (float)opts->item_count));
    float offset = 0;
    (void)optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "results", .out_y = &offset});
    float y = offset;
    if (opening || edit.changed)
        y = ((float)pos - floorf((height / row_h - 1.0f) * 0.5f)) * row_h;
    else if (dir)
        y = fminf((float)pos * row_h, fmaxf(y, (float)(pos + 1) * row_h - height));
    y = fmaxf(0, fminf(y, (float)count * row_h - height));
    const optics_ui_id results = optics_ui_current_id(ui, "results");
    list->scrolling = optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "results", .width = width, .height = height}});
    if (!list->scrolling) {
        list->end = 0;
        return -1;
    }
    /* Convert wheel detents to whole rows only for this viewport. Leave
     * touchpad pixels untouched. Plan the slice for the post-scroll frame,
     * including scrollbar drags and jumps larger than the overscan. */
    const optics_ui_node *scroll = optics_ui__open_container(ui);
    if (!(dir || opening || edit.changed)) {
        y = scroll->scroll_y;
        if (ui->scroll_hot_id == results) {
            ui->input.scroll_pixels_y += ui->input.scroll_y * row_h;
            ui->input.scroll_y = 0.0f;
            y -= ui->input.scroll_pixels_y;
        }
        y = fmaxf(0.0f, fminf(y, (float)count * row_h - height));
    }
    const optics_ui_virtual_grid_plan plan =
        optics_ui_virtual_grid_calc(&(optics_ui_virtual_grid_calc_opts){.available_width = width,
                                                                        .viewport_height = height,
                                                                        .scroll_y = y,
                                                                        .total_items = count,
                                                                        .min_col_width = width,
                                                                        .max_col_width = width,
                                                                        .item_height = row_h,
                                                                        .overscan_rows = 2});
    list->target = (dir || opening || edit.changed) ? y : -1;
    list->first = plan.visible_row_start;
    list->end = plan.visible_row_end;
    list->tail = plan.bottom_padding;
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = width}});
    if (plan.top_padding > 0)
        optics_ui_spacer(ui, plan.top_padding);
    if (!count)
        optics_ui_label(
            ui, &(optics_ui_label_opts){.text = search->empty_text, .box = {.height = row_h}});
    return edit.submitted && !opening ? state->highlight : -1;
}

static optics_ui_combobox_result combo(optics_ui *ui, const optics_ui_combobox_opts *opts,
                                       const optics_ui_search_select_opts *search) {
    optics_ui_combobox_result out = {};
    if (!ui || !opts || !opts->items || opts->item_count == 0 || opts->item_count > INT32_MAX / 2 ||
        !opts->selected)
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
    float popup_w = opts->popup_width > 0.0f ? opts->popup_width : trigger_w;
    if (search)
        popup_w = fmaxf(40, fminf(popup_w, ui->input.display_size.x));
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
    optics_ui__node_retag(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_DISCLOSURE,
                          search && search->label ? search->label : shown,
                          open ? OPTICS_UI_A11Y_EXPANDED : 0u);
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.flex = 1.0f},
                                                .text = shown,
                                                .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS});
    optics_ui_icon(ui, &(optics_ui_icon_opts){
                           .id = open ? OPTICS_UI_ICON_CHEVRON_UP : OPTICS_UI_ICON_CHEVRON_DOWN,
                           .size = 14.0f,
                       });
    optics_ui_pressable_end(ui);

    /* A dedicated state node: node state is one slot per node, so it never
     * shares the trigger's (ADR-0188 patterns convention). */
    optics_ui_node *sn =
        search ? nullptr : optics_ui__store_touch(ui, optics_ui_current_id(ui, "state"));
    combobox_state *st =
        sn ? (combobox_state *)optics_ui_node_state(sn, sizeof(combobox_state), nullptr) : nullptr;
    if (st && (!st->init || st->highlight < -1 || st->highlight >= (int32_t)opts->item_count)) {
        st->highlight = sel;
        st->init = true;
    }

    /* Keyboard while open: the trigger keeps focus, so the list does not need
     * its own focusable rows. */
    int32_t activated = -1;
    if (open && !search) {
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

    bool opening = trigger.clicked && !open;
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

    search_state *filter = nullptr;
    result_window list = {.end = opts->item_count};
    if (open && search) {
        optics_ui_node *node = optics_ui__store_touch(ui, optics_ui_current_id(ui, "filter"));
        filter = node ? optics_ui_node_state(node, sizeof(search_state), nullptr) : nullptr;
        if (filter && !opening && optics_ui_focused(ui, filter->field)) {
            for (uint32_t k = 0; k < ui->input.key_count; k++) {
                const optics_ui_key_event ev = ui->input.keys[k];
                if (!ev.pressed || ui->key_consumed[k])
                    continue;
                if (ev.key == OPTICS_UI_KEY_ESCAPE || ev.key == OPTICS_UI_KEY_TAB) {
                    optics_ui_place_close(ui, popup_id);
                    optics_ui_set_focus(ui, trigger.id);
                    if (ev.key == OPTICS_UI_KEY_ESCAPE)
                        optics_ui_consume_key(ui, ev.key);
                    open = false;
                    break;
                }
            }
        }
        list.rows =
            optics_gfx_arena_alloc(&ui->arena, (size_t)opts->item_count * sizeof *list.rows);
        if (!filter || !list.rows) {
            optics_ui_place_close(ui, popup_id);
            open = false;
        }
    }
    if (open) {
        const float inset = search ? search_inset : 4.0f;
        const float popup_r = (ui->theme.corner_radius > 0.0f ? ui->theme.corner_radius : 6.0f) +
                              (search ? 6.0f : 2.0f);
        const float row_r = fmaxf(popup_r - inset, 2.0f);
        optics_gfx_rect anchor = trigger.rect;
        if (search) {
            anchor.y -= search_clearance;
            anchor.h += 2.0f * search_clearance;
        }
        const optics_gfx_color hot_bg = optics_ui__row_highlight_bg(&ui->theme);
        if (optics_ui_place_begin(
                ui, &(optics_ui_place_opts){
                        .band = OPTICS_UI_BAND_POPUP,
                        /* The trigger owns the popup through mouse release. Its
                         * bounds also let placement flip above when needed. */
                        .mode = OPTICS_UI_PLACE_ANCHORED,
                        .rect = anchor,
                        .transient = true,
                        .interactive = true,
                        .layout = {.box = {.id = popup_id, .width = popup_w},
                                   .bg = ui->theme.color_surface_elevated,
                                   .border = ui->theme.color_border,
                                   .border_width = ui->theme.border_width,
                                   .corner_radii = optics_gfx_corner_radii_uniform(popup_r),
                                   .shadow = ui->theme.shadow_overlay,
                                   .padding = optics_ui_insets_all(inset),
                                   .gap = search ? search_gap : 2.0f}})) {
            optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_MENU,
                                      popup_id, nullptr, 0);
            int32_t picked = -1;
            if (search)
                picked = search_begin(ui, search, anchor, popup_w - 2.0f * inset, item_h, opening,
                                      filter, &list);
            for (uint32_t row = list.first; row < list.end; row++) {
                uint32_t i = list.rows ? list.rows[row] : row;
                const optics_ui_combobox_item *it = &opts->items[i];
                char item_id[32];
                snprintf(item_id, sizeof item_id, "cb_%u", i);
                const bool hot = filter ? filter->keyboard && filter->highlight == (int32_t)i
                                        : st && st->highlight == (int32_t)i;
                optics_ui_response r = optics_ui_pressable_begin(
                    ui,
                    &(optics_ui_pressable_opts){
                        .label = it->label ? it->label : item_id,
                        /* Arrow keys walk the list; Tab does not enter it. */
                        .skip_tab = true,
                        .layout = {.box = {.id = item_id,
                                           .width = popup_w - 2.0f * inset - (search ? 8.0f : 0.0f),
                                           .height = item_h,
                                           .disabled = it->disabled},
                                   .gap = 6.0f,
                                   .padding = optics_ui_insets_xy(search ? pad_x : 8.0f, 4.0f),
                                   .bg = (hot && !it->disabled) ? hot_bg : (optics_gfx_color){},
                                   .corner_radii = optics_gfx_corner_radii_uniform(row_r),
                                   .cross = OPTICS_UI_CENTER}});
                /* A combobox row is both a menu item and the current choice. */
                optics_ui__node_retag(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_MENUITEM,
                                      it->label, sel == (int32_t)i ? OPTICS_UI_A11Y_SELECTED : 0u);
                if (r.hovered && st && !it->disabled)
                    st->highlight = (int32_t)i;
                if (!search && it->icon != OPTICS_UI_ICON_NONE)
                    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = it->icon, .size = 14.0f});
                optics_ui_label_opts lbl = {
                    .box = {.flex = 1.0f},
                    .text = it->label ? it->label : "",
                    .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                };
                if (it->disabled) {
                    lbl.box.style.fields = OPTICS_UI_STYLE_FG;
                    lbl.box.style.fg = ui->theme.color_disabled;
                }
                optics_ui_label(ui, &lbl);
                if (search && it->icon != OPTICS_UI_ICON_NONE)
                    optics_ui_icon(
                        ui, &(optics_ui_icon_opts){.id = it->icon, .size = item_h * (2.0f / 3.0f)});
                if (search && sel != (int32_t)i)
                    optics_ui_spacer(ui, 14.0f);
                if (sel == (int32_t)i)
                    optics_ui_icon(
                        ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHECK, .size = 14.0f});
                optics_ui_pressable_end(ui);
                if (r.clicked && !it->disabled)
                    picked = (int32_t)i;
            }
            if (list.scrolling) {
                if (list.tail > 0)
                    optics_ui_spacer(ui, list.tail);
                optics_ui_column_end(ui);
                optics_ui_scroll_end(ui);
                if (list.target >= 0)
                    optics_ui_scroll_to(
                        ui, &(optics_ui_scroll_to_opts){.id = "results", .y = list.target});
            }
            optics_ui_place_end(ui);

            if (picked >= 0) {
                changed = *opts->selected != picked;
                *opts->selected = picked;
                if (search)
                    optics_ui_set_focus(ui, trigger.id);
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

OPTICS_UI_API optics_ui_combobox_result optics_ui_combobox(optics_ui *ui,
                                                           const optics_ui_combobox_opts *opts) {
    return combo(ui, opts, nullptr);
}
OPTICS_UI_API optics_ui_combobox_result
optics_ui_search_select(optics_ui *ui, const optics_ui_search_select_opts *opts) {
    return combo(ui, opts ? &opts->combo : nullptr, opts);
}
