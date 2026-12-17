/* test_datagrid.c — verification for high-performance interactive data grid pattern. */

#include "../../libs/ui/src/internal.h" /* tab_order: the frame's Tab stops */
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>
#include <string.h>

/* The fixed arguments of every case in this file, merged into a copy of the
 * case's options. */
static optics_ui_datagrid_action datagrid(optics_ui *ui, const char *id,
                                          optics_ui_datagrid_col *cols, uint32_t col_count,
                                          const char *const *cell_texts, uint32_t row_count,
                                          uint32_t *selected_row,
                                          const optics_ui_datagrid_opts *base) {
    optics_ui_datagrid_opts o = *base;
    o.id = id;
    o.cols = cols;
    o.col_count = col_count;
    o.cell_texts = cell_texts;
    o.row_count = row_count;
    o.selected_row = selected_row;
    return optics_ui_datagrid(ui, &o);
}

/* ---- WAI-ARIA grid keyboard: one Tab stop, arrows walk header and rows ---- */

static optics_ui_input grid_key_input(int key) {
    optics_ui_input in = {.display_size = {800, 600}, .dt_seconds = 0.016f, .key_count = 1};
    in.keys[0] = (optics_ui_key_event){.key = key, .pressed = true};
    return in;
}

/* One grid frame; returns the frame's action and records the Tab-stop count. */
typedef struct grid_case {
    optics_ui *ui;
    optics_ui_datagrid_col *cols;
    const char *const *cells;
    uint32_t row_count;
    uint32_t *selected;
    const char *id;
} grid_case;

