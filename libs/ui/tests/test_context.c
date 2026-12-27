#include "../src/internal.h"
#include "optics_test.h"
#include "ui_test.h"

static void test_initial_theme(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    const optics_ui_theme defaults = optics_ui_theme_default();
    OT_EXPECT(optics_ui_get_theme(ui).color_bg == defaults.color_bg);
    OT_EXPECT(optics_ui_scale(ui) == 1.0f);
    optics_ui_release(ui);

    optics_ui_theme palette = {};
    const optics_ui_desc desc = {.theme = &palette, .scale = 2.0f};
    OT_REQUIRE(optics_ui_create(&desc, &ui) == OPTICS_GFX_OK);
    palette = optics_ui_theme_dark();
    const optics_ui_theme initial = optics_ui_get_theme(ui);
    OT_EXPECT(optics_ui_scale(ui) == 2.0f);
    OT_EXPECT(initial.color_bg == 0);
    OT_EXPECT(initial.color_fg == 0);
    OT_EXPECT(initial.color_slider_knob == 0);
    OT_EXPECT(initial.font_weight == 400.0f);
    OT_EXPECT(initial.slider_knob_size == 14.0f);

    palette.color_bg = 0;
    palette.font_size_title = 0;
    optics_ui_set_theme(ui, palette);
    const optics_ui_theme updated = optics_ui_get_theme(ui);
    OT_EXPECT(updated.color_bg == 0);
    OT_EXPECT(updated.color_fg == palette.color_fg);
    OT_EXPECT_NEAR(updated.font_size_title, palette.font_size * (24.0f / 14.0f), 0.001f);
    optics_ui_release(ui);
}

static void test_input_snapshot(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_get_theme(ui).color_bg == optics_ui_theme_default().color_bg);

    optics_ui_input in = {
        .cursor = {12, 7},
        .key_count = UINT32_MAX,
        .display_size = {100, 100},
        .dt_seconds = 0.016f,
        .preedit_utf8 = "abc",
        .pen_active = true,
        .pen_pressure = 0.5f,
        .key_state.overflowed = true,
    };
    in.key_state.down['a' / 32] = UINT32_C(1) << ('a' % 32);
    optics_ui_begin(ui, &in);
    in = (optics_ui_input){};
    OT_EXPECT(ui->input.cursor.x == 12);
    OT_EXPECT(ui->input.key_count == OPTICS_UI_INPUT_MAX_KEYS);
    OT_EXPECT(optics_ui_dt(ui) == 0.016f);
    OT_EXPECT_STR_EQ(ui->input.preedit_utf8, "abc");
    OT_EXPECT(ui->input.pen_active && ui->input.pen_pressure == 0.5f);
    OT_EXPECT(ui->input.key_state.overflowed);
    OT_EXPECT(optics_ui_input_key_down(&ui->input, 'a'));
    OT_EXPECT(!optics_ui_input_key_down(&ui->input, OPTICS_UI_KEY_F12 + 1));
    optics_ui_test_end(ui);

    optics_ui_begin(ui, nullptr);
    OT_EXPECT(ui->input.key_count == 0);
    OT_EXPECT(!optics_ui_input_key_down(&ui->input, 'a'));
    OT_EXPECT(!ui->input.pen_active && !ui->input.preedit_utf8[0]);
    optics_ui_test_end(ui);
    optics_ui_release(ui);
}

int main(void) {
    test_initial_theme();
    test_input_snapshot();
    return OT_REPORT();
}
