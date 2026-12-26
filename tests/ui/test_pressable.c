/* test_pressable.c — composable single-target interaction containers. */

#include "../../libs/ui/src/render/drawlist.h"
#include "../../libs/ui/src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static optics_ui_response build_pressable(optics_ui *ui) {
    optics_ui_response response = optics_ui_pressable_begin(
        ui,
        &(optics_ui_pressable_opts){.label = "Play track",
                                    .layout = {
                                        .box = {.id = "track-7", .width = 240.0f, .height = 76.0f},
                                        .gap = 8.0f,
                                        .padding = optics_ui_insets_all(8.0f),
                                        .cross = OPTICS_UI_CENTER,
                                        .corner_radii = optics_gfx_corner_radii_uniform(12.0f),
                                    }});
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHEVRON_RIGHT, .size = 24.0f});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "A track title"});
    optics_ui_pressable_end(ui);
    return response;
}

static void test_complete_row_is_one_hit_target(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    OT_EXPECT(!build_pressable(ui).hovered);
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){220.0f, 60.0f}; /* trailing whitespace, past both children */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_response pressed = build_pressable(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(pressed.hovered);
    OT_EXPECT(pressed.pressed);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);

    in = IN0;
    in.cursor = (optics_gfx_point){220.0f, 60.0f};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_response released = build_pressable(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(released.clicked);

    optics_ui_release(ui);
}

static uint32_t count_cmds(optics_ui *ui, optics_ui_draw_kind kind) {
    const optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "track-7"));
    uint32_t count = 0;
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        count += n->cmds[i].kind == kind;
    return count;
}

/* ADR-0058: a pointer click focuses the pressable but leaves no ring and no
 * lingering wash; keyboard traversal shows the ring, and an explicit
 * transparent accent style atom suppresses it. */
static void test_focus_ring_is_keyboard_only(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    build_pressable(ui);
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){100.0f, 30.0f};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    build_pressable(ui);
    optics_ui_test_end(ui);

    in = IN0;
    in.cursor = (optics_gfx_point){100.0f, 30.0f};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    OT_EXPECT(build_pressable(ui).clicked);
    optics_ui_test_end(ui);

    /* Pointer leaves; let the hover wash settle. */
    in = IN0;
    in.cursor = (optics_gfx_point){390.0f, 190.0f};
    optics_ui_response settled = {};
    for (int i = 0; i < 120; i++) {
        optics_ui_begin(ui, &in);
        settled = build_pressable(ui);
        optics_ui_test_end(ui);
    }
    OT_EXPECT(settled.focused);
    OT_EXPECT(count_cmds(ui, OPTICS_UI_DRAW_BORDER) == 0);
    OT_EXPECT(count_cmds(ui, OPTICS_UI_DRAW_RECT) == 0);

    /* Keyboard traversal makes the focus visible. */
    optics_ui_input tab = in;
    tab.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_TAB, .pressed = true};
    tab.key_count = 1;
    optics_ui_begin(ui, &tab);
    build_pressable(ui);
    optics_ui_test_end(ui);
    optics_ui_begin(ui, &in);
    OT_EXPECT(build_pressable(ui).focused);
    optics_ui_test_end(ui);
    OT_EXPECT(count_cmds(ui, OPTICS_UI_DRAW_BORDER) == 1);

    optics_ui_begin(ui, &in);
    optics_ui_push_style(ui, (optics_ui_style){.fields = OPTICS_UI_STYLE_ACCENT, .accent = 0});
    build_pressable(ui);
    optics_ui_pop_style(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(count_cmds(ui, OPTICS_UI_DRAW_BORDER) == 0);

    optics_ui_release(ui);
}

/* A pressable with axis = COLUMN stacks its children vertically; the zero
 * value keeps the historical row. Interactive cards (artwork over a caption)
 * depend on this: the Rust `column().id(..)` builder used to come out as a row. */
static void test_column_axis_stacks_children(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    for (int pass = 0; pass < 2; pass++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_pressable_begin(
            ui, &(optics_ui_pressable_opts){
                    .label = "Album", .axis = OPTICS_UI_COLUMN, .layout = {.box = {.id = "card"}}});
        optics_ui_spacer(ui, 0.0f);
        optics_ui_image(
            ui, &(optics_ui_image_opts){.box = {.id = "art"}, .width = 60.0f, .height = 60.0f});
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "caption"}, .text = "Title"});
        optics_ui_pressable_end(ui);
        optics_ui_test_end(ui);
    }

    const optics_ui_node *card = optics_ui_find(ui, optics_ui_current_id(ui, "card"));
    OT_EXPECT(card != nullptr);
    if (card) {
        OT_EXPECT(card->axis == OPTICS_UI_COLUMN);
        /* Walk to the image and the caption (after the leading spacer). */
        const optics_ui_node *art = card->first_child ? card->first_child->next_sibling : nullptr;
        const optics_ui_node *caption = art ? art->next_sibling : nullptr;
        OT_EXPECT(art != nullptr && caption != nullptr);
        if (art && caption) {
            optics_gfx_rect a = optics_ui_node_bounds(art);
            optics_gfx_rect c = optics_ui_node_bounds(caption);
            OT_EXPECT(c.y >= a.y + a.h - 0.5f); /* caption sits under the artwork */
            OT_EXPECT(c.x < a.x + a.w);         /* not beside it */
        }
    }
    optics_ui_release(ui);
}

int main(void) {
    test_complete_row_is_one_hit_target();
    test_focus_ring_is_keyboard_only();
    test_column_axis_stacks_children();
    return OT_REPORT();
}
