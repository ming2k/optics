/* test_tooltip.c — optics_ui_box.tooltip records a tooltip for hovered widgets. */

#include "../../src/internal.h"
#include "../../src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static void test_tooltip_no_hover_no_crash(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn", .box = {.tooltip = "Tip text"}});
    optics_ui_test_end(ui);

    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    optics_ui_release(ui);
}

static void test_tooltip_hover_does_not_crash(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* frame 1: build button */
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn"});
    optics_ui_test_end(ui);

    /* frame 2: hover over button, attach tooltip */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 15};
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn", .box = {.tooltip = "Hovered!"}});
    optics_ui_test_end(ui);

    OT_EXPECT(ui->tooltip.active);
    OT_EXPECT(strcmp(ui->tooltip.text, "Hovered!") == 0);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    optics_ui_release(ui);
}

/* The tooltip text is copied whole into the frame arena: a long one is not
 * truncated, and the caller's buffer may change once the widget call returns. */
static void test_tooltip_long_text_is_copied_whole(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn"});
    optics_ui_test_end(ui);

    char tip[301];
    memset(tip, 'x', sizeof tip - 1);
    tip[sizeof tip - 1] = '\0';
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 15};
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn", .box = {.tooltip = tip}});
    memset(tip, 'y', sizeof tip - 1);
    optics_ui_test_end(ui);

    OT_EXPECT(ui->tooltip.active);
    OT_EXPECT(strlen(ui->tooltip.text) == sizeof tip - 1);
    OT_EXPECT(ui->tooltip.text[0] == 'x' && ui->tooltip.text[sizeof tip - 2] == 'x');
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    optics_ui_release(ui);
}

static void test_tooltip_render_path(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 15};
    for (int frame = 0; frame < 3; ++frame) {
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_button(ui,
                         &(optics_ui_button_opts){.label = "btn", .box = {.tooltip = "Tip text"}});
        optics_ui_test_end(ui);
    }
    OT_REQUIRE(ui->tooltip.node);
    OT_EXPECT(ui->tooltip.active);
    OT_EXPECT(strcmp(ui->tooltip.text, "Tip text") == 0);

    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 200,
                                                           .height = 100},
                                 &canvas) == OPTICS_GFX_OK);
    optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                         .clear_color = &black}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t width = 0, height = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &width, &height, &stride);
    OT_EXPECT(fb != nullptr && width == 200 && height == 100);

    size_t lit_pixels = 0;
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            const uint8_t *p = fb + (size_t)y * stride + (size_t)x * 4;
            if (p[0] > 0 || p[1] > 0 || p[2] > 0)
                lit_pixels++;
        }
    }
    OT_EXPECT(lit_pixels > 0);

    optics_gfx_canvas_release(canvas);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    optics_ui_release(ui);
}

static void test_tooltip_empty_string_is_ignored(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 15};
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &in);
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "btn", .box = {.tooltip = ""}});
        optics_ui_test_end(ui);
    }
    OT_EXPECT(!ui->tooltip.active);
    OT_EXPECT(ui->tooltip.node == nullptr);
    optics_ui_release(ui);
}

/* Reproduces a bottom-right utility icon (e.g. a 26x26 settings icon near the
 * window corner): the tooltip must flip ABOVE the anchor and clamp horizontally
 * inside the viewport with breathing margin instead of clipping past the edge. */
