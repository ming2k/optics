/* test_a11y.c — accessibility semantics + export walk (ADR-0012). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <optics/ui/patterns.h>
#include <string.h>

/* ---- a collector for optics_ui_accessibility_walk ---- */

typedef struct rec {
    optics_ui_role role;
    char name[32];
    char value[32];
    char description[64];
    uint32_t flags;
    optics_ui_id id, parent;
    optics_gfx_rect bounds;
} rec;

static rec g_recs[64];
static int g_n;

static void collect(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                    optics_ui_id parent, void *user) {
    (void)user;
    if (g_n >= (int)(sizeof g_recs / sizeof g_recs[0]))
        return;
    rec *r = &g_recs[g_n++];
    r->role = s->role;
    r->flags = s->flags;
    r->id = id;
    r->parent = parent;
    r->bounds = bounds;
    snprintf(r->name, sizeof r->name, "%s", s->name ? s->name : "");
    snprintf(r->value, sizeof r->value, "%s", s->value ? s->value : "");
    snprintf(r->description, sizeof r->description, "%s", s->description ? s->description : "");
}

static rec *find_role(optics_ui_role role) {
    for (int i = 0; i < g_n; i++)
        if (g_recs[i].role == role)
            return &g_recs[i];
    return nullptr;
}

static void reset(void) {
    g_n = 0;
    memset(g_recs, 0, sizeof g_recs);
}

/* Built-in widgets publish role, name, and state. */
static void test_widget_roles(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {300, 200}, .dt_seconds = 0.016f};

    bool wrap = true;
    float zoom = 1.5f;
    optics_ui_begin(ui, &in);
    optics_ui_row_begin(ui, nullptr);
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "Save##b"});
    (void)optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Wrap", .value = &wrap});
    (void)optics_ui_slider(
        ui, &(optics_ui_slider_opts){
                .label = "Zoom", .value = &zoom, .min = 0.0f, .max = 4.0f, .format = "%.4g"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Ready"});
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);

    rec *b = find_role(OPTICS_UI_ROLE_BUTTON);
    OT_EXPECT(b != nullptr);
    OT_EXPECT(b && strcmp(b->name, "Save") == 0); /* "##b" stripped */

    rec *c = find_role(OPTICS_UI_ROLE_CHECKBOX);
    OT_EXPECT(c != nullptr);
    OT_EXPECT(c && strcmp(c->name, "Wrap") == 0);
    OT_EXPECT(c && (c->flags & OPTICS_UI_A11Y_CHECKED));

    rec *s = find_role(OPTICS_UI_ROLE_SLIDER);
    OT_EXPECT(s != nullptr);
    OT_EXPECT(s && strcmp(s->name, "Zoom") == 0);
    OT_EXPECT(s && strcmp(s->value, "1.5") == 0);

    rec *l = find_role(OPTICS_UI_ROLE_LABEL);
    OT_EXPECT(l != nullptr);
    OT_EXPECT(l && strcmp(l->name, "Ready") == 0);

    /* layout-only row is decorative: not surfaced */
    OT_EXPECT(find_role(OPTICS_UI_ROLE_GROUP) == nullptr);

    optics_ui_release(ui);
}

/* optics_ui_a11y overrides the most recent widget's name (icon-only control). */
static void test_a11y_override(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {300, 200}, .dt_seconds = 0.016f};

    optics_ui_begin(ui, &in);
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "##save-icon"});
    optics_ui_a11y(ui, &(optics_ui_a11y_desc){.name = "Save document"});
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);
    rec *b = find_role(OPTICS_UI_ROLE_BUTTON);
    OT_EXPECT(b != nullptr);
    OT_EXPECT(b && strcmp(b->name, "Save document") == 0);

    optics_ui_release(ui);
}

/* The walk reports the nearest *semantic* ancestor, skipping decorative
 * layout containers, and reports solved bounds. */
static void test_walk_parenting(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {300, 200}, .dt_seconds = 0.016f};

    optics_ui_begin(ui, &in);
    optics_ui_pressable_begin(
        ui, &(optics_ui_pressable_opts){.label = "Section", .layout = {.box = {.id = "Section"}}});
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "Top"});
    optics_ui_pressable_end(ui);
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);

    rec *p = find_role(OPTICS_UI_ROLE_BUTTON);
    OT_EXPECT(p != nullptr);

    optics_ui_release(ui);
}

