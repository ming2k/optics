/* palette.c — modal command palette over a host-owned command table (ADR-0188). */

#include "../internal.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <stdio.h>
#include <string.h>

#define PALETTE_ROW_H 30.0f
#define PALETTE_MAX_VISIBLE 128

typedef struct palette_state {
    int32_t highlight;
    int32_t last_highlight; /* the row last scrolled into view */
    uint32_t query_hash;
    bool seeded;
} palette_state;

static uint32_t palette_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint8_t)*s;
        h *= 16777619u;
    }
    return h;
}

static char palette_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/* Case-insensitive substring match over bytes. Non-ASCII compares byte-wise,
 * which is exact for unchanged bytes and never splits a cluster: a match is a
 * whole-byte run, and the filter only decides visibility. */
bool optics_ui__filter_matches(const char *label, const char *query) {
    if (!query || !query[0])
        return true;
    if (!label)
        return false;
    const size_t qn = strlen(query);
    for (const char *p = label; *p; p++) {
        size_t i = 0;
        while (i < qn && p[i] && palette_lower(p[i]) == palette_lower(query[i]))
            i++;
        if (i == qn)
            return true;
    }
    return false;
}

/* First visible command that can be activated, or -1. */
static int32_t palette_first_enabled(const optics_ui_palette_opts *opts, const int32_t *visible,
                                     uint32_t visible_count) {
    for (uint32_t i = 0; i < visible_count; i++)
        if (!opts->commands[visible[i]].disabled)
            return visible[i];
    return -1;
}

