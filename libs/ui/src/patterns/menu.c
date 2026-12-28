/* menu.c — cascading popup menu and menubar pattern (ADR-0188). */

#include "../internal.h"
#include "../layout/scroll.h"
#include "../render/drawlist.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <stdio.h>

typedef struct popup_menu_state {
    uint64_t frame, session;
    int32_t focused, branch, hover;
    float dwell, grace;
    bool keyboard;
    optics_gfx_point cursor, origin;
    optics_gfx_rect child;
} popup_menu_state;

static constexpr unsigned MENU_DEPTH_LIMIT = 16;
static constexpr int32_t MENU_BACK = -2;
static constexpr int32_t MENU_IDLE = -1;
static const float panel_padding = 4, row_gap = 2;
static const float dwell_seconds = 0.2f;
static const float aim_seconds = 0.3f;

/* Bound the grace period even if the pointer stops inside the triangle.
 * The signed ratio mirrors the corridor for a left-flipped child. */
static bool aiming(const popup_menu_state *s, optics_gfx_point p) {
    optics_gfx_rect r = s->child;
    float edge = r.x > s->origin.x ? r.x : r.x + r.w;
    float dx = edge - s->origin.x;
    if (r.h <= 0 || dx == 0)
        return false;
    float t = (p.x - s->origin.x) / dx;
    return t > 0 && t <= 1 && p.y >= s->origin.y + t * (r.y - s->origin.y) &&
           p.y <= s->origin.y + t * (r.y + r.h - s->origin.y);
}

static bool selectable(const optics_ui_menu_item *it) {
    return !it->disabled && !it->is_separator;
}

/* Only the innermost visible level handles keyboard input. */
static int32_t menu_keys(optics_ui *ui, popup_menu_state *state, const optics_ui_menu_item *items,
                         int32_t start, int32_t end, unsigned depth, bool *navigate) {
    int32_t activated = MENU_IDLE;
    for (uint32_t k = 0; k < ui->input.key_count; k++) {
        optics_ui_key_event ev = ui->input.keys[k];
        if (!ev.pressed || ui->key_consumed[k])
            continue;
        if (ev.key == OPTICS_UI_KEY_ESCAPE || (depth && ev.key == OPTICS_UI_KEY_LEFT)) {
            optics_ui_consume_key(ui, ev.key);
            ui->anim_pending = true;
            return MENU_BACK;
        }
        if (ev.key == OPTICS_UI_KEY_DOWN || ev.key == OPTICS_UI_KEY_UP) {
            int dir = ev.key == OPTICS_UI_KEY_DOWN ? 1 : -1;
            int32_t next = state->focused < 0 ? (dir > 0 ? end - 1 : start) : state->focused;
            for (int32_t step = start; step < end; ++step) {
                next += dir;
                if (next >= end)
                    next = start;
                if (next < start)
                    next = end - 1;
                if (selectable(&items[next])) {
                    state->focused = next;
                    break;
                }
            }
            *navigate = true;
        } else if (ev.key == OPTICS_UI_KEY_RETURN || ev.key == OPTICS_UI_KEY_RIGHT) {
            if (state->focused < 0)
                continue;
            if (items[state->focused].child_count)
                state->branch = state->focused;
            else if (ev.key == OPTICS_UI_KEY_RETURN)
                activated = state->focused;
            optics_ui_consume_key(ui, ev.key);
            break;
        } else
            continue;
        optics_ui_consume_key(ui, ev.key);
    }
    return activated;
}