static void test_tooltip_bottom_right_flips_above_and_clamps_horizontally(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const optics_ui_input base = {.display_size = {400, 200}, .dt_seconds = 0.016f};
    optics_gfx_rect btn_rect = {};

    for (int frame = 0; frame < 3; frame++) {
        optics_ui_input in = base;
        if (frame >= 1)
            in.cursor =
                (optics_gfx_point){btn_rect.x + btn_rect.w * 0.5f, btn_rect.y + btn_rect.h * 0.5f};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                       .box = {.width = 400.0f, .height = 200.0f},
                                       .align = OPTICS_UI_END,
                                       .cross = OPTICS_UI_END,
                                       .padding = optics_ui_insets_trbl(0.0f, 12.0f, 8.0f, 0.0f),
                                   });
        optics_ui_response r =
            optics_ui_button(ui, &(optics_ui_button_opts){
                                     .label = "##settings",
                                     .box = {.id = "settings",
                                             .width = 26.0f,
                                             .height = 26.0f,
                                             .tooltip = "Settings & Accounts (Ctrl+,)"},
                                 });
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
        btn_rect = optics_ui_node_bounds(optics_ui_find(ui, r.id));
    }

    OT_REQUIRE(ui->tooltip.active);
    OT_REQUIRE(ui->tooltip.node != nullptr);
    const optics_gfx_rect tip = optics_ui_node_bounds(ui->tooltip.node);
    OT_EXPECT(tip.w > 40.0f && tip.h > 14.0f);
    /* Flip relative to the pointer, independent of button height. */
    OT_EXPECT_NEAR(tip.y + tip.h, btn_rect.y + btn_rect.h * 0.5f - OPTICS_UI_TOOLTIP_OFFSET_Y,
                   0.01f);
    /* Fully inside the viewport with margin on all four edges. */
    OT_EXPECT(tip.x >= OPTICS_UI_TOOLTIP_MARGIN - 0.01f);
    OT_EXPECT(tip.y >= OPTICS_UI_TOOLTIP_MARGIN - 0.01f);
    OT_EXPECT(tip.x + tip.w <= base.display_size.x - OPTICS_UI_TOOLTIP_MARGIN + 0.01f);
    OT_EXPECT(tip.y + tip.h <= base.display_size.y - OPTICS_UI_TOOLTIP_MARGIN + 0.01f);
    OT_EXPECT(optics_ui_node_band(ui->tooltip.node) == OPTICS_UI_BAND_TOOLTIP);

    /* Rasterize and verify ink actually lands in the above-button band. */
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);
    optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                         .clear_color = &black}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &w, &h, &stride);
    OT_REQUIRE(fb != nullptr);
    const uint32_t cx = (uint32_t)(tip.x + tip.w * 0.5f);
    const uint32_t cy = (uint32_t)(tip.y + tip.h * 0.5f);
    const uint8_t *px = fb + (size_t)cy * stride + (size_t)cx * 4;
    OT_EXPECT(px[0] > 0 || px[1] > 0 || px[2] > 0);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_tooltip_left_edge_and_long_text_wrap_within_viewport(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const optics_ui_input base = {.display_size = {260, 200}, .dt_seconds = 0.016f};
    const char *url =
        "https://example.com/very/long/path/with/multiple/segments/and?query=parameters&more=data";
    for (int f = 0; f < 3; f++) {
        optics_ui_input in = base;
        if (f >= 1)
            in.cursor = (optics_gfx_point){10, 10};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "L",
                             .box = {.id = "left-btn", .width = 24, .height = 24, .tooltip = url},
                         });
        optics_ui_test_end(ui);
    }

    OT_REQUIRE(ui->tooltip.active && ui->tooltip.node != nullptr);
    const optics_gfx_rect tip = optics_ui_node_bounds(ui->tooltip.node);
    OT_EXPECT(tip.x >= OPTICS_UI_TOOLTIP_MARGIN - 0.01f);
    OT_EXPECT(tip.x + tip.w <= base.display_size.x - OPTICS_UI_TOOLTIP_MARGIN + 0.01f);
    OT_EXPECT(tip.h > 30.0f); /* wrapped onto multiple lines */
    optics_ui_release(ui);
}

/* Tooltips sit in OPTICS_UI_BAND_TOOLTIP (above MODAL, below NOTIFY) and
 * promote to BAND_NOTIFY when their owner lives inside BAND_NOTIFY so a
 * toast/DevTools tooltip stays visible above its own panel. */
