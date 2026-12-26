/* test_slider.c — slider value change detection. */

#include "../../libs/ui/src/internal.h"
#include "../../libs/ui/src/render/paint_bounds.h"
#include "optics_test.h"
#include "ui_test.h"
#include <math.h>
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static void test_slider_drag(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    float value = 0.0f;

    /* Warm-up frame to establish prev_rect */
    optics_ui_begin(ui, &IN0);
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Volume", .value = &value, .min = 0.0f, .max = 1.0f});
    optics_ui_test_end(ui);

    /* Click on right side of slider track to jump value up */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){120, 15};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_slider(
            ui,
            &(optics_ui_slider_opts){.label = "Volume", .value = &value, .min = 0.0f, .max = 1.0f})
            .changed;
    optics_ui_test_end(ui);

    /* Value should have increased from the click */
    OT_EXPECT(changed || value > 0.1f);

    optics_ui_release(ui);
}

static void test_slider_disabled(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    float value = 0.5f;

    /* Warm-up frame */
    optics_ui_begin(ui, &IN0);
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Volume", .value = &value, .min = 0.0f, .max = 1.0f});
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){300, 20};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;

    optics_ui_begin(ui, &in);
    bool changed = optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                                 .value = &value,
                                                                 .min = 0.0f,
                                                                 .max = 1.0f,
                                                                 .box = {.disabled = true}})
                       .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(!changed);
    OT_EXPECT_NEAR(value, 0.5f, 0.001f);

    optics_ui_release(ui);
}

static void test_slider_hover_schedules_feedback_transition(void) {
    optics_ui *ui = nullptr;
    optics_ui_theme hoverable = optics_ui_theme_default();
    hoverable.color_hover = optics_gfx_color_rgba(0xe2, 0xe5, 0xec, 0xff);
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = hoverable}, &ui) == OPTICS_GFX_OK);
    float value = 0.5f;

    optics_ui_begin(ui, &IN0);
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Volume", .value = &value, .min = 0.0f, .max = 1.0f});
    optics_ui_test_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    optics_ui_input hover = IN0;
    hover.cursor = (optics_gfx_point){80, 16};
    optics_ui_begin(ui, &hover);
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Volume", .value = &value, .min = 0.0f, .max = 1.0f});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));

    optics_ui_release(ui);
}

static void test_slider_geometry_uses_theme_tokens(void) {
    OT_EXPECT_NEAR(optics_ui_theme_default().slider_track_thickness, 6.0f, 0.001f);
    OT_EXPECT_NEAR(optics_ui_theme_default().slider_knob_size, 14.0f, 0.001f);
    OT_EXPECT_NEAR(optics_ui_theme_dark().slider_track_thickness, 6.0f, 0.001f);
    OT_EXPECT_NEAR(optics_ui_theme_dark().slider_knob_size, 14.0f, 0.001f);

    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme theme = optics_ui_theme_dark();
    theme.slider_track_thickness = 2.5f;
    theme.slider_knob_size = 10.0f;
    optics_ui_set_theme(ui, theme);

    float value = 0.5f;
    optics_ui_input hover = IN0;
    hover.cursor = (optics_gfx_point){80.0f, 16.0f};
    for (int frame = 0; frame < 90; frame++) {
        optics_ui_begin(ui, &hover);
        optics_ui_slider(ui, &(optics_ui_slider_opts){
                                 .label = "Compact", .value = &value, .min = 0.0f, .max = 1.0f});
        optics_ui_test_end(ui);
    }

    optics_ui_node *slider = optics_ui_node_first_child(optics_ui_root(ui));
    OT_EXPECT(slider != nullptr);
    OT_EXPECT(slider && slider->cmd_count == 3);
    if (slider && slider->cmd_count == 3) {
        const optics_ui_draw_cmd *track = &slider->cmds[0];
        const optics_ui_draw_cmd *fill = &slider->cmds[1];
        const optics_ui_draw_cmd *knob = &slider->cmds[2];
        OT_EXPECT_NEAR(track->rel.h, 2.5f, 0.001f);
        OT_EXPECT_NEAR(fill->rel.h, 2.5f, 0.001f);
        OT_EXPECT_NEAR(track->corner_radii.tl, 1.25f, 0.001f);
        OT_EXPECT_NEAR(knob->rel.w, 10.0f, 0.01f);
        OT_EXPECT_NEAR(knob->rel.h, 10.0f, 0.01f);
    }

    optics_ui_release(ui);
}

