/* test_checkbox.c — checkbox toggle detection. */

#include "../../libs/ui/src/render/paint_bounds.h"
#include "optics_test.h"
#include "ui_test.h"
#include <math.h>
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static void test_checkbox_toggle(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    bool value = false;

    /* Warm-up frame */
    optics_ui_begin(ui, &IN0);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Enable", .value = &value});
    optics_ui_test_end(ui);

    /* Press */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Enable", .value = &value})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(!changed); /* clicked only on release */
    OT_EXPECT(!value);

    /* Release */
    in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    changed = optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Enable", .value = &value})
                  .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(value);

    optics_ui_release(ui);
}

static void test_checkbox_no_toggle_when_disabled(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    bool value = false;

    /* Warm-up frame */
    optics_ui_begin(ui, &IN0);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Enable", .value = &value});
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;

    optics_ui_begin(ui, &in);
    bool changed = optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Enable",
                                                                     .value = &value,
                                                                     .box = {.disabled = true}})
                       .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(!changed);
    OT_EXPECT(!value);

    optics_ui_release(ui);
}

static void test_switch_toggle_and_disabled(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    bool value = false;

    optics_ui_begin(ui, &IN0);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Tap to click",
                                                      .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                                                      .value = &value});
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Tap to click",
                                                      .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                                                      .value = &value});
    optics_ui_test_end(ui);

    in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_response r = optics_ui_checkbox(
        ui, &(optics_ui_checkbox_opts){
                .label = "Tap to click", .appearance = OPTICS_UI_CHECKBOX_SWITCH, .value = &value});
    optics_ui_test_end(ui);
    OT_EXPECT(r.changed);
    OT_EXPECT(value);

    in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.disabled = true},
                                                      .label = "Tap to click",
                                                      .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                                                      .value = &value});
    optics_ui_test_end(ui);
    in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    r = optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.disabled = true},
                                                          .label = "Tap to click",
                                                          .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                                                          .value = &value});
    optics_ui_test_end(ui);
    OT_EXPECT(!r.changed);
    OT_EXPECT(value);

    optics_ui_release(ui);
}