static void test_tooltip_z_band_ordering_and_notify_promotion(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Case 1: anchor inside MODAL -> tooltip stays in BAND_TOOLTIP (> MODAL). */
    for (int f = 0; f < 3; f++) {
        optics_ui_input in = IN0;
        if (f >= 1)
            in.cursor = (optics_gfx_point){60, 40};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        if (optics_ui_place_begin(ui,
                                  &(optics_ui_place_opts){.band = OPTICS_UI_BAND_MODAL,
                                                          .mode = OPTICS_UI_PLACE_EXACT,
                                                          .rect = {40, 20, 120, 60},
                                                          .interactive = true,
                                                          .layout = {.box = {.id = "modal"}}})) {
            optics_ui_button(
                ui,
                &(optics_ui_button_opts){
                    .label = "Close",
                    .box = {.id = "close", .width = 80, .height = 30, .tooltip = "Close dialog"}});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
    }
    OT_REQUIRE(ui->tooltip.node != nullptr);
    OT_EXPECT(optics_ui_node_band(ui->tooltip.node) == OPTICS_UI_BAND_TOOLTIP);

    /* Case 2: anchor inside BAND_NOTIFY -> tooltip promotes to BAND_NOTIFY so
     * it paints above its own notify panel, yet remains hit-transparent. */
    for (int f = 0; f < 3; f++) {
        optics_ui_input in = IN0;
        if (f >= 1)
            in.cursor = (optics_gfx_point){60, 40};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        if (optics_ui_place_begin(
                ui, &(optics_ui_place_opts){.band = OPTICS_UI_BAND_NOTIFY,
                                            .mode = OPTICS_UI_PLACE_EXACT,
                                            .rect = {40, 20, 120, 60},
                                            .interactive = true,
                                            .layout = {.box = {.id = "notify-panel"}}})) {
            optics_ui_button(
                ui, &(optics_ui_button_opts){
                        .label = "X",
                        .box = {.id = "dismiss", .width = 40, .height = 30, .tooltip = "Dismiss"}});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
    }
    OT_REQUIRE(ui->tooltip.node != nullptr);
    OT_EXPECT(optics_ui_node_band(ui->tooltip.node) == OPTICS_UI_BAND_NOTIFY);
    /* Tooltip must remain hit-transparent: node_at on the tooltip box still
     * resolves to the panel beneath it, never the tooltip. */
    const optics_gfx_rect tip = optics_ui_node_bounds(ui->tooltip.node);
    optics_ui_node *hit =
        optics_ui_node_at(ui, (optics_gfx_point){tip.x + tip.w * 0.5f, tip.y + tip.h * 0.5f});
    OT_EXPECT(hit != ui->tooltip.node);

    optics_ui_release(ui);
}

/* Even in a tiny viewport where clamping forces the tooltip to overlap its own
 * anchor, hit-transparency prevents hover occlusion and click-swallowing. */
static void test_tooltip_hit_transparent_and_no_flicker(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const optics_ui_input tiny = {.display_size = {120, 36}, .dt_seconds = 0.016f};
    for (int f = 0; f < 5; f++) {
        optics_ui_input in = tiny;
        in.cursor = (optics_gfx_point){20, 18};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_response r = optics_ui_button(
            ui, &(optics_ui_button_opts){
                    .label = "Go",
                    .box = {.id = "go", .width = 100, .height = 30, .tooltip = "Execute action"}});
        optics_ui_test_end(ui);
        if (f >= 1) {
            /* Must stay steadily hovered and tooltip-active on EVERY frame (no flicker). */
            OT_EXPECT(r.hovered);
            OT_EXPECT(ui->tooltip.active);
            if (f >= 2)
                OT_EXPECT(ui->tooltip.node != nullptr);
        }
    }

    /* Click a sibling button positioned right where the tooltip paints. */
    const optics_ui_input normal = {.display_size = {300, 160}, .dt_seconds = 0.016f};
    optics_gfx_rect lower_rect = {};
    bool lower_clicked = false;
    for (int f = 0; f < 5; f++) {
        optics_ui_input in = normal;
        if (f == 1 || f == 2) {
            in.cursor = (optics_gfx_point){30, 12}; /* hover upper to show tooltip over lower */
        } else if (f == 3) {
            in.cursor = (optics_gfx_point){lower_rect.x + 55.0f, lower_rect.y + 12.0f};
            in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
            in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
        } else if (f == 4) {
            in.cursor = (optics_gfx_point){lower_rect.x + 55.0f, lower_rect.y + 12.0f};
            in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
        }
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f});
        optics_ui_button(
            ui, &(optics_ui_button_opts){.label = "Upper",
                                         .box = {.id = "upper",
                                                 .width = 80,
                                                 .height = 24,
                                                 .tooltip = "Covers the row right below"}});
        optics_ui_response lr = optics_ui_button(
            ui, &(optics_ui_button_opts){.label = "Lower",
                                         .box = {.id = "lower", .width = 80, .height = 24}});
        if (lr.clicked)
            lower_clicked = true;
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
        if (f == 2)
            OT_REQUIRE(ui->tooltip.node);
        lower_rect = optics_ui_node_bounds(optics_ui_find(ui, lr.id));
    }
    OT_EXPECT(lower_clicked);
    optics_ui_release(ui);
}

