/* datagrid.c — high-performance interactive data grid pattern (ADR-0188). */

#include "../input/input.h"
#include "../internal.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <math.h>
#include <stdio.h>

#define DATAGRID_SPLIT_HIT_W 6.0f

typedef struct datagrid_drag {
    int32_t resize_col;
    float start_x;
    float start_w;
} datagrid_drag;

/* Keyboard cursor (WAI-ARIA grid). A grid is one Tab stop with two interactive
 * levels: the header row, where a column is activated to sort, and the body
 * rows, where a row is activated to open. The arrow keys walk both, and
 * whichever level the cursor is on carries the grid's single Tab stop — every
 * other row and header is focusable by pointer but not a Tab stop, so Tab
 * enters the grid once and leaves it once instead of walking every cell. */
typedef struct datagrid_cursor {
    int32_t row;            /* -1 = header row; >= 0 = body row index */
    uint32_t header_col;    /* active column while the header holds the cursor */
    uint32_t selected_seen; /* caller's *selected_row as of the last build */
    bool selected_valid;
    bool has_cursor;
    optics_ui_id focus_node; /* the header/row node that held focus, or 0 */
    bool reveal;             /* scroll the cursor row into view once presented */
    bool has_last_click;     /* row double-click tracking via ui->input.dt */
    uint32_t last_click_row;
    float since_click_s;
} datagrid_cursor;

/* Apply one navigation key to the cursor. Returns true when the key belongs to
 * the grid. Return/Space are deliberately absent: activation is central
 * (ADR-0029), and consuming them here would double-fire. */
static bool grid_key(datagrid_cursor *c, uint32_t row_count, uint32_t col_count, int key) {
    switch (key) {
    case OPTICS_UI_KEY_UP:
        if (c->row > -1)
            c->row--;
        return true;
    case OPTICS_UI_KEY_DOWN:
        if (row_count > 0 && c->row < (int32_t)row_count - 1)
            c->row++;
        return true;
    case OPTICS_UI_KEY_LEFT:
        if (c->row == -1 && c->header_col > 0)
            c->header_col--;
        return true;
    case OPTICS_UI_KEY_RIGHT:
        if (c->row == -1 && c->header_col + 1 < col_count)
            c->header_col++;
        return true;
    case OPTICS_UI_KEY_HOME:
        if (c->row == -1)
            c->header_col = 0;
        else
            c->row = 0;
        return true;
    case OPTICS_UI_KEY_END:
        if (c->row == -1)
            c->header_col = col_count ? col_count - 1 : 0;
        else if (row_count > 0)
            c->row = (int32_t)row_count - 1;
        return true;
    default:
        return false;
    }
}

/* How a column's sort order reads to assistive technology. The arrow glyph is
 * pixels only; without this a screen reader cannot tell sorted from unsorted. */
static const char *sort_description(optics_ui_sort_dir d) {
    switch (d) {
    case OPTICS_UI_SORT_ASC:
        return "sorted ascending";
    case OPTICS_UI_SORT_DESC:
        return "sorted descending";
    default:
        return nullptr;
    }
}

