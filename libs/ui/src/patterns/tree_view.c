/* tree_view.c — hierarchical outliner tree view pattern (ADR-0188).
 *
 * Items are a flat pre-order array carrying their depth. A row is shown only
 * while every ancestor is expanded, so a caller flips `expanded` and the
 * pattern hides the subtree; nothing else has to be filtered by hand.
 *
 * Rows are contiguous so the indent guides (one hairline per ancestor level,
 * centred under that ancestor's chevron) read as continuous rails. The guides
 * are draw commands on the row itself, not extra nodes.
 *
 * Focus follows the WAI-ARIA tree pattern: the whole tree is one Tab stop (the
 * cursor row), arrow keys act only while focus is inside the tree and move
 * focus with the cursor, and the cursor row is scrolled into view whenever it
 * moves. The chevron is part of its row, not a separate control: a click on it
 * toggles, a click anywhere else on the row selects. */

#include "../internal.h"
#include "../layout/geometry.h"
#include "../render/drawlist.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <stdio.h>

typedef struct tree_view_state {
    uint32_t cursor;          /* index of the cursor row in the caller's array */
    optics_ui_id cursor_id;   /* its stable item id; 0 when the item is unnamed */
    optics_ui_id selected_id; /* the caller's selection as of the last build */
    bool has_cursor;
    optics_ui_id focus_row; /* our row that held focus at the end of last build, or 0 */
    bool reveal;            /* scroll the cursor row into view once it is presented */
} tree_view_state;

/* The cursor's new home after the array changed shape. An item with a stable id
 * is re-found by id, so collapsing an ancestor or reordering the list leaves the
 * cursor on the same item instead of on whatever index it used to have; an
 * unnamed item can only be tracked by position. Returns `count` when the cursor
 * is gone. */
static uint32_t relocate_cursor(const optics_ui_tree_item *items, uint32_t count,
                                const tree_view_state *state) {
    if (state->cursor_id) {
        for (uint32_t i = 0; i < count; i++)
            if (items[i].id == state->cursor_id)
                return i;
        return count;
    }
    return state->cursor < count ? state->cursor : count;
}

/* Row identity for the node store. A named item keeps its node across collapses,
 * reorders and re-use of its index; an unnamed one is keyed by position, which
 * is what the store falls back on for every other widget. The two namespaces are
 * spelled apart so a stable id can never alias a positional key. */
static void row_key(char *buf, size_t cap, const optics_ui_tree_item *item, uint32_t i) {
    if (item->id)
        snprintf(buf, cap, "item@%016llx", (unsigned long long)item->id);
    else
        snprintf(buf, cap, "item#%u", i);
}

/* The visible item after `i`: its first child when it is open, else the next
 * item past its subtree. Walking from 0 with this visits exactly the shown rows. */
static uint32_t next_visible(const optics_ui_tree_item *items, uint32_t count, uint32_t i) {
    uint32_t j = i + 1;
    if (items[i].is_leaf || items[i].expanded)
        return j;
    while (j < count && items[j].depth > items[i].depth)
        j++;
    return j;
}

static bool select_row(optics_ui_tree_action *action, uint32_t *cur, uint32_t to) {
    *cur = to;
    *action = (optics_ui_tree_action){.kind = OPTICS_UI_TREE_ACTION_SELECT, .index = to};
    return true;
}

/* Apply one navigation key to cursor `*cur` (`count` when there is none).
 * Returns true when the key was meaningful for the tree and should be consumed. */
