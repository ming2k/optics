/* test_menu.c — verification for cascading menu and menubar pattern. */

#include "../../src/render/drawlist.h"
#include "../../src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>

#include <string.h>
static const optics_gfx_color row_fill = 0xff456789u;

static bool highlighted(optics_ui *ui, optics_ui_id id) {
    optics_ui_node *row = optics_ui_find(ui, id);
    if (!row)
        return false;
    for (uint32_t i = 0; i < row->cmd_count; ++i)
        if (row->cmds[i].kind == OPTICS_UI_DRAW_RECT && row->cmds[i].color == row_fill)
            return true;
    return false;
}

typedef struct menu_probe {
    optics_ui_id trigger_id, leaf_id;
    optics_gfx_rect trigger, leaf;
    uint32_t flags;
} menu_probe;

static void inspect(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                    optics_ui_id parent, void *user) {
    (void)parent;
    menu_probe *probe = user;
    if (s->role != OPTICS_UI_ROLE_MENUITEM || !s->name)
        return;
    if (!strcmp(s->name, "Lists")) {
        probe->trigger = bounds;
        probe->trigger_id = id;
    }
    if (!strcmp(s->name, "Mix")) {
        probe->leaf = bounds;
        probe->leaf_id = id;
        probe->flags = s->flags;
    }
}

static int32_t step(optics_ui *ui, optics_ui_input *in, const optics_ui_menu_opts *menu,
                    menu_probe *probe) {
    optics_ui_begin(ui, in);
    optics_ui_push_style(
        ui, (optics_ui_style){.fields = OPTICS_UI_STYLE_BG_HOVER, .bg_hover = row_fill});
    int32_t result = optics_ui_popup_menu(ui, menu);
    optics_ui_pop_style(ui);
    optics_ui_test_end(ui);
    *probe = (menu_probe){};
    optics_ui_accessibility_walk(ui, inspect, probe);
    return result;
}

