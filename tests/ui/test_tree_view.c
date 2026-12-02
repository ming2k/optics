/* test_tree_view.c — verification for hierarchical tree view pattern. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>
#include <string.h>

/* The fixed arguments of every case in this file, merged into a copy of the
 * case's options. */
static optics_ui_tree_action tree_view(optics_ui *ui, const char *id, optics_ui_tree_item *items,
                                       uint32_t item_count, const optics_ui_tree_opts *base) {
    optics_ui_tree_opts o = *base;
    o.id = id;
    o.items = items;
    o.item_count = item_count;
    return optics_ui_tree_view(ui, &o);
}

static optics_ui_input key_input(int key) {
    optics_ui_input in = {.display_size = {600, 400}, .dt_seconds = 0.016f, .key_count = 1};
    in.keys[0] = (optics_ui_key_event){.key = key, .pressed = true};
    return in;
}

/* One frame: a 3-row-tall scrolling tree of 10 leaves, then a button after it. */
static optics_ui_tree_action scroll_frame(optics_ui *ui, const optics_ui_input *in,
                                          optics_ui_tree_item *items, optics_ui_id *button) {
    optics_ui_begin(ui, in);
    const optics_ui_tree_action a = optics_ui_tree_view(
        ui, &(optics_ui_tree_opts){
                .id = "t", .items = items, .item_count = 10, .height = 78.0f, .row_height = 26.0f});
    *button = optics_ui_button(ui, &(optics_ui_button_opts){.label = "after"}).id;
    for (uint32_t i = 0; a.kind == OPTICS_UI_TREE_ACTION_SELECT && i < 10; i++)
        items[i].selected = i == a.index; /* the caller owns selection */
    optics_ui_test_end(ui);
    return a;
}

static void focus_and_scroll_cases(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    optics_ui_tree_item items[10];
    static const char *const NAMES[10] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j"};
    for (uint32_t i = 0; i < 10; i++)
        items[i] = (optics_ui_tree_item){.label = NAMES[i], .is_leaf = true};
    optics_ui_id button = 0;
    const optics_ui_input idle = {.display_size = {600, 400}, .dt_seconds = 0.016f};
    (void)scroll_frame(ui, &idle, items, &button);
    (void)scroll_frame(ui, &idle, items, &button);

    /* Without focus in the tree, arrow keys are not the tree's. */
    optics_ui_input in = key_input(OPTICS_UI_KEY_DOWN);
    OT_EXPECT(scroll_frame(ui, &in, items, &button).kind == OPTICS_UI_TREE_ACTION_NONE);

    /* A click on a row selects it and puts focus in the tree. */
    in = idle;
    in.cursor = (optics_gfx_point){60.0f, 13.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    (void)scroll_frame(ui, &in, items, &button);
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_tree_action a = scroll_frame(ui, &in, items, &button);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT && a.index == 0);

    /* End jumps to the last row and scrolls it into view (one frame to
     * present the move, one to scroll, one to present the scroll). */
    in = key_input(OPTICS_UI_KEY_END);
    a = scroll_frame(ui, &in, items, &button);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT && a.index == 9);
    for (int f = 0; f < 3; f++)
        (void)scroll_frame(ui, &idle, items, &button);
    {
        const optics_ui_node *scroll = optics_ui_node_first_child(optics_ui_root(ui));
        const optics_ui_node *column = optics_ui_node_first_child(scroll);
        const optics_ui_node *last = optics_ui_node_first_child(column);
        while (optics_ui_node_next_sibling(last))
            last = optics_ui_node_next_sibling(last);
        const optics_gfx_rect view = optics_ui_node_bounds(scroll);
        const optics_gfx_rect row = optics_ui_node_bounds(last);
        OT_EXPECT(row.y >= view.y - 0.5f);
        OT_EXPECT(row.y + row.h <= view.y + view.h + 0.5f);
    }

    /* Home returns to the first row; focus moved with the cursor, so the
     * keys keep working after it. */
    in = key_input(OPTICS_UI_KEY_HOME);
    a = scroll_frame(ui, &in, items, &button);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT && a.index == 0);
    in = key_input(OPTICS_UI_KEY_DOWN);
    a = scroll_frame(ui, &in, items, &button);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT && a.index == 1);

    /* The tree is one Tab stop: Tab from its row lands on the button after
     * it, not on the next row. */
    in = key_input(OPTICS_UI_KEY_TAB);
    (void)scroll_frame(ui, &in, items, &button);
    OT_EXPECT(optics_ui_focused(ui, button));

    optics_ui_release(ui);
}