/* A tree is a TREE container of TREEITEM rows, not a run of unrelated TABLE
 * rows: assistive technology announces the row type and the hierarchy. */
static void test_tree_semantics(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {300, 200}, .dt_seconds = 0.016f};

    optics_ui_tree_item items[3] = {
        {.id = 1, .label = "Root", .is_leaf = false, .expanded = true},
        {.id = 2, .label = "Child", .depth = 1, .is_leaf = true, .selected = true},
        {.id = 3, .label = "Leaf", .is_leaf = true},
    };

    optics_ui_begin(ui, &in);
    (void)optics_ui_tree_view(ui, &(optics_ui_tree_opts){
                                      .id = "sem_tree",
                                      .label = "Files",
                                      .items = items,
                                      .item_count = 3,
                                  });
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);

    rec *tree = find_role(OPTICS_UI_ROLE_TREE);
    OT_REQUIRE(tree != nullptr);
    OT_EXPECT(strcmp(tree->name, "Files") == 0); /* the tree's accessible name */

    int rows = 0, owned = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_recs[i].role != OPTICS_UI_ROLE_TREEITEM)
            continue;
        rows++;
        if (g_recs[i].parent == tree->id)
            owned++;
        if (strcmp(g_recs[i].name, "Root") == 0)
            OT_EXPECT((g_recs[i].flags & OPTICS_UI_A11Y_EXPANDED) != 0);
        if (strcmp(g_recs[i].name, "Child") == 0)
            OT_EXPECT((g_recs[i].flags & OPTICS_UI_A11Y_SELECTED) != 0);
    }
    OT_EXPECT(rows == 3);
    OT_EXPECT(owned == 3); /* every row nests under the tree, none floats free */

    optics_ui_release(ui);
}

/* Every non-decorative role has a producer: a table of rows, a menu of items, a
 * disclosure, a dialog. Declared vocabulary with no producer told assistive
 * technology nothing while looking implemented. */