/* Scoped opacity and clip_begin (ADR-0068, ADR-0167) follow the realized
 * tooltip node, and the tooltip clamps inside the active clip scope. */
static void test_tooltip_inherits_opacity_and_clip_scope(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const optics_gfx_rect scope = {20.0f, 10.0f, 180.0f, 70.0f};
    for (int f = 0; f < 3; f++) {
        optics_ui_input in = IN0;
        if (f >= 1)
            in.cursor = (optics_gfx_point){50, 62};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_clip_begin(ui, &(optics_ui_clip_opts){.rect = scope});
        optics_ui_set_opacity(ui, 0.4f);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                       .box = {.width = 200.0f, .height = 80.0f},
                                       .padding = optics_ui_insets_trbl(52.0f, 0.0f, 0.0f, 30.0f),
                                   });
        optics_ui_button(
            ui,
            &(optics_ui_button_opts){
                .label = "Clipped",
                .box = {.id = "clipped-btn", .width = 60, .height = 22, .tooltip = "Scoped tip"}});
        optics_ui_column_end(ui);
        optics_ui_set_opacity(ui, 1.0f);
        optics_ui_clip_end(ui);
        optics_ui_test_end(ui);
    }

    OT_REQUIRE(ui->tooltip.node != nullptr);
    OT_EXPECT_NEAR(ui->tooltip.node->opacity, 0.4f, 0.001f);
    OT_EXPECT(ui->tooltip.node->has_frame_clip);
    const optics_gfx_rect tip = optics_ui_node_bounds(ui->tooltip.node);
    /* Flipped above the button to stay inside the clip scope's bottom (y=80). */
    OT_EXPECT(tip.y >= scope.y);
    OT_EXPECT(tip.y + tip.h <= scope.y + scope.h);
    OT_EXPECT(tip.x >= scope.x);
    OT_EXPECT(tip.x + tip.w <= scope.x + scope.w);
    optics_ui_release(ui);
}

typedef struct a11y_tip_probe {
    int count;
    char btn_desc[64];
} a11y_tip_probe;

static void a11y_tip_visit(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                           optics_ui_id parent, void *user) {
    (void)bounds;
    (void)id;
    (void)parent;
    a11y_tip_probe *p = (a11y_tip_probe *)user;
    p->count++;
    if (s->role == OPTICS_UI_ROLE_BUTTON && s->description)
        snprintf(p->btn_desc, sizeof p->btn_desc, "%s", s->description);
}

/* box.tooltip populates Accessible.Description on the widget itself while the
 * transient visual tooltip bubble stays decorative (no stray a11y node). */
static void test_tooltip_populates_a11y_description_without_stray_nodes(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    for (int f = 0; f < 3; f++) {
        optics_ui_input in = IN0;
        if (f >= 1)
            in.cursor = (optics_gfx_point){20, 15};
        in.dt_seconds = OPTICS_UI_TOOLTIP_DELAY;
        optics_ui_begin(ui, &in);
        optics_ui_button(
            ui, &(optics_ui_button_opts){.label = "Save",
                                         .box = {.id = "save", .tooltip = "Save file (Ctrl+S)"}});
        optics_ui_test_end(ui);
    }
    OT_REQUIRE(ui->tooltip.active && ui->tooltip.node != nullptr);

    a11y_tip_probe probe = {};
    optics_ui_accessibility_walk(ui, a11y_tip_visit, &probe);
    OT_EXPECT(probe.count == 1);
    OT_EXPECT(strcmp(probe.btn_desc, "Save file (Ctrl+S)") == 0);
    optics_ui_release(ui);
}

static void hover_frame(optics_ui *ui, optics_ui_input in) {
    optics_ui_begin(ui, &in);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){
                .box = {.id = "parent", .width = 380, .height = 180, .tooltip = "Parent"}});
    optics_ui_button(
        ui,
        &(optics_ui_button_opts){
            .label = "Move",
            .box = {.id = "mover", .width = 250, .height = 80, .tooltip = "Line one\nLine two"}});
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);
}