static void test_vertical_slider_drag_and_wheel(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    float value = 0.25f;

    optics_ui_begin(ui, &IN0);
    optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                  .value = &value,
                                                  .min = 0.0f,
                                                  .max = 1.0f,
                                                  .step = 0.05f,
                                                  .axis = OPTICS_UI_COLUMN,
                                                  .box = {.width = 44.0f, .height = 160.0f}});
    optics_ui_test_end(ui);

    optics_ui_input drag = IN0;
    drag.cursor = (optics_gfx_point){22.0f, 22.0f};
    drag.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    drag.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &drag);
    optics_ui_response drag_r =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                      .value = &value,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .step = 0.05f,
                                                      .axis = OPTICS_UI_COLUMN,
                                                      .box = {.width = 44.0f, .height = 160.0f}});
    optics_ui_test_end(ui);
    OT_EXPECT(drag_r.changed);
    OT_EXPECT((drag_r.state & OPTICS_UI_STATE_DRAGGED) != 0);
    OT_EXPECT(value > 0.8f);
    bool changed = false;

    /* Sliders never intercept wheel / trackpad scroll events so ancestor
     * scroll containers always scroll smoothly without drive-by value edits. */
    value = 0.5f;
    optics_ui_input wheel = IN0;
    wheel.cursor = (optics_gfx_point){22.0f, 80.0f};
    wheel.scroll_y = 1.0f;
    wheel.scroll_pixels_y = 40.0f;
    optics_ui_begin(ui, &wheel);
    changed =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                      .value = &value,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .step = 0.05f,
                                                      .axis = OPTICS_UI_COLUMN,
                                                      .box = {.width = 44.0f, .height = 160.0f}})
            .changed;
    OT_EXPECT(!changed);
    OT_EXPECT_NEAR(value, 0.5f, 0.001f);
    OT_EXPECT_NEAR(ui->input.scroll_y, 1.0f, 0.001f);
    OT_EXPECT_NEAR(ui->input.scroll_pixels_y, 40.0f, 0.001f);
    optics_ui_test_end(ui);

    optics_ui_release(ui);
}