OPTICS_UI_API optics_ui_palette_result optics_ui_palette(optics_ui *ui,
                                                         const optics_ui_palette_opts *opts) {
    optics_ui_palette_result out = {.activated = -1};
    if (!ui || !opts || !opts->open || !opts->query || !opts->commands || opts->command_count == 0)
        return out;
    if (!*opts->open)
        return out;

    optics_ui_push_id(ui, opts->id ? opts->id : "palette");
    optics_ui_id state_id = optics_ui_current_id(ui, "state");
    optics_ui_node *state_node = optics_ui__store_touch(ui, state_id);
    palette_state *st =
        state_node
            ? (palette_state *)optics_ui_node_state(state_node, sizeof(palette_state), nullptr)
            : nullptr;

    /* Filter once per frame; the list is what the keyboard moves through. */
    int32_t visible[PALETTE_MAX_VISIBLE];
    uint32_t visible_count = 0;
    for (uint32_t i = 0; i < opts->command_count && visible_count < PALETTE_MAX_VISIBLE; i++) {
        if (optics_ui__filter_matches(opts->commands[i].label, opts->query))
            visible[visible_count++] = (int32_t)i;
    }

    if (st) {
        const uint32_t qh = palette_hash(opts->query);
        if (!st->seeded || qh != st->query_hash) {
            /* A new query starts at the first selectable match. */
            st->query_hash = qh;
            st->seeded = true;
            st->last_highlight = -1;
            st->highlight = palette_first_enabled(opts, visible, visible_count);
        }
        if (st->highlight >= 0) {
            bool still_visible = false;
            for (uint32_t i = 0; i < visible_count; i++)
                still_visible |= visible[i] == st->highlight;
            if (!still_visible)
                st->highlight = palette_first_enabled(opts, visible, visible_count);
        }
    }

    const float width = opts->width > 0.0f ? opts->width : 520.0f;
    const float max_h = opts->max_height > 0.0f ? opts->max_height : 360.0f;
    const optics_gfx_point display = ui->input.display_size;
    const optics_gfx_rect panel = {
        .x = (display.x - width) * 0.5f,
        .y = display.y * 0.12f,
        .w = width,
        .h = max_h,
    };

    /* Keys are handled before the query field is built: Return/Escape belong
     * to the palette, and Up/Down must move the list, not the caret. */
    if (st) {
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            const optics_ui_key_event ev = ui->input.keys[k];
            if (!ev.pressed)
                continue;
            if (ev.key == OPTICS_UI_KEY_DOWN || ev.key == OPTICS_UI_KEY_UP) {
                const int32_t dir = ev.key == OPTICS_UI_KEY_DOWN ? 1 : -1;
                int32_t pos = -1;
                for (uint32_t i = 0; i < visible_count; i++)
                    if (visible[i] == st->highlight)
                        pos = (int32_t)i;
                /* pos == -1 (nothing highlighted): Down starts at the first row,
                 * Up at the last, so both keys behave like a fresh focus. */
                const int32_t start = pos >= 0 ? pos : (dir > 0 ? -1 : 0);
                for (uint32_t step = 1; step <= visible_count; step++) {
                    int32_t np = start + dir * (int32_t)step;
                    np %= (int32_t)visible_count;
                    if (np < 0)
                        np += (int32_t)visible_count;
                    if (!opts->commands[visible[np]].disabled) {
                        st->highlight = visible[np];
                        break;
                    }
                }
                optics_ui_consume_key(ui, ev.key);
            } else if (ev.key == OPTICS_UI_KEY_RETURN) {
                if (st->highlight >= 0 && st->highlight < (int32_t)opts->command_count &&
                    !opts->commands[st->highlight].disabled) {
                    out.activated = st->highlight;
                    *opts->open = false;
                }
                optics_ui_consume_key(ui, OPTICS_UI_KEY_RETURN);
            } else if (ev.key == OPTICS_UI_KEY_ESCAPE) {
                *opts->open = false;
                optics_ui_consume_key(ui, OPTICS_UI_KEY_ESCAPE);
            }
        }
    }

    const float base_r = ui->theme.corner_radius > 0.0f ? ui->theme.corner_radius : 6.0f;
    const optics_gfx_color hot_bg = optics_ui__row_highlight_bg(&ui->theme);
    if (optics_ui_place_begin(
            ui, &(optics_ui_place_opts){
                    .band = OPTICS_UI_BAND_MODAL,
                    .mode = OPTICS_UI_PLACE_EXACT,
                    .rect = panel,
                    .interactive = true,
                    .layout = {.box = {.id = "panel", .width = width, .flex = 1.0f},
                               .gap = 6.0f,
                               .padding = optics_ui_insets_all(10.0f),
                               .bg = ui->theme.color_surface_elevated,
                               .border = ui->theme.color_border,
                               .border_width = ui->theme.border_width,
                               .corner_radii = optics_gfx_corner_radii_uniform(base_r + 4.0f),
                               .shadow = ui->theme.shadow_overlay}})) {
        /* A modal search surface is a dialog (ADR-0035): focus is trapped in it
         * (modal_tab_lo/hi above) and assistive technology should announce it as
         * one, not as an anonymous panel. */
        optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_DIALOG,
                                  opts->label ? opts->label : "Command palette", nullptr, 0);
        const float query_h = optics_ui__control_height(ui, 34.0f);
        const float row_h = optics_ui__control_height(ui, PALETTE_ROW_H);
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){
                    .box = {.id = "query", .width = width - 20.0f, .height = query_h},
                    .buf = opts->query,
                    .cap = opts->query_cap,
                    .placeholder = opts->placeholder ? opts->placeholder : "Type a command…",
                    .select_all_on_focus = false,
                });
        const optics_ui_id qid = optics_ui_current_id(ui, "query");
        if (!optics_ui_focused(ui, qid))
            optics_ui_set_focus(ui, qid);

        optics_ui_separator(ui, nullptr);

        const float raw_list_h = max_h - (query_h + 62.0f);
        const float list_h = raw_list_h > row_h ? raw_list_h : row_h;
        if (optics_ui_scroll_begin(
                ui, &(optics_ui_scroll_opts){.box = {.id = "list", .height = list_h}})) {
            if (visible_count == 0) {
                optics_ui_label(
                    ui, &(optics_ui_label_opts){
                            .text = opts->empty_text ? opts->empty_text : "No matching commands",
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG,
                                              .fg = ui->theme.color_disabled}},
                        });
            }
            /* Keep the highlighted row inside the viewport when it moves. */
            if (st && st->highlight != st->last_highlight) {
                int32_t row = -1;
                for (uint32_t i = 0; i < visible_count; i++)
                    if (visible[i] == st->highlight)
                        row = (int32_t)i;
                if (row >= 0) {
                    const float view_h = list_h > row_h ? list_h : row_h;
                    float y = (float)row * row_h - (view_h - row_h) * 0.5f;
                    if (y < 0.0f)
                        y = 0.0f;
                    optics_ui_scroll_to(ui, &(optics_ui_scroll_to_opts){.id = "list", .y = y});
                }
                st->last_highlight = st->highlight;
            }

            for (uint32_t i = 0; i < visible_count; i++) {
                const int32_t ci = visible[i];
                const optics_ui_palette_command *cmd = &opts->commands[ci];
                char row_id[32];
                snprintf(row_id, sizeof row_id, "cmd_%d", ci);
                const bool hot = st && st->highlight == ci;
                optics_ui_response r = optics_ui_pressable_begin(
                    ui,
                    &(optics_ui_pressable_opts){
                        .label = cmd->label ? cmd->label : row_id,
                        /* The list is arrow-key driven; Tab stays on the query. */
                        .skip_tab = true,
                        .layout = {.box = {.id = row_id,
                                           .width = width - 24.0f,
                                           .height = row_h,
                                           .disabled = cmd->disabled},
                                   .gap = 8.0f,
                                   .padding = optics_ui_insets_xy(10.0f, 4.0f),
                                   .bg = (hot && !cmd->disabled) ? hot_bg : (optics_gfx_color){},
                                   .corner_radii = optics_gfx_corner_radii_uniform(base_r),
                                   .cross = OPTICS_UI_CENTER}});
                if (r.hovered && st && !cmd->disabled)
                    st->highlight = ci;
                if (cmd->icon != OPTICS_UI_ICON_NONE)
                    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = cmd->icon, .size = 14.0f});
                optics_ui_label_opts lbl = {
                    .box = {.flex = 1.0f},
                    .text = cmd->label ? cmd->label : "",
                };
                if (cmd->disabled) {
                    lbl.box.style.fields = OPTICS_UI_STYLE_FG;
                    lbl.box.style.fg = ui->theme.color_disabled;
                }
                optics_ui_label(ui, &lbl);
                if (cmd->hint && cmd->hint[0])
                    optics_ui_label(ui, &(optics_ui_label_opts){
                                            .size = 11.0f,
                                            .text = cmd->hint,
                                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG,
                                                              .fg = ui->theme.color_disabled}},
                                        });
                optics_ui_pressable_end(ui);
                if (r.clicked && !cmd->disabled) {
                    out.activated = ci;
                    *opts->open = false;
                }
            }
            optics_ui_scroll_end(ui);
        }
        optics_ui_place_end(ui);
    }

    if (opts->highlight)
        *opts->highlight = st ? st->highlight : -1;
    optics_ui_pop_id(ui);

    out.open = *opts->open;
    out.visible_count = visible_count;
    return out;
}
