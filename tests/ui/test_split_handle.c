/* test_split_handle.c — split divider drags relative to the press, on both axes. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui/patterns.h>

/* [lead][pane: size][rest] along the chosen axis. */
static bool build(optics_ui *ui, const optics_ui_input *in, optics_ui_axis axis, float lead,
                  float *size) {
    optics_ui_begin(ui, in);
    const optics_ui_theme theme = optics_ui_get_theme(ui);
    const optics_ui_layout_opts box = {.box = {.flex = 1.0f}, .cross = OPTICS_UI_STRETCH};
    if (axis == OPTICS_UI_COLUMN)
        optics_ui_column_begin(ui, &box);
    else
        optics_ui_row_begin(ui, &box);
    optics_ui_spacer(ui, lead);
    const optics_ui_id leading = optics_ui_current_id(ui, "leading");
    const optics_ui_id trailing = optics_ui_current_id(ui, "trailing");
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = "leading",
                                           .width = axis == OPTICS_UI_ROW ? *size : 0.0f,
                                           .height = axis == OPTICS_UI_COLUMN ? *size : 0.0f},
                                   .bg = theme.color_surface,
                               });
    optics_ui_close(ui);
    const bool changed = optics_ui_split_handle(ui, "split", size,
                                                &(optics_ui_split_opts){
                                                    .axis = axis,
                                                    .min_size = 40.0f,
                                                    .max_size = 300.0f,
                                                    .handle_width = 1.0f,
                                                    .hit_expand = 4.0f,
                                                });
    const optics_ui_response split_r = optics_ui_get_response(ui);
    OT_EXPECT(((split_r.state & OPTICS_UI_STATE_DRAGGED) != 0) == split_r.pressed);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = "trailing", .flex = 1.0f},
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = theme.color_surface_sunken,
                               });
    /* The grab area takes priority over an interactive widget that reaches it. */
    const optics_ui_response button =
        optics_ui_button(ui, &(optics_ui_button_opts){
                                 .box = {.id = "trailing_button", .flex = 1.0f},
                                 .variant = OPTICS_UI_BUTTON_SUBTLE,
                                 .skip_tab = true,
                             });
    OT_EXPECT(!button.clicked);
    optics_ui_close(ui);
    optics_ui_close(ui);
    optics_ui_test_end(ui);
    const optics_ui_node *before = optics_ui_find(ui, leading);
    const optics_ui_node *after = optics_ui_find(ui, trailing);
    OT_REQUIRE(before && after);
    const optics_gfx_rect a = optics_ui_node_bounds(before);
    const optics_gfx_rect b = optics_ui_node_bounds(after);
    if (axis == OPTICS_UI_ROW) {
        OT_EXPECT_NEAR(a.x + a.w, b.x, 0.01f);
        OT_EXPECT_NEAR(b.x, lead + *size, 0.01f);
    } else {
        OT_EXPECT_NEAR(a.y + a.h, b.y, 0.01f);
        OT_EXPECT_NEAR(b.y, lead + *size, 0.01f);
    }
    return changed;
}

static void expect_clean_boundary(optics_ui *ui, bool stacked, uint32_t edge) {
    optics_gfx_canvas *canvas = nullptr;
    const optics_gfx_canvas_desc desc = OPTICS_GFX_INIT(
        canvas_desc, .backend = OPTICS_GFX_CANVAS_BACKEND_CPU, .width = 600, .height = 400);
    OT_REQUIRE(optics_gfx_canvas_create(&desc, &canvas) == OPTICS_GFX_OK);
    const optics_ui_theme theme = optics_ui_get_theme(ui);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .clear_color = &theme.color_bg}) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    uint32_t stride = 0;
    const uint8_t *pixels = optics_gfx_canvas_cpu_pixels(canvas, nullptr, nullptr, &stride);
    OT_REQUIRE(pixels);
    for (uint32_t i = edge - 6; i < edge + 6; i++) {
        uint8_t rgba[4];
        optics_gfx_color_unpack(i < edge ? theme.color_surface : theme.color_surface_sunken,
                                &rgba[0], &rgba[1], &rgba[2], &rgba[3]);
        const uint32_t x = stacked ? 200 : i;
        const uint32_t y = stacked ? i : 200;
        OT_EXPECT_MEM_EQ(pixels + (size_t)y * stride + x * 4u, rgba, sizeof rgba);
    }
    optics_gfx_canvas_release(canvas);
}