static void test_slider_flush_alignment_and_hit_mapping(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const float knob_d = optics_ui_theme_default().slider_knob_size;
    const float knob_r = knob_d * 0.5f;
    float v0 = 0.0f;
    float v_mid = 0.5f;
    float v1 = 1.0f;
    float v_pad = 0.5f;

    /* Two frames so prev_rect is populated for the stretched width. */
    optics_ui_id s0_id = 0, sm_id = 0, s1_id = 0, sp_id = 0;
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_column_begin(
            ui, &(optics_ui_layout_opts){.box = {.width = 200.0f}, .cross = OPTICS_UI_STRETCH});
        s0_id = optics_ui_slider(ui,
                                 &(optics_ui_slider_opts){
                                     .box = {.id = "s0"}, .value = &v0, .min = 0.0f, .max = 1.0f})
                    .id;
        sm_id =
            optics_ui_slider(ui,
                             &(optics_ui_slider_opts){
                                 .box = {.id = "sm"}, .value = &v_mid, .min = 0.0f, .max = 1.0f})
                .id;
        s1_id = optics_ui_slider(ui,
                                 &(optics_ui_slider_opts){
                                     .box = {.id = "s1"}, .value = &v1, .min = 0.0f, .max = 1.0f})
                    .id;
        sp_id = optics_ui_slider(
                    ui,
                    &(optics_ui_slider_opts){
                        .box = {.id = "sp",
                                .style = {.fields = OPTICS_UI_STYLE_PADDING, .padding = 10.0f}},
                        .value = &v_pad,
                        .min = 0.0f,
                        .max = 1.0f})
                    .id;
        optics_ui_close(ui);
        optics_ui_test_end(ui);
    }

    /* 0%: track flush [0, 200], no fill cmd, knob flush at leading edge. */
    const optics_ui_node *s0 = optics_ui_find(ui, s0_id);
    OT_REQUIRE(s0 != nullptr && s0->cmd_count == 2);
    optics_gfx_rect t0 = optics_ui__cmd_rel_rect(s0->final_rect, &s0->cmds[0]);
    optics_gfx_rect k0 = optics_ui__cmd_rel_rect(s0->final_rect, &s0->cmds[1]);
    OT_EXPECT_NEAR(t0.x, s0->final_rect.x, 0.01f);
    OT_EXPECT_NEAR(t0.w, 200.0f, 0.01f);
    OT_EXPECT_NEAR(k0.x, s0->final_rect.x, 0.01f);

    /* 50%: track & fill start flush at x = 0, knob centred at 100. */
    const optics_ui_node *sm = optics_ui_find(ui, sm_id);
    OT_REQUIRE(sm != nullptr && sm->cmd_count == 3);
    optics_gfx_rect fm = optics_ui__cmd_rel_rect(sm->final_rect, &sm->cmds[1]);
    optics_gfx_rect km = optics_ui__cmd_rel_rect(sm->final_rect, &sm->cmds[2]);
    OT_EXPECT_NEAR(fm.x, sm->final_rect.x, 0.01f);
    OT_EXPECT_NEAR(fm.w, 100.0f, 0.01f);
    OT_EXPECT_NEAR(km.x + km.w * 0.5f, sm->final_rect.x + 100.0f, 0.01f);

    /* 100%: fill covers full track, knob right edge flush at 200. */
    const optics_ui_node *s1 = optics_ui_find(ui, s1_id);
    OT_REQUIRE(s1 != nullptr && s1->cmd_count == 3);
    optics_gfx_rect f1 = optics_ui__cmd_rel_rect(s1->final_rect, &s1->cmds[1]);
    optics_gfx_rect k1 = optics_ui__cmd_rel_rect(s1->final_rect, &s1->cmds[2]);
    OT_EXPECT_NEAR(f1.w, 200.0f, 0.01f);
    OT_EXPECT_NEAR(k1.x + k1.w, s1->final_rect.x + 200.0f, 0.01f);

    /* Explicit padding override is honoured. */
    const optics_ui_node *sp = optics_ui_find(ui, sp_id);
    OT_REQUIRE(sp != nullptr && sp->cmd_count == 3);
    optics_gfx_rect tp = optics_ui__cmd_rel_rect(sp->final_rect, &sp->cmds[0]);
    OT_EXPECT_NEAR(tp.x, sp->final_rect.x + 10.0f, 0.01f);
    OT_EXPECT_NEAR(tp.w, 180.0f, 0.01f);

    /* Pointer hit-testing maps 1:1 to knob centre: clicking at 25% of travel -> 0.25. */
    const float travel = 200.0f - knob_d;
    optics_ui_input drag = IN0;
    drag.cursor = (optics_gfx_point){sm->final_rect.x + knob_r + 0.25f * travel,
                                     sm->final_rect.y + sm->final_rect.h * 0.5f};
    drag.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    drag.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &drag);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){.box = {.width = 200.0f}, .cross = OPTICS_UI_STRETCH});
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.box = {.id = "s0"}, .value = &v0, .min = 0.0f, .max = 1.0f});
    optics_ui_slider(ui, &(optics_ui_slider_opts){
                             .box = {.id = "sm"}, .value = &v_mid, .min = 0.0f, .max = 1.0f});
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.box = {.id = "s1"}, .value = &v1, .min = 0.0f, .max = 1.0f});
    optics_ui_close(ui);
    optics_ui_test_end(ui);
    OT_EXPECT_NEAR(v_mid, 0.25f, 0.001f);

    /* Disabled slider keeps track, fill, and knob visually distinct. */
    float v_dis = 0.5f;
    optics_ui_begin(ui, &IN0);
    optics_ui_id dis_id =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.box = {.id = "dis", .disabled = true},
                                                      .value = &v_dis,
                                                      .min = 0.0f,
                                                      .max = 1.0f})
            .id;
    optics_ui_test_end(ui);
    const optics_ui_node *dis = optics_ui_find(ui, dis_id);
    OT_REQUIRE(dis != nullptr && dis->cmd_count == 3);
    OT_EXPECT(dis->cmds[0].color != dis->cmds[1].color);
    OT_EXPECT(dis->cmds[1].color != dis->cmds[2].color);

    optics_ui_release(ui);
}