static void cascade(optics_ui *ui) {
    optics_ui_input in = {.display_size = {800, 600}, .dt_seconds = 0.05f};
    optics_ui_menu_item rows[] = {
        {.label = "Lists", .child_start = 2, .child_count = 3},
        {.label = "Copy"},
        {.label = "Mix", .checked = true, .keep_open = true},
        {.label = "Disabled", .disabled = true},
        {.label = "Close"},
    };
    optics_ui_menu_opts menu = {
        .id = "tracks", .anchor = {30, 40, 1, 1}, .items = rows, .item_count = 5, .root_count = 2};
    menu_probe probe = {};
    optics_ui_place_open(ui, menu.id);
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.trigger.w > 0 && !probe.leaf.w);
    in.cursor = (optics_gfx_point){probe.trigger.x + 12, probe.trigger.y + 12};
    step(ui, &in, &menu, &probe);
    OT_EXPECT(highlighted(ui, probe.trigger_id));
    for (int i = 0; i < 2; ++i)
        step(ui, &in, &menu, &probe);
    OT_EXPECT(!probe.leaf.w && optics_ui_anim_pending(ui));
    for (int i = 0; i < 4; ++i)
        step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.x > probe.trigger.x + probe.trigger.w + 8);
    OT_EXPECT(highlighted(ui, probe.trigger_id));
    OT_EXPECT(!highlighted(ui, probe.leaf_id));
    OT_EXPECT(probe.leaf.y == probe.trigger.y);
    OT_EXPECT(probe.flags & OPTICS_UI_A11Y_CHECKED);
    in.cursor = (optics_gfx_point){probe.trigger.x + probe.trigger.w - 10, probe.trigger.y + 40};
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.w > 0);
    in.cursor = (optics_gfx_point){probe.leaf.x + 12, probe.leaf.y + 12};
    step(ui, &in, &menu, &probe);
    OT_EXPECT(highlighted(ui, probe.trigger_id) && highlighted(ui, probe.leaf_id));
    in.mouse_down[0] = in.mouse_pressed[0] = true;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(optics_ui_place_is_open(ui, menu.id));
    in.mouse_down[0] = in.mouse_pressed[0] = false;
    in.mouse_released[0] = true;
    OT_EXPECT(step(ui, &in, &menu, &probe) == 2);
    OT_EXPECT(optics_ui_place_is_open(ui, menu.id));
    in.mouse_released[0] = false;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_ESCAPE, .pressed = true};
    step(ui, &in, &menu, &probe);
    OT_EXPECT(optics_ui_place_is_open(ui, menu.id) && !probe.leaf.w);
    step(ui, &in, &menu, &probe);
    OT_EXPECT(!optics_ui_place_is_open(ui, menu.id));

    menu.anchor.x = 790;
    optics_ui_place_open(ui, menu.id);
    in.keys[0].key = OPTICS_UI_KEY_DOWN;
    step(ui, &in, &menu, &probe);
    in.keys[0].key = OPTICS_UI_KEY_RIGHT;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.w > 0 && probe.leaf.x + probe.leaf.w < probe.trigger.x);
    OT_EXPECT(highlighted(ui, probe.trigger_id) && highlighted(ui, probe.leaf_id));
    in.keys[0].key = OPTICS_UI_KEY_LEFT;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(!probe.leaf.w && optics_ui_place_is_open(ui, menu.id));
    in.keys[0].key = OPTICS_UI_KEY_RETURN;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.w > 0);
    in.keys[0].key = OPTICS_UI_KEY_DOWN;
    step(ui, &in, &menu, &probe);
    in.keys[0].key = OPTICS_UI_KEY_RETURN;
    OT_EXPECT(step(ui, &in, &menu, &probe) == 4);
    OT_EXPECT(!optics_ui_place_is_open(ui, menu.id));

    /* Click opens immediately. A long child must scroll its last item into
     * view on Up from the first item, then dismiss as a unit on outside press. */
    optics_ui_menu_item many[32] = {};
    many[0] = (optics_ui_menu_item){.label = "Lists", .child_start = 1, .child_count = 31};
    for (int i = 1; i < 31; ++i)
        many[i].label = "List";
    many[31].label = "Mix";
    menu.items = many;
    menu.root_count = 1;
    menu.item_count = 32;
    menu.anchor = (optics_gfx_rect){15, 15, 1, 1};
    in = (optics_ui_input){.display_size = {430, 180}, .dt_seconds = 0.016f};
    optics_ui_place_open(ui, menu.id);
    step(ui, &in, &menu, &probe);
    in.cursor = (optics_gfx_point){probe.trigger.x + 10, probe.trigger.y + 10};
    in.mouse_pressed[0] = in.mouse_down[0] = true;
    step(ui, &in, &menu, &probe);
    in.mouse_pressed[0] = in.mouse_down[0] = false;
    in.mouse_released[0] = true;
    step(ui, &in, &menu, &probe);
    in.mouse_released[0] = false;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_UP, .pressed = true};
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.w > 0 && probe.leaf.y >= 0 && probe.leaf.y + probe.leaf.h <= 180);
    in.key_count = 0;
    /* A jump beyond the overscan must stage the destination in this frame. */
    in.cursor = (optics_gfx_point){probe.leaf.x + 10, 90};
    in.scroll_y = 32;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(!probe.leaf.w);
    in.scroll_y = 0;
    in.scroll_pixels_y = -1200;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(probe.leaf.w > 0 && probe.leaf.y + probe.leaf.h <= 180);
    in.scroll_pixels_y = 0;
    in.cursor = (optics_gfx_point){425, 170};
    in.mouse_pressed[0] = in.mouse_down[0] = true;
    step(ui, &in, &menu, &probe);
    OT_EXPECT(!optics_ui_place_is_open(ui, menu.id));
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_menubar_item mb_items[2] = {
        {.title = "File", .menu_id = "file_menu"},
        {.title = "Edit", .menu_id = "edit_menu"},
    };

    optics_ui_menu_item file_items[4] = {
        {.label = "New", .shortcut = "Ctrl+N"},
        {.label = "Open...", .shortcut = "Ctrl+O"},
        {.is_separator = true},
        {.label = "Exit", .disabled = true},
    };

    optics_ui_input in = {.display_size = {800, 600}, .dt_seconds = 0.016f};
    optics_gfx_rect anchor = {};

    optics_ui_menubar_opts mb_opts = {
        .id = "mb",
        .items = mb_items,
        .item_count = 2,
        .out_anchor = &anchor,
    };

    /* Frame 1: Neutral pass to layout menubar */
    optics_ui_begin(ui, &in);
    int32_t open_menu = optics_ui_menubar(ui, &mb_opts);
    OT_EXPECT(open_menu == -1);
    optics_ui_test_end(ui);

    /* Frame 2: Click on "File" button (x ~ 15, y ~ 10) */
    in.cursor = (optics_gfx_point){15.0f, 10.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_menubar(ui, &mb_opts);
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    open_menu = optics_ui_menubar(ui, &mb_opts);
    OT_EXPECT(open_menu == 0);
    OT_EXPECT(anchor.w > 0.0f);

    /* Render popup menu for "file_menu" anchored to the File button */
    int32_t act = optics_ui_popup_menu(
        ui, &(optics_ui_menu_opts){
                .id = "file_menu", .anchor = anchor, .items = file_items, .item_count = 4});
    OT_EXPECT(act == -1); /* None clicked yet */
    optics_ui_test_end(ui);

    /* Frame 3: Click on "Open..." inside popup menu (item 1, y ~ anchor.y + anchor.h + 28 + 14) */
    in.cursor = (optics_gfx_point){anchor.x + 40.0f, anchor.y + anchor.h + 38.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    optics_ui_menubar(ui, &mb_opts);
    optics_ui_popup_menu(
        ui, &(optics_ui_menu_opts){
                .id = "file_menu", .anchor = anchor, .items = file_items, .item_count = 4});
    optics_ui_test_end(ui);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_menubar(ui, &mb_opts);
    act = optics_ui_popup_menu(
        ui, &(optics_ui_menu_opts){
                .id = "file_menu", .anchor = anchor, .items = file_items, .item_count = 4});
    OT_EXPECT(act == 1); /* "Open..." clicked! */
    optics_ui_test_end(ui);

    /* Frame 4: Menu should now be closed */
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    open_menu = optics_ui_menubar(ui, &mb_opts);
    OT_EXPECT(open_menu == -1);
    optics_ui_test_end(ui);

    /* Frame 5: Re-open menu programmatically and navigate via keyboard */
    optics_ui_place_open(ui, "file_menu");
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_DOWN, .pressed = true};
    optics_ui_begin(ui, &in);
    act = optics_ui_popup_menu(
        ui, &(optics_ui_menu_opts){
                .id = "file_menu", .anchor = anchor, .items = file_items, .item_count = 4});
    OT_EXPECT(act == -1);
    optics_ui_test_end(ui);

    /* Press Return -> activates item 0 ("New") */
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RETURN, .pressed = true};
    optics_ui_begin(ui, &in);
    act = optics_ui_popup_menu(
        ui, &(optics_ui_menu_opts){
                .id = "file_menu", .anchor = anchor, .items = file_items, .item_count = 4});
    OT_EXPECT(act == 0); /* "New" activated via keyboard Return */
    optics_ui_test_end(ui);

    cascade(ui);
    optics_ui_release(ui);
    return OT_REPORT();
}