static bool tree_key(optics_ui_tree_item *items, uint32_t count, int key, uint32_t *cur,
                     optics_ui_tree_action *action) {
    const bool has = *cur < count;
    switch (key) {
    case OPTICS_UI_KEY_UP: {
        uint32_t prev = count;
        for (uint32_t v = 0; v < count && (!has || v < *cur); v = next_visible(items, count, v))
            prev = v;
        return prev < count && select_row(action, cur, prev);
    }
    case OPTICS_UI_KEY_DOWN: {
        uint32_t v = 0;
        while (has && v < count && v <= *cur)
            v = next_visible(items, count, v);
        return v < count && select_row(action, cur, v);
    }
    case OPTICS_UI_KEY_HOME:
        return select_row(action, cur, 0);
    case OPTICS_UI_KEY_END: {
        uint32_t last = 0;
        for (uint32_t v = 0; v < count; v = next_visible(items, count, v))
            last = v;
        return select_row(action, cur, last);
    }
    case OPTICS_UI_KEY_LEFT:
        if (!has)
            return false;
        if (!items[*cur].is_leaf && items[*cur].expanded) {
            items[*cur].expanded = false;
            *action = (optics_ui_tree_action){.kind = OPTICS_UI_TREE_ACTION_TOGGLE, .index = *cur};
            return true;
        }
        for (uint32_t p = *cur; p-- > 0;) {
            if (items[p].depth < items[*cur].depth)
                return select_row(action, cur, p);
        }
        return true;
    case OPTICS_UI_KEY_RIGHT:
        if (!has || items[*cur].is_leaf)
            return has;
        if (!items[*cur].expanded) {
            items[*cur].expanded = true;
            *action = (optics_ui_tree_action){.kind = OPTICS_UI_TREE_ACTION_TOGGLE, .index = *cur};
            return true;
        }
        if (*cur + 1 < count && items[*cur + 1].depth > items[*cur].depth)
            return select_row(action, cur, *cur + 1);
        return true;
    case OPTICS_UI_KEY_RETURN:
        if (!has)
            return false;
        *action = (optics_ui_tree_action){.kind = OPTICS_UI_TREE_ACTION_ACTIVATE, .index = *cur};
        return true;
    default:
        return false;
    }
}

/* Is item `i` shown? True when every ancestor is expanded; a collapsed ancestor
 * hides the whole subtree that follows it. */
static bool item_visible(const optics_ui_tree_item *items, uint32_t count, uint32_t i) {
    if (i >= count)
        return false;
    uint32_t depth = items[i].depth;
    for (uint32_t p = i; p-- > 0 && depth > 0;) {
        if (items[p].depth < depth) {
            if (!items[p].is_leaf && !items[p].expanded)
                return false;
            depth = items[p].depth;
        }
    }
    return true;
}

/* The row that stands in for a hidden item: its nearest collapsed ancestor —
 * which is itself shown, because ancestry is what hides a row. A caller can
 * select or remember an item that a collapse has since hidden; the Tab stop,
 * the focus and the keyboard cursor still need a row to sit on, and WAI-ARIA
 * puts them on the collapsed node the user actually sees. Returns `count` when
 * there is none (nothing on screen to fall back to). */
static uint32_t revealing_ancestor(const optics_ui_tree_item *items, uint32_t count, uint32_t i) {
    uint32_t depth = i < count ? items[i].depth : 0;
    for (uint32_t p = i; p-- > 0 && depth > 0;) {
        if (items[p].depth < depth) {
            depth = items[p].depth;
            if (!items[p].is_leaf && !items[p].expanded)
                return p; /* the collapse that hid `i`; visible itself */
        }
    }
    return count;
}