static void test_slider_drag_without_prev_rect_preserves_value(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    float value = 0.6f;
    optics_ui_begin(ui, &IN0);
    optics_ui_id sid =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                      .value = &value,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .axis = OPTICS_UI_COLUMN,
                                                      .box = {.width = 28.0f, .height = 140.0f}})
            .id;
    optics_ui_test_end(ui);

    /* Capture the slider, then drop it for one frame so re-entry clears prev_rect. */
    optics_ui_input press = IN0;
    press.cursor = (optics_gfx_point){14.0f, 56.0f};
    press.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    press.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &press);
    optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                  .value = &value,
                                                  .min = 0.0f,
                                                  .max = 1.0f,
                                                  .axis = OPTICS_UI_COLUMN,
                                                  .box = {.width = 28.0f, .height = 140.0f}});
    optics_ui_test_end(ui);
    const float captured_value = value;

    optics_ui_input hold = IN0;
    hold.cursor = (optics_gfx_point){500.0f, 500.0f};
    hold.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;

    /* Omit for one frame (enters LEAVING, still in store so active_id survives). */
    optics_ui_begin(ui, &hold);
    optics_ui_test_end(ui);

    /* Re-enter while still active: has_prev is false, so drag must not map
     * cursor against a zero prev_rect and clobber the value to 0.0. */
    optics_ui_begin(ui, &hold);
    optics_ui_response r =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Volume",
                                                      .value = &value,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .axis = OPTICS_UI_COLUMN,
                                                      .box = {.width = 28.0f, .height = 140.0f}});
    optics_ui_test_end(ui);
    OT_EXPECT(r.id == sid);
    OT_EXPECT(!r.changed);
    OT_EXPECT_NEAR(value, captured_value, 0.001f);

    optics_ui_release(ui);
}