static void test_tooltip_dwell_freeze_and_restart(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_reduced_motion(ui, true);
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){390, 190};
    hover_frame(ui, in);
    in.cursor = (optics_gfx_point){20, 10};
    in.dt_seconds = 3.0f;
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && optics_ui_anim_pending(ui));
    in.dt_seconds = 0.25f;
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && optics_ui_anim_pending(ui));
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));
    in.cursor = (optics_gfx_point){50, 20};
    hover_frame(ui, in);
    OT_REQUIRE(ui->tooltip.node);
    OT_EXPECT(!optics_ui_anim_pending(ui));
    const optics_gfx_rect tip = optics_ui_node_bounds(ui->tooltip.node);
    OT_EXPECT_NEAR(tip.x, 62, 0.01f);
    OT_EXPECT_NEAR(tip.y, 38, 0.01f);
    OT_EXPECT(tip.h > 30);
    in.cursor = (optics_gfx_point){120, 55};
    hover_frame(ui, in);
    OT_REQUIRE(ui->tooltip.node);
    const optics_gfx_rect moved = optics_ui_node_bounds(ui->tooltip.node);
    OT_EXPECT_NEAR(moved.x, tip.x, 0.01f);
    OT_EXPECT_NEAR(moved.y, tip.y, 0.01f);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Moving directly to the enclosing owner starts a fresh delay. */
    in.cursor = (optics_gfx_point){280, 40};
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && optics_ui_anim_pending(ui));
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node);
    hover_frame(ui, in);
    OT_REQUIRE(ui->tooltip.node);
    OT_EXPECT(strcmp(ui->tooltip.text, "Parent") == 0);
    in.scroll_pixels_y = 1;
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && !optics_ui_anim_pending(ui));
    in.scroll_pixels_y = 0;
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && optics_ui_anim_pending(ui));
    in.mouse_down[OPTICS_UI_MOUSE_RIGHT] = true;
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && !optics_ui_anim_pending(ui));
    in.mouse_down[OPTICS_UI_MOUSE_RIGHT] = false;
    hover_frame(ui, in);
    in.cursor = (optics_gfx_point){390, 190};
    hover_frame(ui, in);
    OT_EXPECT(!ui->tooltip.node && !optics_ui_anim_pending(ui));
    optics_ui_release(ui);
}

/* Touch modality suppresses visual hover state and hover tooltips while
 * preserving click activation and accessibility description (ADR-0230). */
static void test_touch_modality_suppresses_tooltip_and_hover_but_keeps_a11y(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_response r_down = {};
    optics_ui_response r_up = {};
    for (int f = 0; f < 3; f++) {
        optics_ui_input in = IN0;
        in.pointer_kind = OPTICS_UI_POINTER_TOUCH;
        if (f >= 1)
            in.cursor = (optics_gfx_point){20, 15};
        if (f == 1) {
            in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
            in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
        } else if (f == 2) {
            in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
        }
        optics_ui_begin(ui, &in);
        optics_ui_response r = optics_ui_button(
            ui, &(optics_ui_button_opts){.label = "Save",
                                         .box = {.id = "save", .tooltip = "Save file (Ctrl+S)"}});
        optics_ui_test_end(ui);
        if (f == 1)
            r_down = r;
        if (f == 2)
            r_up = r;
    }

    OT_EXPECT(!r_down.hovered && r_down.pressed);
    OT_EXPECT(!r_up.hovered && r_up.clicked);
    OT_EXPECT(!ui->tooltip.active && ui->tooltip.node == nullptr);

    a11y_tip_probe probe = {};
    optics_ui_accessibility_walk(ui, a11y_tip_visit, &probe);
    OT_EXPECT(probe.count == 1);
    OT_EXPECT(strcmp(probe.btn_desc, "Save file (Ctrl+S)") == 0);
    optics_ui_release(ui);
}

int main(void) {
    test_tooltip_no_hover_no_crash();
    test_tooltip_hover_does_not_crash();
    test_tooltip_long_text_is_copied_whole();
    test_tooltip_render_path();
    test_tooltip_empty_string_is_ignored();
    test_tooltip_bottom_right_flips_above_and_clamps_horizontally();
    test_tooltip_left_edge_and_long_text_wrap_within_viewport();
    test_tooltip_z_band_ordering_and_notify_promotion();
    test_tooltip_hit_transparent_and_no_flicker();
    test_tooltip_inherits_opacity_and_clip_scope();
    test_tooltip_populates_a11y_description_without_stray_nodes();
    test_tooltip_dwell_freeze_and_restart();
    test_touch_modality_suppresses_tooltip_and_hover_but_keeps_a11y();
    return OT_REPORT();
}