/* ---- Stable per-item identity (rows keyed on optics_ui_tree_item.id) ---- */

/* A tiny outliner model, rebuilt into the frame's item array every frame the way
 * a real one is: a collapsed subtree's rows are simply absent, so every row after
 * it moves down. That is the situation a positional row key cannot survive. */
typedef struct model_row {
    optics_ui_id id;
    const char *label;
    int32_t parent; /* index of the parent row, -1 = root */
} model_row;

static const model_row MODEL[] = {
    {.id = 1, .label = "A", .parent = -1},
    {.id = 2, .label = "A1", .parent = 0},
    {.id = 3, .label = "B", .parent = -1},
    {.id = 4, .label = "B1", .parent = 2},
};
#define MODEL_COUNT (uint32_t)(sizeof MODEL / sizeof MODEL[0])

static bool model_has_children(uint32_t i) {
    for (uint32_t j = 0; j < MODEL_COUNT; j++)
        if (MODEL[j].parent == (int32_t)i)
            return true;
    return false;
}

static bool model_visible(const bool *open, uint32_t i) {
    for (int32_t p = MODEL[i].parent; p >= 0; p = MODEL[p].parent)
        if (!open[p])
            return false;
    return true;
}

static uint32_t build_items(optics_ui_tree_item *out, bool a_open) {
    const bool open[MODEL_COUNT] = {a_open, true, true, true};
    uint32_t n = 0;
    for (uint32_t i = 0; i < MODEL_COUNT; i++) {
        if (!model_visible(open, i))
            continue;
        uint32_t depth = 0;
        for (int32_t p = MODEL[i].parent; p >= 0; p = MODEL[p].parent)
            depth++;
        out[n++] = (optics_ui_tree_item){
            .id = MODEL[i].id,
            .label = MODEL[i].label,
            .depth = depth,
            .is_leaf = !model_has_children(i),
            .expanded = open[i],
        };
    }
    return n;
}

/* The row whose accessible name is `label` (rows are TREEITEMs), or nullptr. */
static const optics_ui_node *row_named(const optics_ui_node *n, const char *label) {
    optics_ui_semantics sem = {};
    if (optics_ui_node_semantics(n, &sem) && sem.role == OPTICS_UI_ROLE_TREEITEM && sem.name &&
        strcmp(sem.name, label) == 0)
        return n;
    for (const optics_ui_node *c = optics_ui_node_first_child(n); c;
         c = optics_ui_node_next_sibling(c)) {
        const optics_ui_node *r = row_named(c, label);
        if (r)
            return r;
    }
    return nullptr;
}

static optics_ui_id row_id_named(optics_ui *ui, const char *label) {
    const optics_ui_node *r = row_named(optics_ui_root(ui), label);
    return r ? optics_ui_node_id(r) : 0;
}

static optics_ui_tree_action model_frame(optics_ui *ui, const optics_ui_input *in,
                                         optics_ui_tree_item *items, uint32_t *count, bool a_open) {
    *count = build_items(items, a_open);
    optics_ui_begin(ui, in);
    const optics_ui_tree_action a = optics_ui_tree_view(
        ui, &(optics_ui_tree_opts){
                .id = "model", .label = "Model", .items = items, .item_count = *count});
    optics_ui_test_end(ui);
    return a;
}