static int32_t menu_pointer(optics_ui *ui, popup_menu_state *state, const optics_ui_menu_item *it,
                            int32_t i, optics_ui_response r, bool moved, bool navigate,
                            int32_t *hovered) {
    const float dt = fmaxf(0, ui->input.dt_seconds);
    const optics_gfx_point cursor = ui->input.cursor;
    if (r.hovered && !it->disabled) {
        *hovered = i;
        bool entering = state->hover != i;
        if (entering)
            state->dwell = 0;
        if (state->keyboard && !r.clicked)
            return MENU_IDLE;
        if (state->branch >= 0 && state->branch != i && aiming(state, cursor) &&
            state->grace < aim_seconds && !r.clicked) {
            state->grace += dt;
            ui->anim_pending = true;
        } else if (!navigate && (moved || entering || r.clicked || state->grace > 0)) {
            if (state->branch != i)
                state->branch = -1;
            if (state->focused != i)
                ui->anim_pending = true;
            state->focused = i;
            state->origin = cursor;
            state->grace = 0;
        }
        if (it->child_count && state->focused == i && state->branch < 0 && state->dwell >= 0) {
            if (!entering)
                state->dwell += dt;
            if (state->dwell >= dwell_seconds)
                state->branch = i;
            else
                ui->anim_pending = true;
        }
    }
    if (r.clicked && !it->disabled) {
        if (it->child_count)
            state->branch = state->focused = i;
        else
            return i;
    }
    return MENU_IDLE;
}