static void test_checkbox_radio_switch_alignment(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    bool cb_val = true;
    bool radio_val = true;
    bool sw_val = false;
    bool padded_val = false;

    optics_ui_begin(ui, &IN0);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){.box = {.width = 300.0f}, .cross = OPTICS_UI_STRETCH});
    optics_ui_id cb_id = optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "cb"},
                                                                           .label = "Launch",
                                                                           .value = &cb_val})
                             .id;
    optics_ui_id rad_id =
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "rad"},
                                                          .label = "Local only",
                                                          .value = &radio_val,
                                                          .appearance = OPTICS_UI_CHECKBOX_RADIO})
            .id;
    optics_ui_id sw_id =
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "sw"},
                                                          .label = "Auto-save",
                                                          .value = &sw_val,
                                                          .appearance = OPTICS_UI_CHECKBOX_SWITCH})
            .id;
    optics_ui_id pad_id =
        optics_ui_checkbox(
            ui,
            &(optics_ui_checkbox_opts){
                .box = {.id = "pad", .style = {.fields = OPTICS_UI_STYLE_PADDING, .padding = 10}},
                .label = "Padded",
                .value = &padded_val})
            .id;
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    /* Checkbox: flush leading edge (x == node.x), indicator and text vertically centred. */
    const optics_ui_node *cb = optics_ui_find(ui, cb_id);
    OT_REQUIRE(cb != nullptr && cb->cmd_count >= 2);
    optics_gfx_rect cb_box = optics_ui__cmd_rel_rect(cb->final_rect, &cb->cmds[0]);
    const optics_ui_draw_cmd *cb_txt_cmd = &cb->cmds[cb->cmd_count - 1];
    OT_REQUIRE(cb_txt_cmd->kind == OPTICS_UI_DRAW_TEXT);
    optics_gfx_rect cb_txt = optics_ui__text_bounds(
        optics_ui__cmd_rel_rect(cb->final_rect, cb_txt_cmd), cb_txt_cmd->text_advance,
        cb_txt_cmd->text_height, cb_txt_cmd->rel.w < 0.0f, cb_txt_cmd->rel.h < 0.0f);
    OT_EXPECT_NEAR(cb_box.x, cb->final_rect.x, 0.01f);
    OT_EXPECT_NEAR(cb_box.y + cb_box.h * 0.5f, cb_txt.y + cb_txt.h * 0.5f, 0.5f);

    /* Radio: flush leading edge, outer circle, inner dot, and text share vertical centre. */
    const optics_ui_node *rad = optics_ui_find(ui, rad_id);
    OT_REQUIRE(rad != nullptr && rad->cmd_count >= 3);
    optics_gfx_rect rad_circle = optics_ui__cmd_rel_rect(rad->final_rect, &rad->cmds[0]);
    const optics_ui_draw_cmd *rad_txt_cmd = &rad->cmds[rad->cmd_count - 1];
    OT_REQUIRE(rad_txt_cmd->kind == OPTICS_UI_DRAW_TEXT);
    optics_gfx_rect rad_txt = optics_ui__text_bounds(
        optics_ui__cmd_rel_rect(rad->final_rect, rad_txt_cmd), rad_txt_cmd->text_advance,
        rad_txt_cmd->text_height, rad_txt_cmd->rel.w < 0.0f, rad_txt_cmd->rel.h < 0.0f);
    OT_EXPECT_NEAR(rad_circle.x, rad->final_rect.x, 0.01f);
    OT_EXPECT_NEAR(rad_circle.y + rad_circle.h * 0.5f, rad_txt.y + rad_txt.h * 0.5f, 0.5f);

    /* Switch: label flush leading, track anchored flush trailing, vertically centred. */
    const optics_ui_node *sw = optics_ui_find(ui, sw_id);
    OT_REQUIRE(sw != nullptr && sw->cmd_count >= 3);
    const optics_ui_draw_cmd *sw_txt_cmd = &sw->cmds[0];
    OT_REQUIRE(sw_txt_cmd->kind == OPTICS_UI_DRAW_TEXT);
    optics_gfx_rect sw_txt = optics_ui__text_bounds(
        optics_ui__cmd_rel_rect(sw->final_rect, sw_txt_cmd), sw_txt_cmd->text_advance,
        sw_txt_cmd->text_height, sw_txt_cmd->rel.w < 0.0f, sw_txt_cmd->rel.h < 0.0f);
    optics_gfx_rect sw_track = optics_ui__cmd_rel_rect(sw->final_rect, &sw->cmds[1]);
    optics_gfx_rect sw_knob = optics_ui__cmd_rel_rect(sw->final_rect, &sw->cmds[2]);
    OT_EXPECT_NEAR(sw_txt.x, sw->final_rect.x, 0.01f);
    OT_EXPECT_NEAR(sw_track.x + sw_track.w, sw->final_rect.x + sw->final_rect.w, 0.01f);
    OT_EXPECT_NEAR(sw_track.y + sw_track.h * 0.5f, sw_txt.y + sw_txt.h * 0.5f, 0.5f);
    OT_EXPECT_NEAR(sw_knob.y + sw_knob.h * 0.5f, sw_track.y + sw_track.h * 0.5f, 0.01f);

    /* Explicit OPTICS_UI_STYLE_PADDING override is honoured. */
    const optics_ui_node *pad = optics_ui_find(ui, pad_id);
    OT_REQUIRE(pad != nullptr && pad->cmd_count >= 1);
    optics_gfx_rect pad_box = optics_ui__cmd_rel_rect(pad->final_rect, &pad->cmds[0]);
    OT_EXPECT_NEAR(pad_box.x, pad->final_rect.x + 10.0f, 0.01f);

    /* Unchecked checkbox and radio always emit a legible outline inset by half
     * its stroke width so outer pixel bounds match the indicator box exactly. */
    bool pad_has_outline = false;
    for (uint32_t i = 0; i < pad->cmd_count; i++) {
        if (pad->cmds[i].kind == OPTICS_UI_DRAW_BORDER && pad->cmds[i].width > 0.0f) {
            pad_has_outline = true;
            optics_gfx_rect br = optics_ui__cmd_rel_rect(pad->final_rect, &pad->cmds[i]);
            OT_EXPECT_NEAR(br.x - pad->cmds[i].width * 0.5f, pad_box.x, 0.01f);
            OT_EXPECT_NEAR(br.w + pad->cmds[i].width, pad_box.w, 0.01f);
        }
    }
    OT_EXPECT(pad_has_outline);

    bool rad_has_outline = false;
    for (uint32_t i = 0; i < rad->cmd_count; i++) {
        if (rad->cmds[i].kind == OPTICS_UI_DRAW_BORDER && rad->cmds[i].width > 0.0f) {
            rad_has_outline = true;
            optics_gfx_rect rr = optics_ui__cmd_rel_rect(rad->final_rect, &rad->cmds[i]);
            OT_EXPECT_NEAR(rr.x - rad->cmds[i].width * 0.5f, rad_circle.x, 0.01f);
            OT_EXPECT_NEAR(rr.w + rad->cmds[i].width, rad_circle.w, 0.01f);
        }
    }
    OT_EXPECT(rad_has_outline);

    /* Disabled switch keeps knob visually distinct from track. */
    bool dis_sw_val = true;
    optics_ui_begin(ui, &IN0);
    optics_ui_id dis_sw_id =
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "dis_sw", .disabled = true},
                                                          .label = "Disabled switch",
                                                          .value = &dis_sw_val,
                                                          .appearance = OPTICS_UI_CHECKBOX_SWITCH})
            .id;
    optics_ui_test_end(ui);
    const optics_ui_node *dis_sw = optics_ui_find(ui, dis_sw_id);
    OT_REQUIRE(dis_sw != nullptr && dis_sw->cmd_count >= 3);
    OT_EXPECT(dis_sw->cmds[1].color != dis_sw->cmds[2].color);

    optics_ui_release(ui);
}

int main(void) {
    test_checkbox_toggle();
    test_checkbox_no_toggle_when_disabled();
    test_switch_toggle_and_disabled();
    test_checkbox_radio_switch_alignment();
    return OT_REPORT();
}