static void stable_identity_cases(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    optics_ui_tree_item items[MODEL_COUNT] = {};
    uint32_t count = 0;
    const optics_ui_input idle = {.display_size = {600, 400}, .dt_seconds = 0.016f};

    /* Everything open: A, A1, B, B1. Click B (row 2, y = 2*26 + 13) to put
     * focus and the keyboard cursor there. */
    (void)model_frame(ui, &idle, items, &count, true);
    (void)model_frame(ui, &idle, items, &count, true);
    optics_ui_input in = idle;
    in.cursor = (optics_gfx_point){60.0f, 65.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    (void)model_frame(ui, &in, items, &count, true);
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    const optics_ui_tree_action clicked = model_frame(ui, &in, items, &count, true);
    OT_EXPECT(clicked.kind == OPTICS_UI_TREE_ACTION_SELECT && clicked.index == 2);
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;

    const optics_ui_id a1_row = row_id_named(ui, "A1");
    const optics_ui_id b_row = row_id_named(ui, "B");
    OT_REQUIRE(a1_row != 0 && b_row != 0);
    OT_EXPECT(optics_ui_focused(ui, b_row));

    /* Collapse A: the array shrinks to A, B, B1, so B moves from index 2 to 1.
     * Its row keeps its own node, and focus stays on B instead of sliding onto
     * whatever now sits at B's old index. */
    (void)model_frame(ui, &idle, items, &count, false);
    OT_EXPECT(count == 3);
    const optics_ui_id b_row_after = row_id_named(ui, "B");
    const optics_ui_id b1_row = row_id_named(ui, "B1");
    OT_REQUIRE(b_row_after != 0 && b1_row != 0);
    OT_EXPECT(b_row_after == b_row); /* same item, same node */
    OT_EXPECT(b1_row != a1_row);     /* no node recycled from the hidden row */
    OT_EXPECT(optics_ui_focused(ui, b_row_after));
    OT_EXPECT(!optics_ui_focused(ui, b1_row));

    /* The cursor followed the item too: Down from B lands on B1, which is now
     * index 2 rather than the index B used to have. */
    optics_ui_input down = key_input(OPTICS_UI_KEY_DOWN);
    const optics_ui_tree_action moved = model_frame(ui, &down, items, &count, false);
    OT_EXPECT(moved.kind == OPTICS_UI_TREE_ACTION_SELECT && moved.index == 2);

    /* Re-opening restores the hidden row under its own identity. */
    (void)model_frame(ui, &idle, items, &count, true);
    OT_EXPECT(row_id_named(ui, "A1") == a1_row);

    optics_ui_release(ui);
}

/* A selection the caller leaves inside a collapsed subtree must not cost the
 * tree its keyboard cursor, its focus, or its Tab stop: WAI-ARIA moves all
 * three to the collapsed ancestor. */
static void hidden_selection_cases(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    optics_ui_tree_item items[4] = {
        {.id = 1, .label = "Root", .is_leaf = false, .expanded = true},
        {.id = 2, .label = "Child", .depth = 1, .is_leaf = true, .selected = true},
        {.id = 3, .label = "Other", .is_leaf = true},
        {.id = 4, .label = "Tail", .is_leaf = true},
    };
    const optics_ui_input idle = {.display_size = {600, 400}, .dt_seconds = 0.016f};
    const optics_ui_tree_opts opts = {.id = "hid", .items = items, .item_count = 4};

    /* Two frames so the rows have presented geometry to click. */
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &idle);
        (void)optics_ui_tree_view(ui, &opts);
        optics_ui_test_end(ui);
    }
    /* Click the selected row (Child, row 1) so focus really is inside the tree. */
    optics_ui_input in = idle;
    in.cursor = (optics_gfx_point){60.0f, 39.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    (void)optics_ui_tree_view(ui, &opts);
    optics_ui_test_end(ui);
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    (void)optics_ui_tree_view(ui, &opts);
    optics_ui_test_end(ui);

    /* Collapse Root over the selection. */
    items[0].expanded = false;
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &idle);
        (void)optics_ui_tree_view(ui, &opts);
        optics_ui_test_end(ui);
    }

    /* The cursor is the collapsed ancestor now, not the hidden child: Up from the
     * first row goes nowhere, while Down moves to the next *shown* row. A cursor
     * left on the hidden row would answer Up with a jump to Root instead. */
    optics_ui_input up = key_input(OPTICS_UI_KEY_UP);
    optics_ui_begin(ui, &up);
    const optics_ui_tree_action a_up = optics_ui_tree_view(ui, &opts);
    optics_ui_test_end(ui);
    OT_EXPECT(a_up.kind == OPTICS_UI_TREE_ACTION_NONE);

    optics_ui_input down = key_input(OPTICS_UI_KEY_DOWN);
    optics_ui_begin(ui, &down);
    const optics_ui_tree_action a_down = optics_ui_tree_view(ui, &opts);
    optics_ui_test_end(ui);
    OT_EXPECT(a_down.kind == OPTICS_UI_TREE_ACTION_SELECT && a_down.index == 2);

    /* The tree still owns exactly one Tab stop, so Tab from it lands on the
     * widget after it instead of escaping into nothing. */
    optics_ui_input tab = key_input(OPTICS_UI_KEY_TAB);
    optics_ui_begin(ui, &tab);
    (void)optics_ui_tree_view(ui, &opts);
    const optics_ui_id button = optics_ui_button(ui, &(optics_ui_button_opts){.label = "after"}).id;
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_focused(ui, button));

    optics_ui_release(ui);
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_tree_item items[4] = {
        {.id = 1, .label = "Project", .depth = 0, .is_leaf = false, .expanded = false},
        {.id = 2, .label = "src", .depth = 1, .is_leaf = false, .expanded = false},
        {.id = 3, .label = "main.c", .depth = 2, .is_leaf = true, .expanded = false, .badge = "C"},
        {.id = 4,
         .label = "README.md",
         .depth = 1,
         .is_leaf = true,
         .expanded = false,
         .badge = "MD"},
    };

    optics_ui_tree_opts opts = {
        .label = "Files",
        .row_height = 26.0f,
        .indent_per_level = 16.0f,
    };

    optics_ui_input in = {.display_size = {600, 400}, .dt_seconds = 0.016f};

    /* Frame 1: Neutral pass to layout rows */
    optics_ui_begin(ui, &in);
    optics_ui_tree_action a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_NONE);
    optics_ui_test_end(ui);

    /* Frame 2: Click on chevron of item 0 (x ~ 10, y ~ 13) */
    in.cursor = (optics_gfx_point){10.0f, 13.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_TOGGLE);
    OT_EXPECT(a.index == 0);
    OT_EXPECT(items[0].expanded == true);
    optics_ui_test_end(ui);

    /* Frame 3: "src" is still collapsed, so "main.c" is hidden and "README.md"
     * (item 3) is the third visible row (x ~ 60, y ~ 26*2 + 13 = 65). */
    in.cursor = (optics_gfx_point){60.0f, 65.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT);
    OT_EXPECT(a.index == 3);
    optics_ui_test_end(ui);

    /* Keyboard: Up from README.md skips the hidden main.c and lands on src. */
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_UP, .pressed = true};
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT);
    OT_EXPECT(a.index == 1);
    optics_ui_test_end(ui);

    /* Right expands src; a second Right steps into its first child. */
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RIGHT, .pressed = true};
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_TOGGLE);
    OT_EXPECT(a.index == 1);
    OT_EXPECT(items[1].expanded);
    optics_ui_test_end(ui);

    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT);
    OT_EXPECT(a.index == 2);
    optics_ui_test_end(ui);

    /* Left on a leaf steps to its parent. */
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_LEFT, .pressed = true};
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT);
    OT_EXPECT(a.index == 1);
    optics_ui_test_end(ui);

    /* A caller-marked selection is the keyboard cursor: Down from Project. */
    items[0].selected = true;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_DOWN, .pressed = true};
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_SELECT);
    OT_EXPECT(a.index == 1);
    optics_ui_test_end(ui);
    items[0].selected = false;

    /* Return activates the cursor row. */
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RETURN, .pressed = true};
    optics_ui_begin(ui, &in);
    a = tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(a.kind == OPTICS_UI_TREE_ACTION_ACTIVATE);
    OT_EXPECT(a.index == 1);
    optics_ui_test_end(ui);

    /* Visible rows are the tree column's children (the column is the first
     * child of the implicit root): all four while everything is open, one once Project collapses.
     */
    in.key_count = 0;
    optics_ui_begin(ui, &in);
    (void)tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(optics_ui_node_child_count(optics_ui_node_first_child(optics_ui_root(ui))) == 4);
    optics_ui_test_end(ui);

    items[0].expanded = false;
    optics_ui_begin(ui, &in);
    (void)tree_view(ui, "my_tree", items, 4, &opts);
    OT_EXPECT(optics_ui_node_child_count(optics_ui_node_first_child(optics_ui_root(ui))) == 1);
    optics_ui_test_end(ui);

    optics_ui_release(ui);

    focus_and_scroll_cases();
    stable_identity_cases();
    hidden_selection_cases();
    return OT_REPORT();
}