static int32_t menu_level(optics_ui *ui, const optics_ui_menu_opts *opts, const char *menu_id,
                          int32_t start, int32_t end, unsigned depth, optics_ui_node *anchor,
                          bool opening, bool keyboard) {
    const optics_ui_menu_item *items = opts->items;
    const optics_gfx_rect anchor_rect = depth ? (optics_gfx_rect){} : opts->anchor;
    float menu_w = (opts->width > 0.0f) ? opts->width : 180.0f;
    float item_h =
        (opts->item_height > 0.0f) ? opts->item_height : optics_ui__control_height(ui, 28.0f);

    menu_w = fminf(menu_w, fmaxf(1, ui->input.display_size.x));
    const float popup_r = (ui->theme.corner_radius > 0.0f ? ui->theme.corner_radius : 6.0f) + 2.0f;
    const float row_r = fmaxf(popup_r - 4.0f, 2.0f);
    const optics_ui_style style = optics_ui__style_scope_merged(ui);
    const optics_gfx_color hot_bg = (style.fields & OPTICS_UI_STYLE_BG_HOVER)
                                        ? style.bg_hover
                                        : optics_ui__row_highlight_bg(&ui->theme);
    const optics_gfx_color pressed_bg =
        (style.fields & OPTICS_UI_STYLE_BG_PRESSED) ? style.bg_pressed : ui->theme.color_active;

    optics_ui_place_opts place_opts = {.band = OPTICS_UI_BAND_POPUP,
                                       .mode = OPTICS_UI_PLACE_ANCHORED,
                                       .rect = anchor_rect,
                                       .transient = depth == 0,
                                       .interactive = true,
                                       .layout = {
                                           .box = {.id = menu_id, .width = menu_w},
                                           .bg = ui->theme.color_surface_elevated,
                                           /* The outline follows the theme hairline token: a
                                            * borderless theme (border_width 0) separates the menu
                                            * by its shadow alone. */
                                           .border = ui->theme.color_border,
                                           .border_width = ui->theme.border_width,
                                           .corner_radii = optics_gfx_corner_radii_uniform(popup_r),
                                           .shadow = ui->theme.shadow_overlay,
                                           .padding = optics_ui_insets_all(panel_padding),
                                           .gap = row_gap,
                                       }};

    if (!optics_ui_place_begin(ui, &place_opts))
        return -1;

    /* A popup menu is a MENU owning MENUITEMs (ADR-0035): the roles exist for
     * exactly this widget, and until now nothing produced them, so a screen
     * reader saw a loose stack of anonymous buttons. */
    optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_MENU, menu_id,
                              nullptr, 0);

    optics_ui_node *panel = optics_ui__open_container(ui);
    panel->side_anchor = anchor;
    popup_menu_state *state = optics_ui_node_state(panel, sizeof *state, nullptr);
    if (!state) {
        optics_ui_place_end(ui);
        return -1;
    }
    optics_gfx_point cursor = ui->input.cursor;
    uint64_t session = 0;
    if (!depth) {
        for (uint32_t i = 0; i < ui->open_transient_count; ++i)
            if (ui->open_transients[i].id == panel->id)
                session = ui->open_transients[i].opened_frame;
    }
    opening =
        opening || session != state->session || !state->frame || state->frame + 1 != ui->frame;
    if (opening) {
        *state = (popup_menu_state){
            .focused = -1, .branch = -1, .hover = -1, .cursor = cursor, .keyboard = keyboard};
    }
    state->session = session;
    state->frame = ui->frame;
    const bool moved = state->cursor.x != cursor.x || state->cursor.y != cursor.y;
    state->cursor = cursor;
    if (moved)
        state->keyboard = false;
    if (state->focused < start || state->focused >= end || !selectable(&items[state->focused])) {
        state->focused = -1;
        if (depth)
            for (int32_t i = start; i < end; i++)
                if (selectable(&items[i])) {
                    state->focused = i;
                    break;
                }
    }
    if (state->branch != state->focused ||
        (state->branch >= 0 && !items[state->branch].child_count))
        state->branch = -1;
    int32_t activated = MENU_IDLE;
    bool navigate = false;
    const int32_t old_branch = state->branch;
    if (old_branch < 0) {
        activated = menu_keys(ui, state, items, start, end, depth, &navigate);
        if (activated == MENU_BACK) {
            optics_ui_place_end(ui);
            return MENU_BACK;
        }
    }
    if (navigate || state->branch != old_branch)
        state->keyboard = true;
    float total = -row_gap, target = 0;
    for (int32_t i = start; i < end; i++) {
        if (i == state->focused)
            target = total + row_gap;
        total += (items[i].is_separator ? 1 : item_h) + row_gap;
    }
    const float height = fmaxf(1, ui->input.display_size.y - 2 * panel_padding);
    const float width = fmaxf(1, menu_w - 2 * panel_padding);
    bool scroll = total > height;
    float row_width = width;
    int32_t first = start, limit = end;
    float offset = 0, tail = 0;
    if (scroll) {
        if (!optics_ui_scroll_begin(ui,
                                    &(optics_ui_scroll_opts){
                                        .box = {.id = "rows", .width = width, .height = height}})) {
            optics_ui_place_end(ui);
            return -1;
        }
        /* Stage only the visible rows and a row of overscan. The two
         * spacers include skipped separators and preserve the scroll extent. */
        if (navigate || opening) {
            offset = optics_ui__open_container(ui)->scroll_y;
            offset = fminf(target, fmaxf(offset, target + item_h - height));
        } else {
            offset = optics_ui__scroll_rows_y(ui, item_h + row_gap);
        }
        offset = fminf(total - height, fmaxf(0, offset));
        float head = 0;
        while (first < end) {
            float next = head + (items[first].is_separator ? 1 : item_h) + row_gap;
            if (next >= offset - item_h)
                break;
            head = next;
            ++first;
        }
        while (limit > first) {
            float next = tail + (items[limit - 1].is_separator ? 1 : item_h) + row_gap;
            if (total - next <= offset + height + item_h)
                break;
            tail = next;
            --limit;
        }
        row_width = fmaxf(1, width - optics_ui__scrollbar_reserve(&ui->theme));
        optics_ui_column_begin(
            ui, &(optics_ui_layout_opts){.box = {.width = row_width}, .gap = row_gap});
        if (head > 0)
            optics_ui_spacer(ui, head - row_gap);
    }
    int32_t hovered = -1;
    optics_ui_node *trigger = nullptr, *highlight = nullptr;
    for (int32_t i = first; i < limit; i++) {
        const optics_ui_menu_item *it = &items[i];
        if (it->is_separator) {
            optics_ui_separator(ui, &(optics_ui_separator_opts){
                                        .axis = OPTICS_UI_ROW,
                                        .thickness = 1.0f,
                                    });
            continue;
        }

        char item_id[32];
        snprintf(item_id, sizeof(item_id), "m_%d", i);

        optics_ui_response r = optics_ui_pressable_begin(
            ui, &(optics_ui_pressable_opts){
                    .label = it->label ? it->label : item_id,
                    /* Menu items are reached with the arrow keys, never with Tab:
                     * WAI-ARIA keeps the whole menu out of the tab sequence. */
                    .skip_tab = true,
                    .layout = {
                        .box =
                            {
                                .id = item_id,
                                .width = row_width,
                                .height = item_h,
                                .disabled = it->disabled,
                                /* The menu paints a single highlight after resolving aim. */
                                .style = {.fields = OPTICS_UI_STYLE_BG_HOVER |
                                                    OPTICS_UI_STYLE_BG_PRESSED},
                            },
                        .gap = 6.0f,
                        .padding = optics_ui_insets_xy(8.0f, 4.0f),
                        .corner_radii = optics_gfx_corner_radii_uniform(row_r),
                        .cross = OPTICS_UI_CENTER,
                    }});
        optics_ui_node *row = optics_ui__open_container(ui);
        int32_t clicked = menu_pointer(ui, state, it, i, r, moved, navigate, &hovered);
        if (clicked >= 0)
            activated = clicked;
        if (state->branch == i)
            trigger = row;
        if (state->focused == i && !it->disabled)
            highlight = row;
        optics_ui__node_retag(ui, row, OPTICS_UI_ROLE_MENUITEM, it->label,
                              (it->checked ? OPTICS_UI_A11Y_CHECKED : 0) |
                                  (state->branch == i ? OPTICS_UI_A11Y_EXPANDED : 0));

        if (it->icon != OPTICS_UI_ICON_NONE) {
            optics_ui_icon(ui, &(optics_ui_icon_opts){
                                   .id = it->icon,
                                   .size = 14.0f,
                               });
        }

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

        if (it->child_count || (it->shortcut && it->shortcut[0])) {
            optics_ui_label(ui, &(optics_ui_label_opts){
                                    .box =
                                        {
                                            .style =
                                                {
                                                    .fields = OPTICS_UI_STYLE_FG,
                                                    .fg = it->child_count && !it->disabled
                                                              ? ui->theme.color_fg
                                                              : ui->theme.color_disabled,
                                                },
                                        },
                                    .text = it->child_count ? "›" : it->shortcut,
                                });
        }

        optics_ui_pressable_end(ui);
    }
    /* Draw on the row node, behind its children. Defer until all hit tests
     * finish so a pointer move never lights both the old and new rows. */
    if (highlight && (state->keyboard || state->branch >= 0 || hovered == state->focused)) {
        optics_gfx_color fill = highlight->active_t > 0 && (pressed_bg >> 24)
                                    ? optics_ui__lerp_color(hot_bg, pressed_bg, highlight->active_t)
                                    : hot_bg;
        if (fill >> 24)
            optics_ui__drawlist_push(
                ui, highlight,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                     .color = fill,
                                     .corner_radii = optics_gfx_corner_radii_uniform(row_r)});
    }
    state->hover = hovered;
    if (scroll) {
        if (tail > 0)
            optics_ui_spacer(ui, tail - row_gap);
        optics_ui_column_end(ui);
        optics_ui_scroll_end(ui);
        if (navigate || opening)
            optics_ui_scroll_to(ui, &(optics_ui_scroll_to_opts){.id = "rows", .y = offset});
        if (!trigger)
            state->branch = -1;
    }
    /* The root owns the only transient slot. Child places live exactly as
     * long as their parent branch. A back action stops at this boundary. */
    if (state->branch >= 0 && trigger && activated < 0) {
        const optics_ui_menu_item *it = &items[state->branch];
        if (depth + 1 < MENU_DEPTH_LIMIT && it->child_start >= (uint32_t)end &&
            it->child_start < opts->item_count &&
            it->child_count <= opts->item_count - it->child_start) {
            char child_id[32];
            snprintf(child_id, sizeof child_id, "branch_%d", state->branch);
            int32_t result = menu_level(ui, opts, child_id, (int32_t)it->child_start,
                                        (int32_t)(it->child_start + it->child_count), depth + 1,
                                        trigger, old_branch != state->branch, state->keyboard);
            if (result == MENU_BACK) {
                state->branch = -1;
                state->dwell = -1;
                state->keyboard = true;
            } else {
                activated = result;
                optics_ui_node *child =
                    optics_ui__store_find(ui, optics_ui_current_id(ui, child_id));
                if (child && child->has_prev)
                    state->child = child->prev_rect;
                else
                    ui->anim_pending = true;
            }
        } else {
            state->branch = -1;
            state->dwell = -1;
        }
    }
    if (state->branch != old_branch)
        ui->anim_pending = true;
    optics_ui_place_end(ui);
    return activated;
}