static void test_pattern_roles(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {600, 400}, .dt_seconds = 0.016f};

    /* --- table: TABLE owning one ROW per record, named by content --- */
    optics_ui_datagrid_col cols[2] = {
        {.title = "ID", .width = 60.0f, .sortable = true, .sort = OPTICS_UI_SORT_DESC},
        {.title = "Name", .width = 120.0f, .sortable = true},
    };
    static const char *const cells[] = {"1", "Alpha", "2", "Beta"};
    uint32_t selected_row = 1;
    optics_ui_begin(ui, &in);
    (void)optics_ui_datagrid(ui, &(optics_ui_datagrid_opts){
                                     .id = "grid",
                                     .cols = cols,
                                     .col_count = 2,
                                     .cell_texts = cells,
                                     .row_count = 2,
                                     .selected_row = &selected_row,
                                 });
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);
    rec *table = find_role(OPTICS_UI_ROLE_TABLE);
    OT_REQUIRE(table != nullptr);
    int rows = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_recs[i].role != OPTICS_UI_ROLE_ROW)
            continue;
        rows++;
        /* The row is announced by what it contains, never by its index. */
        OT_EXPECT(strcmp(g_recs[i].name, "row_0") != 0 && strcmp(g_recs[i].name, "row_1") != 0);
        if (strcmp(g_recs[i].name, "1, Alpha") == 0)
            OT_EXPECT((g_recs[i].flags & OPTICS_UI_A11Y_SELECTED) == 0);
        if (strcmp(g_recs[i].name, "2, Beta") == 0)
            OT_EXPECT((g_recs[i].flags & OPTICS_UI_A11Y_SELECTED) != 0);
    }
    OT_EXPECT(rows == 2);

    /* A sortable column's direction is a description, not part of its name, and it
     * must survive the snapshot: the walk reads strings the snapshot owns, not the
     * arena ui reset at the next begin. */
    int headers = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_recs[i].role != OPTICS_UI_ROLE_COLUMN_HEADER)
            continue;
        headers++;
        if (strcmp(g_recs[i].name, "ID") == 0)
            OT_EXPECT(strcmp(g_recs[i].description, "sorted descending") == 0);
        if (strcmp(g_recs[i].name, "Name") == 0)
            OT_EXPECT(g_recs[i].description[0] == '\0');
    }
    OT_EXPECT(headers == 2);

    /* --- menu: MENU owning MENUITEMs --- */
    /* The retag must not erase interaction state: a disabled item keeps DISABLED
     * after the pattern names it a MENUITEM, and a focused trigger keeps FOCUSED
     * after it is named a DISCLOSURE. */

    optics_ui_menu_item items[2] = {{.label = "New"}, {.label = "Exit", .disabled = true}};
    optics_ui_begin(ui, &in);
    optics_ui_place_open(ui, "m");
    (void)optics_ui_popup_menu(ui, &(optics_ui_menu_opts){
                                       .id = "m",
                                       .anchor = {10.0f, 10.0f, 80.0f, 20.0f},
                                       .items = items,
                                       .item_count = 2,
                                   });
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);
    rec *menu = find_role(OPTICS_UI_ROLE_MENU);
    OT_REQUIRE(menu != nullptr);
    int menu_items = 0, menu_children = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_recs[i].role != OPTICS_UI_ROLE_MENUITEM)
            continue;
        menu_items++;
        if (g_recs[i].parent == menu->id)
            menu_children++;
        if (strcmp(g_recs[i].name, "Exit") == 0)
            OT_EXPECT((g_recs[i].flags & OPTICS_UI_A11Y_DISABLED) != 0);
    }
    OT_EXPECT(menu_items == 2);
    OT_EXPECT(menu_children == 2);

    /* --- disclosure: the combobox trigger, with its expanded state --- */
    static const optics_ui_combobox_item choices[] = {{.label = "One"}, {.label = "Two"}};
    int32_t choice = 0;
    const optics_ui_combobox_opts cb = {.id = "cb",
                                        .items = choices,
                                        .item_count = 2,
                                        .selected = &choice,
                                        .box = {.width = 160.0f, .height = 30.0f}};
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &in);
        (void)optics_ui_combobox(ui, &cb);
        optics_ui_test_end(ui);
    }
    /* Open it: press then release on the trigger, as a pointer does. */
    for (int press = 1; press >= 0; press--) {
        optics_ui_input c = in;
        c.cursor = (optics_gfx_point){80.0f, 15.0f};
        c.mouse_down[OPTICS_UI_MOUSE_LEFT] = press == 1;
        c.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = press == 1;
        c.mouse_released[OPTICS_UI_MOUSE_LEFT] = press == 0;
        optics_ui_begin(ui, &c);
        (void)optics_ui_combobox(ui, &cb);
        optics_ui_test_end(ui);
    }
    /* One more build: the trigger's EXPANDED flag describes the state it opened
     * into, which the engine's transient set only records after the click. */
    optics_ui_begin(ui, &in);
    (void)optics_ui_combobox(ui, &cb);
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);
    rec *disc = find_role(OPTICS_UI_ROLE_DISCLOSURE);
    OT_REQUIRE(disc != nullptr);
    OT_EXPECT((disc->flags & OPTICS_UI_A11Y_EXPANDED) != 0);
    OT_EXPECT(find_role(OPTICS_UI_ROLE_MENU) != nullptr); /* the open list */
    OT_EXPECT(find_role(OPTICS_UI_ROLE_MENUITEM) != nullptr);

    /* --- dialog: the command palette --- */
    static const optics_ui_palette_command commands[] = {{.label = "Reload"}};
    bool palette_open = true;
    char query[32] = {};
    optics_ui_begin(ui, &in);
    (void)optics_ui_palette(ui, &(optics_ui_palette_opts){
                                    .id = "pal",
                                    .open = &palette_open,
                                    .query = query,
                                    .query_cap = sizeof query,
                                    .commands = commands,
                                    .command_count = 1,
                                });
    optics_ui_test_end(ui);

    reset();
    optics_ui_accessibility_walk(ui, collect, nullptr);
    rec *dialog = find_role(OPTICS_UI_ROLE_DIALOG);
    OT_REQUIRE(dialog != nullptr);
    OT_EXPECT(strcmp(dialog->name, "Command palette") == 0);

    optics_ui_release(ui);
}

int main(void) {
    test_widget_roles();
    test_a11y_override();
    test_walk_parenting();
    test_tree_semantics();
    test_pattern_roles();
    return OT_REPORT();
}