static optics_ui_datagrid_action gframe(grid_case *g, const optics_ui_input *in,
                                        uint32_t *out_tab_count) {
    optics_ui_begin(g->ui, in);
    const optics_ui_datagrid_action a =
        datagrid(g->ui, g->id, g->cols, 2, g->cells, g->row_count, g->selected,
                 &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    if (out_tab_count)
        *out_tab_count = g->ui->tab_count;
    optics_ui_test_end(g->ui);
    return a;
}

static void grid_keyboard_cases(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    optics_ui_datagrid_col cols[2] = {
        {.title = "ID", .width = 80.0f, .sortable = true},
        {.title = "Name", .width = 150.0f, .sortable = true},
    };
    const char *cells[8] = {"1", "Alice", "2", "Bob", "3", "Carol", "4", "Dan"};
    uint32_t selected = 0;
    grid_case g = {
        .ui = ui, .cols = cols, .cells = cells, .row_count = 4, .selected = &selected, .id = "kg"};
    const optics_ui_input idle = {.display_size = {800, 600}, .dt_seconds = 0.016f};
    uint32_t stops = 0;

    (void)gframe(&g, &idle, nullptr);
    (void)gframe(&g, &idle, &stops);
    OT_EXPECT(stops == 1); /* the whole grid is one Tab stop */
    const optics_ui_id grid_stop = ui->tab_order[0];
    optics_ui_id after = 0;

    /* Tab leaves the grid in one step: no row or header is its own stop. */
    optics_ui_begin(ui, &idle);
    optics_ui_set_focus(ui, grid_stop);
    (void)datagrid(ui, "kg", cols, 2, cells, 4, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    optics_ui_test_end(ui);
    const optics_ui_input tab = grid_key_input(OPTICS_UI_KEY_TAB);
    optics_ui_begin(ui, &tab);
    (void)datagrid(ui, "kg", cols, 2, cells, 4, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    after = optics_ui_button(ui, &(optics_ui_button_opts){.label = "after"}).id;
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_focused(ui, after));

    /* Back into the grid; Down walks the rows, selection follows focus, and the
     * stop moves with it while staying at one. */
    optics_ui_begin(ui, &idle);
    optics_ui_set_focus(ui, grid_stop);
    (void)datagrid(ui, "kg", cols, 2, cells, 4, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    optics_ui_test_end(ui);
    selected = 0;
    const optics_ui_input down = grid_key_input(OPTICS_UI_KEY_DOWN);
    (void)gframe(&g, &down, &stops);
    OT_EXPECT(stops == 1);
    OT_EXPECT(selected == 1);
    (void)gframe(&g, &down, &stops);
    OT_EXPECT(stops == 1);
    OT_EXPECT(selected == 2);

    /* Up from the first row reaches the header row, which then owns the stop. */
    const optics_ui_id row_stop = grid_stop;
    optics_ui_begin(ui, &idle);
    optics_ui_set_focus(ui, row_stop);
    (void)datagrid(ui, "kg", cols, 2, cells, 4, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    optics_ui_test_end(ui);
    selected = 0;
    (void)gframe(&g, &idle, nullptr); /* selection change seeds the cursor */
    const optics_ui_input up = grid_key_input(OPTICS_UI_KEY_UP);
    (void)gframe(&g, &up, &stops);
    OT_EXPECT(stops == 1);
    /* On the header, Return sorts the focused column (central activation). */
    optics_ui_input ret = grid_key_input(OPTICS_UI_KEY_RETURN);
    const optics_ui_datagrid_action sorted = gframe(&g, &ret, &stops);
    OT_EXPECT(sorted.kind == OPTICS_UI_DATAGRID_ACTION_SORT_CHANGED);
    OT_EXPECT(sorted.sort_dir != OPTICS_UI_SORT_NONE);
    OT_EXPECT(stops == 1);

    /* End / Home act on the body once the cursor is back on a row. */
    optics_ui_input down2 = grid_key_input(OPTICS_UI_KEY_DOWN);
    (void)gframe(&g, &down2, &stops);
    OT_EXPECT(stops == 1);
    optics_ui_input end = grid_key_input(OPTICS_UI_KEY_END);
    (void)gframe(&g, &end, &stops);
    OT_EXPECT(stops == 1);
    OT_EXPECT(selected == 3);
    optics_ui_input home = grid_key_input(OPTICS_UI_KEY_HOME);
    (void)gframe(&g, &home, &stops);
    OT_EXPECT(stops == 1);
    OT_EXPECT(selected == 0);

    optics_ui_release(ui);
}

/* Column headers are COLUMN_HEADERs and announce their sort order through the
 * accessible description (AT-SPI Accessible.Description), because the sort arrow
 * is pixels and a screen reader has no way to read it. */
typedef struct sem_scan {
    int headers, rows;
    bool id_sorted_desc, name_unsorted, row_two_selected;
    int focused_nodes;
    bool focused_row_named;
} sem_scan;

static void scan_semantics(const optics_ui_node *n, sem_scan *out) {
    optics_ui_semantics sem = {};
    if (optics_ui_node_semantics(n, &sem)) {
        if (sem.role == OPTICS_UI_ROLE_COLUMN_HEADER) {
            out->headers++;
            const char *desc = sem.description ? sem.description : "";
            if (sem.name && strcmp(sem.name, "ID") == 0 && strcmp(desc, "sorted descending") == 0)
                out->id_sorted_desc = true;
            if (sem.name && strcmp(sem.name, "Name") == 0 && desc[0] == 0)
                out->name_unsorted = true;
        } else if (sem.role == OPTICS_UI_ROLE_ROW) {
            out->rows++;
            if (sem.flags & OPTICS_UI_A11Y_FOCUSED) {
                out->focused_nodes++;
                out->focused_row_named = sem.name && sem.name[0];
            }
            if (sem.name && strcmp(sem.name, "2, Bob") == 0 &&
                (sem.flags & OPTICS_UI_A11Y_SELECTED) != 0)
                out->row_two_selected = true;
        }
    }
    for (const optics_ui_node *c = optics_ui_node_first_child(n); c;
         c = optics_ui_node_next_sibling(c))
        scan_semantics(c, out);
}

static void grid_semantics_cases(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    optics_ui_datagrid_col cols[2] = {
        {.title = "ID", .width = 80.0f, .sortable = true, .sort = OPTICS_UI_SORT_DESC},
        {.title = "Name", .width = 150.0f, .sortable = true},
    };
    const char *cells[4] = {"1", "Alice", "2", "Bob"};
    uint32_t selected = 1;
    const optics_ui_input idle = {.display_size = {800, 600}, .dt_seconds = 0.016f};

    optics_ui_begin(ui, &idle);
    (void)datagrid(ui, "sg", cols, 2, cells, 2, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    optics_ui_test_end(ui);

    sem_scan scan = {};
    scan_semantics(optics_ui_root(ui), &scan);
    OT_EXPECT(scan.headers == 2);
    OT_EXPECT(scan.headers == 2);
    OT_EXPECT(scan.id_sorted_desc); /* the arrow a sighted user sees */
    OT_EXPECT(scan.name_unsorted);  /* unsorted says nothing, not "sorted" */
    OT_EXPECT(scan.rows == 2);
    OT_EXPECT(scan.row_two_selected);

    /* Retagging a row as ROW must keep the FOCUSED bit the pressable published:
     * replacing the flags wholesale made a focused row announce as unfocused.
     * The grid's Tab stop is captured inside a frame — tab_order is arena memory
     * and is gone once the frame ends. */
    optics_ui_begin(ui, &idle);
    (void)datagrid(ui, "sg", cols, 2, cells, 2, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    const optics_ui_id grid_stop = ui->tab_count ? ui->tab_order[0] : 0;
    optics_ui_test_end(ui);
    OT_REQUIRE(grid_stop != 0);

    optics_ui_begin(ui, &idle);
    optics_ui_set_focus(ui, grid_stop);
    (void)datagrid(ui, "sg", cols, 2, cells, 2, &selected,
                   &(optics_ui_datagrid_opts){.header_height = 32.0f, .row_height = 28.0f});
    optics_ui_test_end(ui);
    sem_scan focused = {};
    scan_semantics(optics_ui_root(ui), &focused);
    OT_EXPECT(focused.focused_nodes == 1); /* exactly the cursor row */
    OT_EXPECT(focused.focused_row_named);  /* and it is a named ROW, not a BUTTON */

    optics_ui_release(ui);
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_datagrid_col cols[3] = {
        {.title = "ID", .width = 80.0f, .sortable = true, .resizable = true},
        {.title = "Name", .width = 150.0f, .sortable = true, .resizable = true},
        {.title = "Role", .width = 120.0f, .sortable = false, .resizable = false},
    };

    const char *cells[12] = {
        "1", "Alice",   "Admin",    "2", "Bob",   "Developer",
        "3", "Charlie", "Designer", "4", "David", "QA",
    };

    uint32_t selected = 0;
    optics_ui_datagrid_opts opts = {
        .header_height = 32.0f,
        .row_height = 28.0f,
        .striped = true,
    };

    optics_ui_input in = {.display_size = {800, 600}, .dt_seconds = 0.016f};

    /* Frame 1: Neutral layout pass */
    optics_ui_begin(ui, &in);
    optics_ui_datagrid_action a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_NONE);
    optics_ui_test_end(ui);

    /* Frame 2: Click on column header 1 ("Name") to trigger sort */
    in.cursor = (optics_gfx_point){120.0f, 16.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    optics_ui_test_end(ui);

    /* Release click on column 1 */
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_SORT_CHANGED);
    OT_EXPECT(a.col_index == 1);
    OT_EXPECT(a.sort_dir == OPTICS_UI_SORT_ASC);
    optics_ui_test_end(ui);

    /* Click again to toggle sort to DESC */
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_SORT_CHANGED);
    OT_EXPECT(a.col_index == 1);
    OT_EXPECT(a.sort_dir == OPTICS_UI_SORT_DESC);
    optics_ui_test_end(ui);

    /* Frame 3: Click on row 2 */
    in.cursor = (optics_gfx_point){50.0f, 32.0f + 28.0f * 2.0f + 10.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_ROW_CLICKED);
    OT_EXPECT(a.row_index == 2);
    OT_EXPECT(selected == 2);
    optics_ui_test_end(ui);

    /* Frame 4: Second click on row 2 within 0.40s emits ROW_DOUBLE_CLICKED. */
    in.dt_seconds = 0.05f;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    (void)datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_ROW_DOUBLE_CLICKED);
    OT_EXPECT(a.row_index == 2);
    optics_ui_test_end(ui);

    /* Frame 5: Click after double-click resets and emits ROW_CLICKED again. */
    in.dt_seconds = 0.05f;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    (void)datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = datagrid(ui, "my_grid", cols, 3, cells, 4, &selected, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_DATAGRID_ACTION_ROW_CLICKED);
    OT_EXPECT(a.row_index == 2);
    optics_ui_test_end(ui);

    optics_ui_release(ui);

    grid_keyboard_cases();
    grid_semantics_cases();
    return OT_REPORT();
}