static void drag_case(optics_ui *ui, optics_ui_axis axis) {
    const bool col = axis == OPTICS_UI_COLUMN;
    const float lead = 50.0f;
    float size = 100.0f;
    optics_ui_input in = {.display_size = {600, 400}, .dt_seconds = 0.016f};
    const optics_ui_cursor_hint resize =
        col ? OPTICS_UI_CURSOR_RESIZE_NS : OPTICS_UI_CURSOR_RESIZE_EW;

    OT_EXPECT(!build(ui, &in, axis, lead, &size));
    const uint32_t edge = (uint32_t)(lead + size);
    expect_clean_boundary(ui, col, edge);

    const float grab_before = lead + size - 3.0f;
    in.cursor =
        col ? (optics_gfx_point){200.0f, grab_before} : (optics_gfx_point){grab_before, 200.0f};
    OT_EXPECT(!build(ui, &in, axis, lead, &size));
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == resize);
    expect_clean_boundary(ui, col, edge);

    const float grab = lead + size + 3.0f;
    in.cursor = col ? (optics_gfx_point){200.0f, grab} : (optics_gfx_point){grab, 200.0f};
    OT_EXPECT(!build(ui, &in, axis, lead, &size));
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == resize);
    expect_clean_boundary(ui, col, edge);
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    OT_EXPECT(!build(ui, &in, axis, lead, &size)); /* press alone moves nothing */
    OT_EXPECT(size == 100.0f);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == resize);
    expect_clean_boundary(ui, col, edge);

    /* Drag +30: the pane grows by exactly the travel, wherever it sits. */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    if (col)
        in.cursor.y += 30.0f;
    else
        in.cursor.x += 30.0f;
    OT_EXPECT(build(ui, &in, axis, lead, &size));
    OT_EXPECT(size == 130.0f);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == resize);

    /* Far past the limit clamps to max_size; capture holds off the strip. */
    if (col)
        in.cursor.y += 1000.0f;
    else
        in.cursor.x += 1000.0f;
    OT_EXPECT(build(ui, &in, axis, lead, &size));
    OT_EXPECT(size == 300.0f);

    /* Release ends the drag: further motion changes nothing. */
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    (void)build(ui, &in, axis, lead, &size);
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    in.cursor = (optics_gfx_point){10.0f, 10.0f};
    OT_EXPECT(!build(ui, &in, axis, lead, &size));
    OT_EXPECT(size == 300.0f);

    /* Keyboard: Tab focuses the handle (the only Tab stop), then the arrow
     * keys along its axis step it, and Home jumps to min_size. */
    const optics_ui_input idle = {.display_size = {600, 400}, .dt_seconds = 0.016f};
    optics_ui_input key = idle;
    key.key_count = 1;
    key.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_TAB, .pressed = true};
    (void)build(ui, &key, axis, lead, &size);
    key.keys[0] =
        (optics_ui_key_event){.key = col ? OPTICS_UI_KEY_UP : OPTICS_UI_KEY_LEFT, .pressed = true};
    OT_EXPECT(build(ui, &key, axis, lead, &size));
    OT_EXPECT(size == 292.0f);
    /* The cross-axis arrows are not the handle's. */
    key.keys[0] =
        (optics_ui_key_event){.key = col ? OPTICS_UI_KEY_LEFT : OPTICS_UI_KEY_UP, .pressed = true};
    OT_EXPECT(!build(ui, &key, axis, lead, &size));
    key.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_HOME, .pressed = true};
    OT_EXPECT(build(ui, &key, axis, lead, &size));
    OT_EXPECT(size == 40.0f);
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = optics_ui_theme_dark()}, &ui) ==
              OPTICS_GFX_OK);
    drag_case(ui, OPTICS_UI_ROW);
    optics_ui_release(ui);

    ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = optics_ui_theme_default()}, &ui) ==
              OPTICS_GFX_OK);
    drag_case(ui, OPTICS_UI_COLUMN);
    optics_ui_release(ui);
    return OT_REPORT();
}
