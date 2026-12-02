/* test_split_handle.c — split divider drags relative to the press, on both axes. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>

/* [lead][pane: size][handle][rest] along `axis`, lead offsetting the pane from
 * the window origin. */
static bool build(optics_ui *ui, const optics_ui_input *in, optics_ui_axis axis, float lead,
                  float *size) {
    optics_ui_begin(ui, in);
    const optics_ui_layout_opts box = {.box = {.flex = 1.0f}, .cross = OPTICS_UI_STRETCH};
    if (axis == OPTICS_UI_COLUMN)
        optics_ui_column_begin(ui, &box);
    else
        optics_ui_row_begin(ui, &box);
    optics_ui_spacer(ui, lead);
    optics_ui_column_begin(ui,
                           &(optics_ui_layout_opts){
                               .box = axis == OPTICS_UI_COLUMN ? (optics_ui_box){.height = *size}
                                                               : (optics_ui_box){.width = *size},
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
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.flex = 1.0f}});
    optics_ui_close(ui);
    optics_ui_close(ui);
    optics_ui_test_end(ui);
    return changed;
}

static void drag_case(optics_ui *ui, optics_ui_axis axis) {
    const bool col = axis == OPTICS_UI_COLUMN;
    const float lead = 50.0f;
    float size = 100.0f;
    optics_ui_input in = {.display_size = {600, 400}, .dt_seconds = 0.016f};

    OT_EXPECT(!build(ui, &in, axis, lead, &size));
    OT_EXPECT(!build(ui, &in, axis, lead, &size));

    /* Handle centre: lead + pane + half of (1 + 2*4). */
    const float grab = lead + size + 4.5f;
    in.cursor = col ? (optics_gfx_point){200.0f, grab} : (optics_gfx_point){grab, 200.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    OT_EXPECT(!build(ui, &in, axis, lead, &size)); /* press alone moves nothing */
    OT_EXPECT(size == 100.0f);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) ==
              (col ? OPTICS_UI_CURSOR_RESIZE_NS : OPTICS_UI_CURSOR_RESIZE_EW));

    /* Drag +30: the pane grows by exactly the travel, wherever it sits. */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    if (col)
        in.cursor.y += 30.0f;
    else
        in.cursor.x += 30.0f;
    OT_EXPECT(build(ui, &in, axis, lead, &size));
    OT_EXPECT(size == 130.0f);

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
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    drag_case(ui, OPTICS_UI_ROW);
    optics_ui_release(ui);

    ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    drag_case(ui, OPTICS_UI_COLUMN);
    optics_ui_release(ui);
    return OT_REPORT();
}