int32_t optics_ui_popup_menu(optics_ui *ui, const optics_ui_menu_opts *opts) {
    if (!ui || !opts || !opts->id || !opts->items || !opts->item_count ||
        opts->item_count > INT32_MAX || opts->root_count > opts->item_count)
        return -1;
    int32_t result = menu_level(ui, opts, opts->id, 0,
                                (int32_t)(opts->root_count ? opts->root_count : opts->item_count),
                                0, nullptr, false, false);
    if (result == MENU_BACK || (result >= 0 && !opts->items[result].keep_open))
        optics_ui_place_close(ui, opts->id);
    return result < 0 ? -1 : result;
}

int32_t optics_ui_menubar(optics_ui *ui, const optics_ui_menubar_opts *opts) {
    if (!ui || !opts || !opts->items || opts->item_count == 0)
        return -1;
    const char *id_str = opts->id;
    const optics_ui_menubar_item *items = opts->items;
    uint32_t item_count = opts->item_count;
    optics_gfx_rect *out_anchor = opts->out_anchor;

    int32_t current_open = -1;
    for (uint32_t i = 0; i < item_count; i++) {
        if (items[i].menu_id && optics_ui_place_is_open(ui, items[i].menu_id)) {
            current_open = (int32_t)i;
            break;
        }
    }

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .gap = row_gap,
                                .padding = optics_ui_insets_all(2.0f),
                                .cross = OPTICS_UI_CENTER,
                            });

    int32_t result_open = current_open;
    const char *pending_open = nullptr;
    const char *pending_close = nullptr;

    for (uint32_t i = 0; i < item_count; i++) {
        const optics_ui_menubar_item *it = &items[i];
        bool is_open = (current_open == (int32_t)i);
        char btn_id[64];
        snprintf(btn_id, sizeof(btn_id), "%s_%s", id_str ? id_str : "menubar",
                 it->title ? it->title : "item");

        optics_ui_response r = optics_ui_button(ui, &(optics_ui_button_opts){
                                                        .box = {.id = btn_id},
                                                        .label = it->title,
                                                        .variant = OPTICS_UI_BUTTON_SUBTLE,
                                                        .active = is_open,
                                                    });

        if (is_open && out_anchor) {
            *out_anchor = r.rect;
        }

        if (r.clicked) {
            if (is_open) {
                pending_close = it->menu_id;
                result_open = -1;
            } else {
                if (current_open >= 0) {
                    pending_close = items[current_open].menu_id;
                }
                pending_open = it->menu_id;
                result_open = (int32_t)i;
                if (out_anchor)
                    *out_anchor = r.rect;
            }
        } else if (r.hovered && current_open >= 0 && current_open != (int32_t)i) {
            /* Hover-switch while another menu is already open */
            pending_close = items[current_open].menu_id;
            pending_open = it->menu_id;
            result_open = (int32_t)i;
            if (out_anchor)
                *out_anchor = r.rect;
        }
    }

    optics_ui_row_end(ui);

    if (pending_close) {
        optics_ui_place_close(ui, pending_close);
    }
    if (pending_open) {
        optics_ui_place_open(ui, pending_open);
    }

    return result_open;
}