optics_ui_tree_action optics_ui_tree_view(optics_ui *ui, const optics_ui_tree_opts *opts) {
    optics_ui_tree_action action = {};
    if (!ui || !opts || !opts->items || opts->item_count == 0)
        return action;
    optics_ui_tree_item *items = opts->items;
    const uint32_t count = opts->item_count;

    optics_ui_push_id(ui, opts->id ? opts->id : "tree_view");

    optics_ui_node *state_node = optics_ui__store_touch(ui, optics_ui_current_id(ui, "tree_state"));
    tree_view_state *state =
        state_node ? optics_ui_node_state(state_node, sizeof(tree_view_state), nullptr) : nullptr;

    /* The caller's selection seeds the cursor when it *changes*; between changes
     * the cursor is ours, so arrow-key navigation is not undone by a selection
     * the caller left behind. A selection inside a collapsed subtree can never be
     * the cursor: it has no row, and WAI-ARIA keeps the cursor on the collapsed
     * ancestor instead of on something the user cannot see. */
    uint32_t sel = count;
    for (uint32_t i = 0; i < count; i++) {
        if (items[i].selected) {
            sel = i;
            break;
        }
    }
    const optics_ui_id sel_id = sel < count ? items[sel].id : 0;
    const bool sel_changed = !state || state->selected_id != sel_id;
    if (state)
        state->selected_id = sel_id;

    uint32_t cur = state && state->has_cursor ? relocate_cursor(items, count, state) : count;
    if (sel < count && (sel_changed || cur >= count)) {
        cur = sel;
        if (state && item_visible(items, count, cur))
            state->reveal = true;
    }
    if (cur < count && !item_visible(items, count, cur))
        cur = revealing_ancestor(items, count, cur);

    bool move_focus = opts->focus_selected;
    /* Keys are ours only while focus is still on the row that had it: a
     * click or optics_ui_set_focus elsewhere since then hands them back. */
    const bool focus_within = state && state->focus_row != 0 && ui->focused_id == state->focus_row;
    if (state && (focus_within || opts->focus_selected)) {
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            const optics_ui_key_event ev = ui->input.keys[k];
            const uint32_t before = cur;
            if (!ev.pressed || ui->key_consumed[k] ||
                !tree_key(items, count, ev.key, &cur, &action))
                continue;
            ui->key_consumed[k] = 1;
            if (cur != before) {
                state->reveal = true;
                move_focus = true;
            }
        }
    }
    if (opts->focus_selected && state)
        state->reveal = true;

    const float row_h =
        opts->row_height > 0.0f ? opts->row_height : optics_ui__control_height(ui, 26.0f);
    const float indent = opts->indent_per_level > 0.0f ? opts->indent_per_level : 16.0f;
    const float pad_x = 4.0f;
    const optics_gfx_color guide = optics_ui__opacity_color(ui->theme.color_border, 0.8f);
    const optics_gfx_color chevron = optics_ui__opacity_color(ui->theme.color_fg, 0.6f);
    /* Selection fills the whole row with a faint accent tint; the text keeps
     * its colour, so labels and guides read the same selected or not. */
    const optics_gfx_color selected_bg = optics_ui__opacity_color(ui->theme.color_accent, 0.22f);

    const bool scrollable = opts->height > 0.0f;
    if (scrollable) {
        (void)optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){
                                             .box = {.id = "tree_scroll", .height = opts->height},
                                             .autohide = true,
                                         });
    }
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.cross = OPTICS_UI_STRETCH});

    /* The rows are TREEITEMs, so they need a TREE to belong to: without one the
     * accessibility tree reports a flat run of items whose parent is whatever
     * container happened to be open (ADR-0035). */
    optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_TREE, opts->label,
                              nullptr, 0);

    /* The tree is one Tab stop, carried by the cursor row — which is a shown row
     * by construction (above), so the tree can never end up with none. With no
     * cursor at all the first shown row takes it. */
    bool tab_row_set = false;
    optics_ui_id focus_row = 0;
    optics_ui_id tab_row_id = 0;
    bool focus_seen = false;
    bool cursor_shown = false;
    for (uint32_t i = 0; i < count; i = next_visible(items, count, i)) {
        optics_ui_tree_item *item = &items[i];
        char row_id[32];
        row_key(row_id, sizeof row_id, item, i);

        const bool is_tab_row = cur < count ? i == cur : !tab_row_set;
        const bool highlighted = item->selected || i == cur;
        const optics_ui_response row = optics_ui_pressable_begin(
            ui,
            &(optics_ui_pressable_opts){.label = item->label ? item->label : "",
                                        .skip_tab = !is_tab_row,
                                        .layout = {
                                            .box = {.id = row_id, .height = row_h},
                                            .gap = 4.0f,
                                            .padding = {.left = pad_x, .right = 6.0f},
                                            .bg = highlighted ? selected_bg : (optics_gfx_color){},
                                            .cross = OPTICS_UI_CENTER,
                                        }});
        if (is_tab_row) {
            tab_row_set = true;
            tab_row_id = row.id;
        }
        optics_ui_node *row_node = optics_ui__open_container(ui);
        if (row.focused)
            focus_row = row.id;
        if (state && state->focus_row != 0 && row.id == state->focus_row)
            focus_seen = true;

        if (i == cur) {
            cursor_shown = true;
            /* Arrow keys are keyboard navigation: move focus without the
             * programmatic-focus reset of the focus-ring modality. */
            if (move_focus && !row.focused) {
                ui->focused_id = row.id;
                focus_row = row.id;
            }
            if (state && state->reveal && optics_ui__scroll_reveal(ui, row_node))
                state->reveal = false;
        }

        /* Retag, do not republish: the row is a pressable, so FOCUSED and DISABLED
         * are the interaction layer's facts. This adds only what the tree knows. */
        optics_ui__node_retag(
            ui, row_node, OPTICS_UI_ROLE_TREEITEM, item->label,
            (highlighted ? OPTICS_UI_A11Y_SELECTED : 0u) |
                (!item->is_leaf && item->expanded ? OPTICS_UI_A11Y_EXPANDED : 0u));

        for (uint32_t level = 0; row_node && level < item->depth; level++) {
            optics_ui__drawlist_push(
                ui, row_node,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_RECT,
                    .rel = {pad_x + ((float)level + 0.5f) * indent - 0.5f, 0.0f, 1.0f, row_h},
                    .color = guide,
                });
        }
        /* Indent + chevron share one column per level, so the chevron of a
         * level-d row sits exactly over the guide its children draw at d. */
        if (item->depth > 0)
            optics_ui_spacer(ui, (float)item->depth * indent - 4.0f);

        /* Chevron slot: a plain box; the row decides what a click on it means. */
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                       .box = {.width = indent, .height = indent},
                                       .align = OPTICS_UI_CENTER,
                                       .cross = OPTICS_UI_CENTER,
                                   });
        const optics_ui_node *chev = optics_ui__open_container(ui);
        if (!item->is_leaf) {
            optics_ui_icon(ui, &(optics_ui_icon_opts){
                                   .id = item->expanded ? OPTICS_UI_ICON_CHEVRON_DOWN
                                                        : OPTICS_UI_ICON_CHEVRON_RIGHT,
                                   .size = indent * 0.75f,
                                   .color = chevron,
                               });
        }
        optics_ui_column_end(ui);

        if (row.clicked) {
            const bool on_chevron = !item->is_leaf && chev && chev->has_render_rect &&
                                    optics_ui__point_in(ui->input.cursor, chev->render_rect);
            if (on_chevron) {
                item->expanded = !item->expanded;
                action = (optics_ui_tree_action){.kind = OPTICS_UI_TREE_ACTION_TOGGLE, .index = i};
            } else if (action.kind == OPTICS_UI_TREE_ACTION_NONE) {
                select_row(&action, &cur, i);
            }
        }

        if (item->icon != OPTICS_UI_ICON_NONE)
            optics_ui_icon(ui, &(optics_ui_icon_opts){.id = item->icon, .size = 14.0f});

        optics_ui_label(ui, &(optics_ui_label_opts){
                                .box = {.flex = 1.0f},
                                .text = item->label ? item->label : "",
                                .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                            });
        if (item->badge && item->badge[0]) {
            optics_ui_label(ui, &(optics_ui_label_opts){
                                    .box = {.style = {.fields = OPTICS_UI_STYLE_FG,
                                                      .fg = ui->theme.color_disabled}},
                                    .text = item->badge,
                                });
        }
        optics_ui_pressable_end(ui);
    }

    optics_ui_column_end(ui);
    if (scrollable)
        optics_ui_scroll_end(ui);

    if (state) {
        if (cur < count) {
            state->cursor = cur;
            state->cursor_id = items[cur].id;
            state->has_cursor = true;
        }
        /* A row that is gone took the focus with it (a collapse hid it, or the
         * caller dropped it from the array). Focus moves to the Tab stop row
         * instead of dangling on a node that no longer renders, so the next Tab
         * and every arrow key keep working. */
        if (state->focus_row != 0 && !focus_seen && ui->focused_id == state->focus_row &&
            tab_row_id != 0)
            ui->focused_id = tab_row_id;
        state->focus_row = ui->focused_id == focus_row ? focus_row : 0;
        if (!cursor_shown)
            state->reveal = false; /* hidden under a collapsed ancestor */
    }
    optics_ui_pop_id(ui);
    return action;
}