optics_ui_datagrid_action optics_ui_datagrid(optics_ui *ui, const optics_ui_datagrid_opts *opts) {
    if (!opts)
        return (optics_ui_datagrid_action){};
    const char *id_str = opts->id;
    optics_ui_datagrid_col *cols = opts->cols;
    const uint32_t col_count = opts->col_count;
    const char *const *cell_texts = opts->cell_texts;
    const uint32_t row_count = opts->row_count;
    uint32_t *selected_row = opts->selected_row;

    optics_ui_datagrid_action action = {
        .kind = OPTICS_UI_DATAGRID_ACTION_NONE,
        .row_index = 0,
        .col_index = 0,
        .sort_dir = OPTICS_UI_SORT_NONE,
    };

    if (!ui || !cols || col_count == 0)
        return action;

    optics_ui_push_id(ui, id_str ? id_str : "datagrid");

    float header_h = (opts && opts->header_height > 0.0f) ? opts->header_height
                                                          : optics_ui__control_height(ui, 32.0f);
    float row_h =
        (opts && opts->row_height > 0.0f) ? opts->row_height : optics_ui__control_height(ui, 28.0f);
    bool striped = opts ? opts->striped : false;

    /* Normalize column widths */
    float total_table_w = 0.0f;
    for (uint32_t i = 0; i < col_count; i++) {
        float min_w = cols[i].min_width > 0.0f ? cols[i].min_width : 40.0f;
        if (cols[i].width <= 0.0f)
            cols[i].width = 120.0f;
        if (cols[i].width < min_w)
            cols[i].width = min_w;
        total_table_w += cols[i].width;
    }

    /* Keyboard cursor: the caller's selection seeds it when it changes, and
     * between changes the cursor is ours (same contract as the tree). */
    optics_ui_id cursor_id = optics_ui_current_id(ui, "datagrid_cursor");
    optics_ui_node *cursor_node = optics_ui__store_touch(ui, cursor_id);
    datagrid_cursor *gcur =
        cursor_node ? optics_ui_node_state(cursor_node, sizeof(datagrid_cursor), nullptr) : nullptr;
    bool move_focus = false;
    if (gcur) {
        if (selected_row) {
            const bool changed = !gcur->selected_valid || gcur->selected_seen != *selected_row;
            gcur->selected_valid = true;
            gcur->selected_seen = *selected_row;
            if ((changed || !gcur->has_cursor) && row_count > 0) {
                gcur->row = (int32_t)(*selected_row < row_count ? *selected_row : row_count - 1);
                gcur->has_cursor = true;
                gcur->reveal = true;
            }
        }
        if (!gcur->has_cursor) {
            gcur->row = row_count ? 0 : -1;
            gcur->has_cursor = true;
        }
        if (row_count == 0)
            gcur->row = -1;
        else if (gcur->row >= (int32_t)row_count)
            gcur->row = (int32_t)row_count - 1;
        if (gcur->header_col >= col_count)
            gcur->header_col = col_count ? col_count - 1 : 0;

        /* Keys are the grid's only while focus is still on the node that had it. */
        if (gcur->focus_node != 0 && ui->focused_id == gcur->focus_node) {
            for (uint32_t k = 0; k < ui->input.key_count; k++) {
                const optics_ui_key_event ev = ui->input.keys[k];
                const int32_t before_row = gcur->row;
                const uint32_t before_col = gcur->header_col;
                if (!ev.pressed || ui->key_consumed[k] ||
                    !grid_key(gcur, row_count, col_count, ev.key))
                    continue;
                ui->key_consumed[k] = 1;
                if (gcur->row == before_row && gcur->header_col == before_col)
                    continue;
                move_focus = true;
                if (gcur->row >= 0) {
                    /* Single-select: selection follows focus, so arrows move it
                     * too. No action is reported for a cursor move. */
                    if (selected_row)
                        *selected_row = (uint32_t)gcur->row;
                    gcur->selected_seen = selected_row ? *selected_row : 0;
                    gcur->reveal = true;
                }
            }
        }
    }
    optics_ui_id focused_node = 0;

    /* Column resize drag state */
    optics_ui_id drag_id = optics_ui_current_id(ui, "datagrid_drag");
    optics_ui_node *drag_node = optics_ui__store_touch(ui, drag_id);
    datagrid_drag *drag =
        drag_node ? (datagrid_drag *)optics_ui_node_state(drag_node, sizeof(datagrid_drag), nullptr)
                  : nullptr;
    if (drag && !ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
        drag->resize_col = -1;
    }

    /* Outer column container */
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){
                .box = {.width = total_table_w, .height = opts ? opts->height : 0.0f},
                .gap = 0.0f,
            });

    /* The grid is a table: assistive technology gets a TABLE owning one ROW per
     * visible record. Without this the rows below were anonymous buttons and the
     * table roles had no producer at all (ADR-0035). */
    optics_ui__node_semantics(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_TABLE, id_str,
                              nullptr, 0);

    float scroll_x = 0.0f, scroll_y = 0.0f;
    (void)optics_ui_scroll_offset(ui, &(optics_ui_scroll_offset_opts){.id = "grid_scroll",
                                                                      .out_x = &scroll_x,
                                                                      .out_y = &scroll_y});

    /* -------------------------------------------------------------- */
    /*  1. Header Row (Sticky in Y, synchronized in X)                */
    /* -------------------------------------------------------------- */
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){
                .box = {.id = "grid_hdr_scroll", .width = total_table_w, .height = header_h},
                .autohide = true,
            });
    optics_ui_scroll_to(
        ui, &(optics_ui_scroll_to_opts){.id = "grid_hdr_scroll", .x = scroll_x, .y = 0.0f});

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .box = {.width = total_table_w, .height = header_h},
                                .bg = ui->theme.color_surface_sunken,
                                .border = ui->theme.color_border,
                                .border_width = 1.0f,
                                .cross = OPTICS_UI_CENTER,
                            });

    for (uint32_t i = 0; i < col_count; i++) {
        optics_ui_datagrid_col *c = &cols[i];
        char col_id[32];
        snprintf(col_id, sizeof(col_id), "hdr_%u", i);

        /* The header holds the grid's single Tab stop only while the cursor is
         * on it; otherwise the stop lives on a body row. */
        const bool tab_stop = gcur != nullptr && gcur->row == -1 && gcur->header_col == i;
        /* Handle column header button / sort trigger */
        optics_ui_response r = optics_ui_button(
            ui,
            &(optics_ui_button_opts){
                .box = {.id = col_id, .width = c->width - DATAGRID_SPLIT_HIT_W, .height = header_h},
                .label = c->title,
                .variant = OPTICS_UI_BUTTON_SUBTLE,
                .skip_tab = !tab_stop,
                .icon = (c->sort == OPTICS_UI_SORT_ASC)    ? OPTICS_UI_ICON_CHEVRON_UP
                        : (c->sort == OPTICS_UI_SORT_DESC) ? OPTICS_UI_ICON_CHEVRON_DOWN
                                                           : OPTICS_UI_ICON_NONE,
            });
        /* A sortable column is a COLUMN_HEADER, and its sort order is part of
         * what it is, not of its name (AT-SPI Accessible.Description). */
        optics_ui_node *hdr_node = optics_ui__store_find(ui, r.id);
        optics_ui__node_retag(ui, hdr_node, OPTICS_UI_ROLE_COLUMN_HEADER, c->title, 0);
        optics_ui__node_describe(ui, hdr_node, sort_description(c->sort));
        if (r.focused)
            focused_node = r.id;
        if (gcur && tab_stop && move_focus) {
            ui->focused_id = r.id;
            focused_node = r.id; /* focus moved here this frame, not last */
        }

        if (r.clicked && c->sortable) {
            c->sort = (c->sort == OPTICS_UI_SORT_ASC) ? OPTICS_UI_SORT_DESC : OPTICS_UI_SORT_ASC;
            action.kind = OPTICS_UI_DATAGRID_ACTION_SORT_CHANGED;
            action.col_index = i;
            action.sort_dir = c->sort;
        }

        /* Resizing divider handle */
        if (c->resizable) {
            char sep_id[32];
            snprintf(sep_id, sizeof(sep_id), "sep_%u", i);
            optics_ui_response sep_r = optics_ui_separator(
                ui, &(optics_ui_separator_opts){
                        .box = {.id = sep_id, .width = DATAGRID_SPLIT_HIT_W, .height = header_h},
                        .axis = OPTICS_UI_COLUMN,
                        .thickness = 1.0f,
                    });

            optics_ui__node_set_cursor(optics_ui__store_find(ui, sep_r.id),
                                       OPTICS_UI_CURSOR_RESIZE_EW);
            if (drag && drag->resize_col == (int32_t)i) {
                optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_RESIZE_EW);
            }

            if (sep_r.pressed && drag && drag->resize_col < 0) {
                drag->resize_col = (int32_t)i;
                drag->start_x = ui->input.cursor.x;
                drag->start_w = c->width;
            }

            if (drag && drag->resize_col == (int32_t)i &&
                ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
                float dx = ui->input.cursor.x - drag->start_x;
                float min_w = c->min_width > 0.0f ? c->min_width : 40.0f;
                float new_w = fmaxf(min_w, drag->start_w + dx);
                if (new_w != c->width) {
                    c->width = new_w;
                    action.kind = OPTICS_UI_DATAGRID_ACTION_COL_RESIZED;
                    action.col_index = i;
                }
            }
        }
    }
    optics_ui_row_end(ui);
    optics_ui_scroll_end(ui);

    /* -------------------------------------------------------------- */
    /*  2. Virtualized Row Body                                       */
    /* -------------------------------------------------------------- */
    float body_h = (opts && opts->height > header_h) ? (opts->height - header_h) : 240.0f;
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){
                .box = {.id = "grid_scroll", .width = total_table_w, .height = body_h},
                .autohide = true,
            });

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.width = total_table_w},
                                   .gap = 0.0f,
                               });

    uint32_t start_row = (uint32_t)floorf(fmaxf(0.0f, scroll_y) / row_h);
    uint32_t visible_count = (uint32_t)ceilf(body_h / row_h) + 2;
    uint32_t end_row = start_row + visible_count;
    if (end_row > row_count)
        end_row = row_count;

    float top_pad = start_row * row_h;
    float bottom_pad = (row_count > end_row) ? (float)(row_count - end_row) * row_h : 0.0f;

    if (top_pad > 0.0f) {
        optics_ui_spacer(ui, top_pad);
    }

    if (gcur && gcur->has_last_click) {
        if (ui->input.dt_seconds > 0.0f)
            gcur->since_click_s += ui->input.dt_seconds;
        if (gcur->since_click_s > 0.40f)
            gcur->has_last_click = false;
    }

    for (uint32_t r = start_row; r < end_row; r++) {
        bool is_selected = (selected_row && *selected_row == r);
        char row_id[32];
        snprintf(row_id, sizeof(row_id), "row_%u", r);

        optics_gfx_color row_bg = is_selected                 ? ui->theme.color_active
                                  : (striped && (r % 2 == 1)) ? ui->theme.color_surface_sunken
                                                              : (optics_gfx_color){};

        /* The row's accessible name is its content, not its index: a screen
         * reader announcing "row_7" tells the user nothing. Cells are read out
         * as labels of their own as well. */
        char row_name[128] = {};
        if (cell_texts) {
            size_t used = 0;
            for (uint32_t c = 0; c < col_count; c++) {
                const char *text = cell_texts[r * col_count + c];
                if (!text || !text[0])
                    continue;
                const int n = snprintf(row_name + used, sizeof row_name - used, "%s%s",
                                       used ? ", " : "", text);
                if (n <= 0 || (size_t)n >= sizeof row_name - used)
                    break;
                used += (size_t)n;
            }
        }

        /* The cursor row carries the grid's single Tab stop. When the cursor has
         * scrolled out of the virtualized window the first visible row takes the
         * stop instead, and the cursor asks to be revealed, so the grid is never
         * left without one. */
        const int32_t cursor = gcur ? gcur->row : (int32_t)start_row;
        /* The body holds the stop only while the cursor is on a body row; on the
         * header row the header owns it, so the grid is still one stop. */
        const bool body_owns_stop = gcur == nullptr || cursor >= 0;
        if (gcur && cursor >= 0 && (cursor < (int32_t)start_row || cursor >= (int32_t)end_row))
            gcur->reveal = true;
        const int32_t tab_row =
            cursor >= (int32_t)start_row && cursor < (int32_t)end_row ? cursor : (int32_t)start_row;

        optics_ui_response row_resp = optics_ui_pressable_begin(
            ui, &(optics_ui_pressable_opts){
                    .label = row_name,
                    .skip_tab = !(body_owns_stop && tab_row == (int32_t)r),
                    .layout = {
                        .box = {.id = row_id, .width = total_table_w, .height = row_h},
                        .bg = row_bg,
                        .cross = OPTICS_UI_CENTER,
                    }});
        optics_ui_node *body_node = optics_ui__open_container(ui);
        if (row_resp.focused)
            focused_node = row_resp.id;
        if (gcur && cursor == (int32_t)r) {
            if (move_focus) {
                ui->focused_id = row_resp.id;
                focused_node = row_resp.id;
            }
            if (gcur->reveal && optics_ui__scroll_reveal(ui, body_node))
                gcur->reveal = false;
        }
        optics_ui__node_retag(ui, optics_ui__open_container(ui), OPTICS_UI_ROLE_ROW, row_name,
                              is_selected ? OPTICS_UI_A11Y_SELECTED : 0u);

        if (row_resp.clicked) {
            if (selected_row)
                *selected_row = r;
            const bool is_double = gcur && gcur->has_last_click && gcur->last_click_row == r &&
                                   gcur->since_click_s <= 0.40f;
            if (is_double) {
                action.kind = OPTICS_UI_DATAGRID_ACTION_ROW_DOUBLE_CLICKED;
                gcur->has_last_click = false;
                gcur->since_click_s = 0.0f;
            } else {
                action.kind = OPTICS_UI_DATAGRID_ACTION_ROW_CLICKED;
                if (gcur) {
                    gcur->has_last_click = true;
                    gcur->last_click_row = r;
                    gcur->since_click_s = 0.0f;
                }
            }
            action.row_index = r;
        }

        /* Render cells in row */
        for (uint32_t c = 0; c < col_count; c++) {
            const char *text = (cell_texts) ? cell_texts[r * col_count + c] : "";
            optics_ui_label(ui, &(optics_ui_label_opts){
                                    .box = {.width = cols[c].width, .height = row_h},
                                    .text = text ? text : "",
                                    .align = cols[c].align,
                                });
        }

        optics_ui_pressable_end(ui);
    }

    if (bottom_pad > 0.0f) {
        optics_ui_spacer(ui, bottom_pad);
    }

    optics_ui_column_end(ui);
    optics_ui_scroll_end(ui);
    optics_ui_column_end(ui);

    if (gcur)
        gcur->focus_node = focused_node != 0 && ui->focused_id == focused_node ? focused_node : 0;

    optics_ui_pop_id(ui);
    return action;
}