static void test_slider_never_hijacks_ancestor_scroll(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    float h_val = 0.5f;
    float v_val = 0.5f;
    optics_ui_id h_id = 0;
    optics_ui_id v_id = 0;

    /* Frame 1: lay out a scroll container containing both a horizontal and a
     * vertical slider plus tall trailing content so the container can scroll. */
    optics_ui_begin(ui, &IN0);
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "s_scroll", .width = 300.0f, .height = 220.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = 280.0f}, .gap = 8.0f});
    h_id = optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Horiz",
                                                         .value = &h_val,
                                                         .min = 0.0f,
                                                         .max = 1.0f,
                                                         .step = 0.05f,
                                                         .box = {.width = 200.0f, .height = 28.0f}})
               .id;
    v_id = optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Vert",
                                                         .value = &v_val,
                                                         .min = 0.0f,
                                                         .max = 1.0f,
                                                         .step = 0.05f,
                                                         .axis = OPTICS_UI_COLUMN,
                                                         .box = {.width = 28.0f, .height = 120.0f}})
               .id;
    optics_ui_spacer(ui, 600.0f);
    optics_ui_column_end(ui);
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    const optics_ui_node *hn = optics_ui_find(ui, h_id);
    const optics_ui_node *vn = optics_ui_find(ui, v_id);
    OT_EXPECT(hn != nullptr && vn != nullptr);

    /* Frame 2: discrete wheel scroll directly over the horizontal slider. */
    optics_ui_input wheel_h = IN0;
    wheel_h.cursor = (optics_gfx_point){hn->final_rect.x + hn->final_rect.w * 0.5f,
                                        hn->final_rect.y + hn->final_rect.h * 0.5f};
    wheel_h.scroll_y = -2.0f;
    optics_ui_begin(ui, &wheel_h);
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "s_scroll", .width = 300.0f, .height = 220.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = 280.0f}, .gap = 8.0f});
    optics_ui_response hr =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Horiz",
                                                      .value = &h_val,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .step = 0.05f,
                                                      .box = {.width = 200.0f, .height = 28.0f}});
    optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Vert",
                                                  .value = &v_val,
                                                  .min = 0.0f,
                                                  .max = 1.0f,
                                                  .step = 0.05f,
                                                  .axis = OPTICS_UI_COLUMN,
                                                  .box = {.width = 28.0f, .height = 120.0f}});
    optics_ui_spacer(ui, 600.0f);
    optics_ui_column_end(ui);
    optics_ui_scroll_end(ui);
    float scroll_after_h = 0.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "s_scroll", .out_y = &scroll_after_h}));
    optics_ui_test_end(ui);

    OT_EXPECT(hr.hovered);
    OT_EXPECT(!hr.changed);
    OT_EXPECT_NEAR(h_val, 0.5f, 0.001f);
    OT_EXPECT(scroll_after_h > 0.0f);

    /* Frame 3: continuous touchpad pixel scroll directly over the vertical slider. */
    vn = optics_ui_find(ui, v_id);
    OT_EXPECT(vn != nullptr);
    optics_ui_input wheel_v = IN0;
    wheel_v.cursor = (optics_gfx_point){vn->final_rect.x + vn->final_rect.w * 0.5f,
                                        vn->final_rect.y + vn->final_rect.h * 0.5f};
    wheel_v.scroll_pixels_y = -40.0f;
    optics_ui_begin(ui, &wheel_v);
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "s_scroll", .width = 300.0f, .height = 220.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = 280.0f}, .gap = 8.0f});
    optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Horiz",
                                                  .value = &h_val,
                                                  .min = 0.0f,
                                                  .max = 1.0f,
                                                  .step = 0.05f,
                                                  .box = {.width = 200.0f, .height = 28.0f}});
    optics_ui_response vr =
        optics_ui_slider(ui, &(optics_ui_slider_opts){.label = "Vert",
                                                      .value = &v_val,
                                                      .min = 0.0f,
                                                      .max = 1.0f,
                                                      .step = 0.05f,
                                                      .axis = OPTICS_UI_COLUMN,
                                                      .box = {.width = 28.0f, .height = 120.0f}});
    optics_ui_spacer(ui, 600.0f);
    optics_ui_column_end(ui);
    optics_ui_scroll_end(ui);
    float scroll_after_v = 0.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "s_scroll", .out_y = &scroll_after_v}));
    optics_ui_test_end(ui);

    OT_EXPECT(vr.hovered);
    OT_EXPECT(!vr.changed);
    OT_EXPECT_NEAR(v_val, 0.5f, 0.001f);
    OT_EXPECT(scroll_after_v > scroll_after_h + 30.0f);

    optics_ui_release(ui);
}

int main(void) {
    test_slider_drag();
    test_slider_disabled();
    test_slider_hover_schedules_feedback_transition();
    test_slider_geometry_uses_theme_tokens();
    test_vertical_slider_drag_and_wheel();
    test_slider_flush_alignment_and_hit_mapping();
    test_slider_drag_without_prev_rect_preserves_value();
    test_slider_never_hijacks_ancestor_scroll();
    return OT_REPORT();
}
