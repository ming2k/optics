/* test_scroll.c — scroll container offset handling. */

#include "optics_test.h"
#include "ui_test.h"
#include <math.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 400}, .dt_seconds = 0.016f};

static void test_scroll_offset(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Frame 1: empty scroll with cursor inside */
    optics_ui_input in1 = IN0;
    in1.cursor = (optics_gfx_point){50, 50};
    optics_ui_begin(ui, &in1);
    optics_ui_size(ui, 200, 200);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "log"}});
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    /* Frame 2: scroll down */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){50, 50};
    in.scroll_y = -2.0f; /* 2 units down */
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200, 200);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "log"}});
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    float sx = 0, sy = 0;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "log", .out_x = &sx, .out_y = &sy}));
    OT_EXPECT(sy > 0.0f); /* scrolled down -> positive offset */

    optics_ui_release(ui);
}

static void test_precise_scroll_uses_pixel_distance(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Warm-up frame: place the pointer inside the scroll container */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){50, 50};
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200, 200);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "log"}});
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    /* Frame 2: 12 px touchpad scroll */
    in.scroll_y = 0.0f;
    in.scroll_pixels_y = -12.0f;
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200, 200);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "log"}});
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    float sx = 0, sy = 0;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "log", .out_x = &sx, .out_y = &sy}));
    OT_EXPECT_NEAR(sy, 12.0f, 0.001f);

    optics_ui_release(ui);
}

static void test_programmatic_scroll_is_applied_and_clamped(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input input = {.display_size = {200, 160}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &input);
    optics_ui_size(ui, 200, 80);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "jump-scroll"}});
    for (int i = 0; i < 10; i++) {
        optics_ui_push_id_int(ui, i);
        optics_ui_size(ui, 0, 20);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Item"});
        optics_ui_pop_id(ui);
    }
    optics_ui_scroll_end(ui);
    optics_ui_scroll_to(ui, &(optics_ui_scroll_to_opts){.id = "jump-scroll", .x = 0, .y = 60});
    optics_ui_test_end(ui);

    optics_ui_node *scroll = optics_ui_node_first_child(optics_ui_root(ui));
    optics_ui_node *first = optics_ui_node_first_child(scroll);
    OT_EXPECT(scroll != nullptr && first != nullptr);
    OT_EXPECT(fabsf(optics_ui_node_bounds(first).y + 60.0f) < 0.01f);

    optics_ui_release(ui);
}

static void test_scrollbar_gutter_clips_overflowing_descendants(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.gap = 0.0f;
    theme.scrollbar_width = 8.0f;
    theme.scrollbar_radius = 0.0f;
    theme.scrollbar_edge_inset = 0.0f;
    theme.color_scrollbar_track = optics_gfx_color_rgba(0, 255, 0, 255);
    theme.color_scrollbar_thumb = theme.color_scrollbar_track;
    theme.color_scrollbar_thumb_hover = theme.color_scrollbar_track;
    theme.color_scrollbar_thumb_active = theme.color_scrollbar_track;
    optics_ui_set_theme(ui, theme);

    optics_ui_input input = {.display_size = {100, 40}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &input);
    optics_ui_size(ui, 100.0f, 40.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "scroll-gutter"}});
    for (int i = 0; i < 2; i++) {
        optics_ui_size(ui, 100.0f, 30.0f);
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 0.0f, .cross = OPTICS_UI_STRETCH});
        optics_ui_size(ui, 100.0f, 30.0f);
        optics_ui_column_begin(
            ui, &(optics_ui_layout_opts){.bg = optics_gfx_color_rgba(255, 255, 255, 255)});
        optics_ui_close(ui);
        optics_ui_close(ui);
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 100,
                                                           .height = 40},
                                 &canvas) == OPTICS_GFX_OK);
    optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                         .clear_color = &black}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t width = 0, height = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &width, &height, &stride);
    OT_EXPECT(fb != nullptr && width == 100 && height == 40);
    bool gutter_is_clear = true;
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 92; x < width; x++) {
            const uint8_t *p = fb + (size_t)y * stride + (size_t)x * 4;
            gutter_is_clear &= p[0] == 0 && p[1] == 255 && p[2] == 0 && p[3] == 255;
        }
    }
    OT_EXPECT(gutter_is_clear);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* One frame of a 200 px END-anchored log holding `rows` 30 px rows. */
static float anchored_frame(optics_ui *ui, uint32_t rows, float wheel) {
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){50, 50};
    in.scroll_y = wheel;
    optics_ui_begin(ui, &in);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "chat", .height = 200},
                                                        .anchor = OPTICS_UI_SCROLL_ANCHOR_END});
    for (uint32_t i = 0; i < rows; i++) {
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 30}});
        optics_ui_close(ui);
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
    float y = -1.0f;
    OT_EXPECT(
        optics_ui_scroll_offset(ui, &(optics_ui_scroll_offset_opts){.id = "chat", .out_y = &y}));
    return y;
}

static void test_end_anchor_follows_growth_until_user_scrolls_away(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Content shorter than the view: nothing to follow. */
    OT_EXPECT(anchored_frame(ui, 3, 0.0f) == 0.0f);
    /* Growth past the view: a new END-anchored area rests at the end. */
    float end = anchored_frame(ui, 20, 0.0f);
    OT_EXPECT(end > 0.0f);
    /* Each new row keeps it at the (moving) end. */
    float grown = anchored_frame(ui, 25, 0.0f);
    OT_EXPECT(grown > end);
    OT_EXPECT(anchored_frame(ui, 25, 0.0f) == grown); /* steady: no drift */

    /* The user scrolls up: detached, the offset now stays put as rows arrive. */
    float up = anchored_frame(ui, 25, 2.0f);
    OT_EXPECT(up < grown);
    OT_EXPECT(anchored_frame(ui, 30, 0.0f) == up);

    /* Scrolling back down to the end re-attaches and following resumes. */
    (void)anchored_frame(ui, 30, -1000.0f);
    float reattached = anchored_frame(ui, 34, 0.0f);
    OT_EXPECT(reattached > up);
    OT_EXPECT(anchored_frame(ui, 36, 0.0f) > reattached);

    optics_ui_release(ui);
}

static bool column_has_green(optics_ui *ui, uint32_t w, uint32_t h, uint32_t x0, uint32_t x1,
                             uint32_t y0, uint32_t y1) {
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = w,
                                                           .height = h},
                                 &canvas) == OPTICS_GFX_OK);
    optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                         .clear_color = &black}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t cw = 0, ch = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &cw, &ch, &stride);
    OT_EXPECT(fb != nullptr && cw == w && ch == h);
    bool found = false;
    for (uint32_t y = y0; y < y1 && !found; y++) {
        for (uint32_t x = x0; x < x1; x++) {
            const uint8_t *p = fb + (size_t)y * stride + (size_t)x * 4;
            if (p[1] > 20 && p[0] < 10 && p[2] < 10) {
                found = true;
                break;
            }
        }
    }
    optics_gfx_canvas_release(canvas);
    return found;
}

static void auto_hide_frame(optics_ui *ui, optics_gfx_point cursor, float wheel, float dt,
                            bool open_popup, float *out_inner_y) {
    optics_ui_input in = {
        .display_size = {200, 120}, .cursor = cursor, .scroll_y = wheel, .dt_seconds = dt};
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200.0f, 120.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "outer"}});
    for (int i = 0; i < 8; i++) {
        optics_ui_size(ui, 180.0f, 30.0f);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){});
        optics_ui_close(ui);
    }
    if (open_popup)
        optics_ui_place_open(ui, "popup");
    if (optics_ui_place_begin(
            ui, &(optics_ui_place_opts){
                    .band = OPTICS_UI_BAND_POPUP,
                    .mode = OPTICS_UI_PLACE_EXACT,
                    .rect = {10.0f, 10.0f, 120.0f, 80.0f},
                    .transient = true,
                    .interactive = true,
                    .layout = {.box = {.id = "popup", .width = 120.0f, .height = 80.0f}}})) {
        optics_ui_size(ui, 120.0f, 80.0f);
        optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "inner"}});
        for (int i = 0; i < 8; i++) {
            optics_ui_size(ui, 100.0f, 24.0f);
            optics_ui_column_begin(ui, &(optics_ui_layout_opts){});
            optics_ui_close(ui);
        }
        optics_ui_scroll_end(ui);
        if (out_inner_y) {
            OT_EXPECT(optics_ui_scroll_offset(
                ui, &(optics_ui_scroll_offset_opts){.id = "inner", .out_y = out_inner_y}));
        }
        optics_ui_place_end(ui);
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
}

static void test_scrollbar_auto_hide_is_scoped_per_container(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.gap = 0.0f;
    theme.scrollbar_width = 8.0f;
    theme.scrollbar_radius = 0.0f;
    theme.color_scrollbar_track = 0;
    theme.color_scrollbar_thumb = optics_gfx_color_rgba(0, 255, 0, 255);
    theme.color_scrollbar_thumb_hover = theme.color_scrollbar_thumb;
    theme.color_scrollbar_thumb_active = theme.color_scrollbar_thumb;
    theme.scrollbar_auto_hide = true;
    optics_ui_set_theme(ui, theme);

    /* Open the popup and warm up two frames so both scrollbars have prev_rect. */
    auto_hide_frame(ui, (optics_gfx_point){50.0f, 40.0f}, 0.0f, 0.016f, true, nullptr);
    auto_hide_frame(ui, (optics_gfx_point){50.0f, 40.0f}, 0.0f, 0.016f, false, nullptr);

    /* At rest: both scrollbars are hidden and quiescent. */
    OT_EXPECT(!optics_ui_anim_pending(ui));
    OT_EXPECT(!column_has_green(ui, 200, 120, 188, 200, 0, 120));
    OT_EXPECT(!column_has_green(ui, 200, 120, 118, 130, 10, 90));

    /* Wheel scroll after a long idle (dt = 2.0s) must wake only the inner
     * scrollbar without burning through the hold window in one frame. */
    float outer_y = -1.0f, inner_y = -1.0f;
    auto_hide_frame(ui, (optics_gfx_point){50.0f, 40.0f}, -2.0f, 2.0f, false, &inner_y);
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "outer", .out_y = &outer_y}));
    OT_EXPECT(outer_y == 0.0f);
    OT_EXPECT(inner_y > 0.0f);
    OT_EXPECT(optics_ui_anim_pending(ui));
    OT_EXPECT(column_has_green(ui, 200, 120, 118, 130, 10, 90));
    OT_EXPECT(!column_has_green(ui, 200, 120, 188, 200, 0, 120));

    /* A few frames later, still within the hold window: inner stays visible. */
    for (int i = 0; i < 4; i++) {
        auto_hide_frame(ui, (optics_gfx_point){50.0f, 40.0f}, 0.0f, 0.05f, false, nullptr);
    }
    OT_EXPECT(column_has_green(ui, 200, 120, 118, 130, 10, 90));
    OT_EXPECT(!column_has_green(ui, 200, 120, 188, 200, 0, 120));

    /* Idle frames let the hold expire and fade the inner scrollbar to quiescence. */
    for (int i = 0; i < 60; i++) {
        auto_hide_frame(ui, (optics_gfx_point){50.0f, 40.0f}, 0.0f, 0.05f, false, nullptr);
    }
    OT_EXPECT(!optics_ui_anim_pending(ui));
    OT_EXPECT(!column_has_green(ui, 200, 120, 118, 130, 10, 90));
    OT_EXPECT(!column_has_green(ui, 200, 120, 188, 200, 0, 120));

    optics_ui_release(ui);
}

static void test_subpixel_overflow_does_not_reserve_gutter_or_draw_scrollbar(void) {
    const float residuals[] = {0.0001f, 0.25f, 0.5f};
    for (size_t i = 0; i < sizeof(residuals) / sizeof(residuals[0]); i++) {
        optics_ui *ui = nullptr;
        OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

        optics_ui_theme theme = optics_ui_theme_dark();
        theme.gap = 0.0f;
        theme.scrollbar_width = 8.0f;
        theme.scrollbar_radius = 0.0f;
        theme.color_scrollbar_track = 0;
        theme.color_scrollbar_thumb = optics_gfx_color_rgba(0, 255, 0, 255);
        theme.color_scrollbar_thumb_hover = theme.color_scrollbar_thumb;
        theme.color_scrollbar_thumb_active = theme.color_scrollbar_thumb;
        theme.scrollbar_auto_hide = false;
        optics_ui_set_theme(ui, theme);

        const float viewport_h = 100.0f - residuals[i];
        optics_ui_input in = {
            .display_size = {120.0f, 120.0f}, .cursor = {40.0f, 40.0f}, .dt_seconds = 0.016f};
        for (int pass = 0; pass < 2; pass++) {
            in.scroll_y = pass == 1 ? -4.0f : 0.0f;
            optics_ui_begin(ui, &in);
            optics_ui_size(ui, 120.0f, viewport_h);
            optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "fit"}});
            optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 100.0f}});
            optics_ui_close(ui);
            optics_ui_scroll_end(ui);
            optics_ui_test_end(ui);
        }

        optics_ui_node *scroll = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *child = scroll ? optics_ui_node_first_child(scroll) : nullptr;
        OT_EXPECT(scroll != nullptr && child != nullptr);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).w, 120.0f, 0.01f);

        float sy = -1.0f;
        OT_EXPECT(optics_ui_scroll_offset(
            ui, &(optics_ui_scroll_offset_opts){.id = "fit", .out_y = &sy}));
        OT_EXPECT(sy == 0.0f);
        OT_EXPECT(!column_has_green(ui, 120, 120, 108, 120, 0, 100));

        optics_ui_release(ui);
    }

    /* Real overflow (> 0.5px) still reserves the gutter, scrolls, and paints the thumb. */
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.gap = 0.0f;
    theme.scrollbar_width = 8.0f;
    theme.scrollbar_radius = 0.0f;
    theme.color_scrollbar_track = 0;
    theme.color_scrollbar_thumb = optics_gfx_color_rgba(0, 255, 0, 255);
    theme.color_scrollbar_thumb_hover = theme.color_scrollbar_thumb;
    theme.color_scrollbar_thumb_active = theme.color_scrollbar_thumb;
    theme.scrollbar_auto_hide = false;
    optics_ui_set_theme(ui, theme);

    optics_ui_input in = {
        .display_size = {120.0f, 120.0f}, .cursor = {40.0f, 40.0f}, .dt_seconds = 0.016f};
    for (int pass = 0; pass < 2; pass++) {
        in.scroll_y = pass == 1 ? -4.0f : 0.0f;
        optics_ui_begin(ui, &in);
        optics_ui_size(ui, 120.0f, 98.0f);
        optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "overflow"}});
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 100.0f}});
        optics_ui_close(ui);
        optics_ui_scroll_end(ui);
        optics_ui_test_end(ui);
    }

    optics_ui_node *scroll = optics_ui_node_first_child(optics_ui_root(ui));
    optics_ui_node *child = scroll ? optics_ui_node_first_child(scroll) : nullptr;
    OT_EXPECT(scroll != nullptr && child != nullptr);
    OT_EXPECT(optics_ui_node_bounds(child).w < 120.0f);

    float sy = -1.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "overflow", .out_y = &sy}));
    OT_EXPECT_NEAR(sy, 2.0f, 0.01f);
    OT_EXPECT(column_has_green(ui, 120, 120, 108, 120, 0, 98));

    optics_ui_release(ui);
}

static void test_scrollbar_default_spacing_and_padding_reservation(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Default theme reserves width (6) + edge_inset (4) + content_gap (8) = 18px. */
    optics_ui_theme theme = optics_ui_theme_dark();
    OT_EXPECT_NEAR(theme.scrollbar_edge_inset, 4.0f, 0.001f);
    OT_EXPECT_NEAR(theme.scrollbar_content_gap, 8.0f, 0.001f);
    theme.gap = 0.0f;
    optics_ui_set_theme(ui, theme);

    optics_ui_input in = {.display_size = {300, 300}, .dt_seconds = 0.016f};

    /* 1) No scroll padding: content width = 200 - 18 = 182. */
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200.0f, 80.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "no-pad"}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 200.0f}});
    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
    {
        optics_ui_node *sc = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *child = sc ? optics_ui_node_first_child(sc) : nullptr;
        OT_EXPECT(child != nullptr);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).w, 182.0f, 0.01f);
    }

    /* 2) Small scroll padding (12 < 18): trailing pad counts toward reserve ->
     * content width = 200 - 12 (left) - 18 (right reserve) = 170. */
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200.0f, 80.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "small-pad"},
                                                        .padding = {12.0f, 12.0f, 12.0f, 12.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 200.0f}});
    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
    {
        optics_ui_node *sc = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *child = sc ? optics_ui_node_first_child(sc) : nullptr;
        OT_EXPECT(child != nullptr);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).x, 12.0f, 0.01f);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).w, 170.0f, 0.01f);
    }

    /* 3) Generous scroll padding (24 >= 18): zero extra gutter -> symmetric 200 - 48 = 152. */
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200.0f, 80.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "wide-pad"},
                                                        .padding = {16.0f, 24.0f, 16.0f, 24.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 200.0f}});
    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
    {
        optics_ui_node *sc = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *child = sc ? optics_ui_node_first_child(sc) : nullptr;
        OT_EXPECT(child != nullptr);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).x, 24.0f, 0.01f);
        OT_EXPECT_NEAR(optics_ui_node_bounds(child).w, 152.0f, 0.01f);
    }

    optics_ui_release(ui);
}

static void test_wrap_label_reflows_without_explicit_max_width(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input in = {.display_size = {300, 300}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = 140.0f},
                                                        .gap = 4.0f,
                                                        .cross = OPTICS_UI_STRETCH});
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = "Soft volumetric northern-lights curtains drifting smoothly with music",
                .wrap = true});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "After"});
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    optics_ui_node *col = optics_ui_node_first_child(optics_ui_root(ui));
    optics_ui_node *wrapped = col ? optics_ui_node_first_child(col) : nullptr;
    optics_ui_node *after = wrapped ? optics_ui_node_next_sibling(wrapped) : nullptr;
    OT_EXPECT(wrapped != nullptr && after != nullptr);

    optics_gfx_rect wb = optics_ui_node_bounds(wrapped);
    optics_gfx_rect ab = optics_ui_node_bounds(after);
    /* Wrapped label fits within the 140px column, grows taller than one line,
     * and pushes the following sibling cleanly below it on frame 1. */
    OT_EXPECT(wb.w <= 140.5f);
    OT_EXPECT(wb.h > 32.0f);
    OT_EXPECT(ab.y >= wb.y + wb.h + 3.5f);

    optics_ui_release(ui);
}

static void test_wrap_label_reflows_inside_padded_scroll_and_flex_row(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.gap = 0.0f;
    optics_ui_set_theme(ui, theme);

    optics_ui_input in = {.display_size = {300, 300}, .dt_seconds = 0.016f};

    /* 1) Inside a padded overflowing scroll area: label wraps to W - pad.left - reserve
     * (200 - 12 - 18 = 170) without horizontal overflow. */
    optics_ui_begin(ui, &in);
    optics_ui_size(ui, 200.0f, 80.0f);
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "wrap-sc"},
                                                        .padding = {12.0f, 12.0f, 12.0f, 12.0f}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 4.0f, .cross = OPTICS_UI_STRETCH});
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = "Post-process atmosphere rendered over both background and GPU lyrics",
                .wrap = true});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 120.0f}});
    optics_ui_close(ui);
    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
    {
        optics_ui_node *sc = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *col = sc ? optics_ui_node_first_child(sc) : nullptr;
        optics_ui_node *lbl = col ? optics_ui_node_first_child(col) : nullptr;
        OT_EXPECT(lbl != nullptr);
        optics_gfx_rect lb = optics_ui_node_bounds(lbl);
        OT_EXPECT(lb.w <= 170.5f);
        OT_EXPECT(lb.h > 32.0f);
    }

    /* 2) Inside a fixed-width row with flex(1.0): label shrinks to remaining width and wraps. */
    optics_ui_begin(ui, &in);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.width = 180.0f}, .gap = 8.0f});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.width = 24.0f, .height = 24.0f}});
    optics_ui_close(ui);
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .box = {.flex = 1.0f},
                .text = "All files stay local on your device and are never uploaded anywhere",
                .wrap = true});
    optics_ui_close(ui);
    optics_ui_test_end(ui);
    {
        optics_ui_node *row = optics_ui_node_first_child(optics_ui_root(ui));
        optics_ui_node *icon = row ? optics_ui_node_first_child(row) : nullptr;
        optics_ui_node *lbl = icon ? optics_ui_node_next_sibling(icon) : nullptr;
        OT_EXPECT(lbl != nullptr);
        optics_gfx_rect lb = optics_ui_node_bounds(lbl);
        OT_EXPECT(lb.w <= 148.5f);
        OT_EXPECT(lb.h > 32.0f);
    }

    optics_ui_release(ui);
}

/* Stationary cursor over clickable items must remain OPTICS_UI_CURSOR_POINTER
 * across scroll frames, newly mounted virtualized rows, and memoized subtrees,
 * while respecting scrollbar gutter clipping, ABS occlusion, and explicit
 * overrides. */
static void test_cursor_hint_stable_while_scrolling(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.gap = 0.0f;
    theme.scrollbar_width = 8.0f;
    theme.scrollbar_edge_inset = 2.0f;
    theme.scrollbar_content_gap = 2.0f;
    theme.scrollbar_auto_hide = false;
    optics_ui_set_theme(ui, theme);

    const optics_gfx_point hover_pt = {40.0f, 15.0f};

    /* 1) Virtualized clickable list: scrolling mounts fresh rows (has_prev == false)
     *    under the stationary pointer; cursor_hint must stay POINTER every frame
     *    and anim_pending must schedule a settle frame for child hover visuals. */
    float scroll_y = 0.0f;
    for (int step = 0; step < 5; step++) {
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        in.cursor = hover_pt;
        if (step > 0)
            in.scroll_pixels_y = -30.0f;

        optics_ui_begin(ui, &in);
        if (optics_ui_scroll_begin(ui,
                                   &(optics_ui_scroll_opts){
                                       .box = {.id = "vlist", .width = 200.0f, .height = 90.0f}})) {
            uint32_t first = (uint32_t)(scroll_y / 30.0f);
            if (first > 0)
                optics_ui_spacer(ui, (float)first * 30.0f);
            for (uint32_t i = first; i < first + 6; i++) {
                char id[32];
                snprintf(id, sizeof id, "row_%u", i);
                optics_ui_button(ui, &(optics_ui_button_opts){
                                         .box = {.id = id, .width = 180.0f, .height = 30.0f},
                                         .label = id,
                                     });
            }
            optics_ui_spacer(ui, 300.0f);
            optics_ui_scroll_end(ui);
        }
        optics_ui_test_end(ui);

        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);
        if (step > 0)
            OT_EXPECT(optics_ui_anim_pending(ui));

        OT_EXPECT(optics_ui_scroll_offset(
            ui, &(optics_ui_scroll_offset_opts){.id = "vlist", .out_y = &scroll_y}));
    }

    /* 2) Cursor over the trailing scrollbar gutter must not inherit clipped
     *    child POINTER cursor. */
    {
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        in.cursor = (optics_gfx_point){195.0f, 15.0f};
        optics_ui_begin(ui, &in);
        if (optics_ui_scroll_begin(ui,
                                   &(optics_ui_scroll_opts){
                                       .box = {.id = "vlist", .width = 200.0f, .height = 90.0f}})) {
            for (uint32_t i = 0; i < 10; i++) {
                char id[32];
                snprintf(id, sizeof id, "row_%u", i);
                optics_ui_button(ui, &(optics_ui_button_opts){
                                         .box = {.id = id, .width = 200.0f, .height = 30.0f},
                                         .label = id,
                                     });
            }
            optics_ui_scroll_end(ui);
        }
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);
    }

    /* 3) Memoized clickable block scrolled under a stationary pointer (cache hit)
     *    still resolves to POINTER on the very frame it enters under the cursor. */
    {
        optics_ui_input warm = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        warm.cursor = (optics_gfx_point){40.0f, 15.0f};
        for (int frame = 0; frame < 3; frame++) {
            optics_ui_input in = warm;
            if (frame == 2)
                in.scroll_pixels_y = -60.0f;
            optics_ui_begin(ui, &in);
            if (optics_ui_scroll_begin(
                    ui, &(optics_ui_scroll_opts){
                            .box = {.id = "mlist", .width = 200.0f, .height = 90.0f}})) {
                optics_ui_spacer(ui, 60.0f);
                if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "mcard", .version = 1})) {
                    optics_ui_button(ui,
                                     &(optics_ui_button_opts){
                                         .box = {.id = "mbtn", .width = 180.0f, .height = 40.0f},
                                         .label = "Memo",
                                     });
                    optics_ui_memo_end(ui);
                }
                optics_ui_spacer(ui, 120.0f);
                optics_ui_scroll_end(ui);
            }
            optics_ui_test_end(ui);

            if (frame < 2)
                OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);
            else
                OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);
        }
    }

    /* 4) ABS modal occluding a base button resets cursor to DEFAULT on its very
     *    first frame, while an explicit optics_ui_set_cursor_hint still wins. */
    {
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        in.cursor = (optics_gfx_point){40.0f, 15.0f};
        optics_ui_begin(ui, &in);
        optics_ui_button(ui, &(optics_ui_button_opts){
                                 .box = {.id = "base_btn", .width = 160.0f, .height = 40.0f},
                                 .label = "Base",
                             });
        if (optics_ui_place_begin(ui, &(optics_ui_place_opts){
                                          .band = OPTICS_UI_BAND_MODAL,
                                          .mode = OPTICS_UI_PLACE_EXACT,
                                          .rect = {0.0f, 0.0f, 200.0f, 120.0f},
                                          .layout = {.box = {.id = "modal"}},
                                      })) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "Modal body"});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);

        optics_ui_begin(ui, &in);
        optics_ui_button(ui, &(optics_ui_button_opts){
                                 .box = {.id = "base_btn", .width = 160.0f, .height = 40.0f},
                                 .label = "Base",
                             });
        optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_GRABBING);
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_GRABBING);
    }

    /* 5) Dragging a scrollbar thumb over clickable buttons pins DEFAULT cursor. */
    {
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        /* Warm up scroll thumb geometry. */
        in.cursor = (optics_gfx_point){194.0f, 10.0f};
        optics_ui_begin(ui, &in);
        if (optics_ui_scroll_begin(
                ui, &(optics_ui_scroll_opts){
                        .box = {.id = "sb_drag", .width = 200.0f, .height = 90.0f}})) {
            for (uint32_t i = 0; i < 10; i++) {
                char id[32];
                snprintf(id, sizeof id, "sbtn_%u", i);
                optics_ui_button(ui, &(optics_ui_button_opts){
                                         .box = {.id = id, .width = 180.0f, .height = 30.0f},
                                         .label = id,
                                     });
            }
            optics_ui_scroll_end(ui);
        }
        optics_ui_test_end(ui);

        /* Press thumb, then drag horizontally into the button area. */
        in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
        in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
        optics_ui_begin(ui, &in);
        if (optics_ui_scroll_begin(
                ui, &(optics_ui_scroll_opts){
                        .box = {.id = "sb_drag", .width = 200.0f, .height = 90.0f}})) {
            for (uint32_t i = 0; i < 10; i++) {
                char id[32];
                snprintf(id, sizeof id, "sbtn_%u", i);
                optics_ui_button(ui, &(optics_ui_button_opts){
                                         .box = {.id = id, .width = 180.0f, .height = 30.0f},
                                         .label = id,
                                     });
            }
            optics_ui_scroll_end(ui);
        }
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);

        in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
        in.cursor = (optics_gfx_point){40.0f, 40.0f};
        optics_ui_begin(ui, &in);
        if (optics_ui_scroll_begin(
                ui, &(optics_ui_scroll_opts){
                        .box = {.id = "sb_drag", .width = 200.0f, .height = 90.0f}})) {
            for (uint32_t i = 0; i < 10; i++) {
                char id[32];
                snprintf(id, sizeof id, "sbtn_%u", i);
                optics_ui_button(ui, &(optics_ui_button_opts){
                                         .box = {.id = id, .width = 180.0f, .height = 30.0f},
                                         .label = id,
                                     });
            }
            optics_ui_scroll_end(ui);
        }
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);
    }

    /* 6) Dragging a slider outside its bounds keeps POINTER cursor. */
    {
        float val = 0.5f;
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        in.cursor = (optics_gfx_point){50.0f, 15.0f};
        optics_ui_begin(ui, &in);
        optics_ui_slider(ui, &(optics_ui_slider_opts){
                                 .box = {.id = "sl", .width = 120.0f, .height = 30.0f},
                                 .value = &val,
                                 .min = 0.0f,
                                 .max = 1.0f,
                             });
        optics_ui_test_end(ui);

        in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
        in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
        optics_ui_begin(ui, &in);
        optics_ui_slider(ui, &(optics_ui_slider_opts){
                                 .box = {.id = "sl", .width = 120.0f, .height = 30.0f},
                                 .value = &val,
                                 .min = 0.0f,
                                 .max = 1.0f,
                             });
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);

        in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
        in.cursor = (optics_gfx_point){150.0f, 90.0f}; /* far outside slider */
        optics_ui_begin(ui, &in);
        optics_ui_slider(ui, &(optics_ui_slider_opts){
                                 .box = {.id = "sl", .width = 120.0f, .height = 30.0f},
                                 .value = &val,
                                 .min = 0.0f,
                                 .max = 1.0f,
                             });
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);
    }

    /* 7) Disabled parent container suppresses cached memo button's POINTER cursor. */
    {
        optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
        in.cursor = (optics_gfx_point){180.0f, 100.0f}; /* away so memo captures */
        optics_ui_begin(ui, &in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "dwrap"}});
        if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "dmemo", .version = 1})) {
            optics_ui_button(ui, &(optics_ui_button_opts){
                                     .box = {.id = "dbtn", .width = 100.0f, .height = 30.0f},
                                     .label = "Dis",
                                 });
            optics_ui_memo_end(ui);
        }
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);

        in.cursor = (optics_gfx_point){40.0f, 15.0f};
        optics_ui_begin(ui, &in);
        optics_ui_column_begin(ui,
                               &(optics_ui_layout_opts){.box = {.id = "dwrap", .disabled = true}});
        if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "dmemo", .version = 1})) {
            optics_ui_button(ui, &(optics_ui_button_opts){
                                     .box = {.id = "dbtn", .width = 100.0f, .height = 30.0f},
                                     .label = "Dis",
                                 });
            optics_ui_memo_end(ui);
        }
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);
    }

    optics_ui_release(ui);
}

static void build_touch_scroll_frame(optics_ui *ui, const optics_ui_input *in,
                                     bool *child_clicked) {
    optics_ui_begin(ui, in);
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "touch_list", .width = 240, .height = 160}});
    for (int i = 0; i < 20; ++i) {
        char id[32];
        snprintf(id, sizeof id, "row_%d", i);
        optics_ui_response r = optics_ui_button(
            ui, &(optics_ui_button_opts){.label = id, .box = {.id = id, .height = 36}});
        if (r.clicked)
            *child_clicked = true;
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
}

/* Touch drag beyond 8 logical px slop scrolls content, cancels child button
 * click activation, and coasts smoothly with momentum fling (ADR-0230). */
static void test_touch_drag_slop_cancels_child_click_and_flings(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    bool child_clicked = false;

    /* Frame 0: establish layout and scrollable range. */
    optics_ui_input in = {
        .display_size = {240, 160}, .dt_seconds = 0.016f, .pointer_kind = OPTICS_UI_POINTER_TOUCH};
    build_touch_scroll_frame(ui, &in, &child_clicked);

    /* Frame 1: finger down on row_2 (y=90). */
    in.cursor = (optics_gfx_point){100.0f, 90.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);

    /* Frame 2..5: drag finger upward past 8px slop (dy = -16px/frame). */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    for (int f = 0; f < 4; ++f) {
        in.cursor.y -= 16.0f;
        build_touch_scroll_frame(ui, &in, &child_clicked);
    }

    /* Frame 6: finger lift. Drag must NOT click the child row. */
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);
    OT_EXPECT(!child_clicked);

    float off_at_release = 0.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "touch_list", .out_y = &off_at_release}));
    OT_EXPECT(off_at_release > 30.0f);

    /* Subsequent idle frames coast via momentum fling and request animation. */
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    in.cursor = (optics_gfx_point){-1e9f, -1e9f};
    bool saw_anim = false;
    for (int f = 0; f < 20; ++f) {
        build_touch_scroll_frame(ui, &in, &child_clicked);
        if (optics_ui_anim_pending(ui))
            saw_anim = true;
    }
    OT_EXPECT(saw_anim);

    float off_after_fling = 0.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "touch_list", .out_y = &off_after_fling}));
    OT_EXPECT(off_after_fling > off_at_release + 20.0f);

    /* Tap the centre of a fully visible row. A fixed screen coordinate can
     * land in the gap between two buttons after the fling. */
    optics_ui_node *scroll = optics_ui_node_first_child(optics_ui_root(ui));
    OT_REQUIRE(scroll != nullptr);
    optics_ui_node *row = optics_ui_node_first_child(scroll);
    while (row && optics_ui_node_bounds(row).y < 0)
        row = optics_ui_node_next_sibling(row);
    OT_REQUIRE(row != nullptr);
    const optics_gfx_rect bounds = optics_ui_node_bounds(row);
    OT_REQUIRE(bounds.w > 0 && bounds.h > 0 && bounds.y + bounds.h <= in.display_size.y);
    in.cursor = (optics_gfx_point){bounds.x + bounds.w * 0.5f, bounds.y + bounds.h * 0.5f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);
    OT_EXPECT(child_clicked);

    optics_ui_release(ui);
}

static void test_touch_scroll_sparse_motion_and_pointer_switch(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    bool clicked = false;
    optics_ui_input in = {.display_size = {240, 160},
                          .dt_seconds = 0.016f,
                          .pointer_kind = OPTICS_UI_POINTER_TOUCH,
                          .cursor = {100, 130}};
    float offset = 0;
    const optics_ui_scroll_offset_opts query = {.id = "touch_list", .out_y = &offset};
    build_touch_scroll_frame(ui, &in, &clicked);
    in.mouse_pressed[0] = in.mouse_down[0] = true;
    build_touch_scroll_frame(ui, &in, &clicked);

    /* A single coalesced move must retain travel beyond the 8 px slop. */
    in.mouse_pressed[0] = false;
    in.cursor.y -= 48;
    build_touch_scroll_frame(ui, &in, &clicked);
    OT_EXPECT(optics_ui_scroll_offset(ui, &query));
    OT_EXPECT(offset == 40);
    in.cursor.y -= 16;
    build_touch_scroll_frame(ui, &in, &clicked);
    OT_EXPECT(optics_ui_scroll_offset(ui, &query));
    const float before_switch = offset;

    /* Losing touch ownership is cancellation, not a finger lift. */
    in.pointer_kind = OPTICS_UI_POINTER_MOUSE;
    in.mouse_down[0] = false;
    for (int i = 0; i < 3; ++i)
        build_touch_scroll_frame(ui, &in, &clicked);
    OT_EXPECT(optics_ui_scroll_offset(ui, &query));
    OT_EXPECT(offset == before_switch);
    OT_EXPECT(!clicked);
    optics_ui_release(ui);
}

/* Tapping the right-edge scrollbar track with touch must not page-jump (ADR-0230). */
static void test_touch_scroll_ignores_scrollbar_track(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.scrollbar_width = 10.0f;
    optics_ui_set_theme(ui, theme);

    bool child_clicked = false;
    optics_ui_input in = {
        .display_size = {240, 160}, .dt_seconds = 0.016f, .pointer_kind = OPTICS_UI_POINTER_TOUCH};
    build_touch_scroll_frame(ui, &in, &child_clicked);

    /* Tap directly on the scrollbar track near the bottom-right corner. */
    in.cursor = (optics_gfx_point){235.0f, 140.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);

    float off_y = -1.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "touch_list", .out_y = &off_y}));
    OT_EXPECT(off_y == 0.0f);

    optics_ui_release(ui);
}

/* Horizontal drag inside a vertical-only scroll container abandons touch
 * tracking and does not scroll even on subsequent vertical drift (ADR-0230). */
static void test_touch_scroll_axis_lock_ignores_perpendicular_drag(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    bool child_clicked = false;
    optics_ui_input in = {
        .display_size = {240, 160}, .dt_seconds = 0.016f, .pointer_kind = OPTICS_UI_POINTER_TOUCH};
    build_touch_scroll_frame(ui, &in, &child_clicked);

    /* Finger down, then commit past slop horizontally. */
    in.cursor = (optics_gfx_point){100.0f, 80.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);

    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.cursor = (optics_gfx_point){125.0f, 82.0f};
    build_touch_scroll_frame(ui, &in, &child_clicked);

    /* Drift vertically after locking to horizontal: must remain un-scrolled. */
    in.cursor = (optics_gfx_point){140.0f, 40.0f};
    build_touch_scroll_frame(ui, &in, &child_clicked);

    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &child_clicked);

    float off_y = -1.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "touch_list", .out_y = &off_y}));
    OT_EXPECT(off_y == 0.0f);

    optics_ui_release(ui);
}

static void build_nested_touch_scroll_frame(optics_ui *ui, const optics_ui_input *in,
                                            float *out_inner_y) {
    optics_ui_begin(ui, in);
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "outer_s", .width = 240, .height = 200}});
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "inner_s", .width = 220, .height = 120}});
    for (int i = 0; i < 12; ++i) {
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 30}});
        optics_ui_column_end(ui);
    }
    optics_ui_scroll_end(ui);
    if (out_inner_y) {
        OT_EXPECT(optics_ui_scroll_offset(
            ui, &(optics_ui_scroll_offset_opts){.id = "inner_s", .out_y = out_inner_y}));
    }
    for (int i = 0; i < 12; ++i) {
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = 30}});
        optics_ui_column_end(ui);
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);
}

/* Nested vertical scroll areas claim touch tracking inner-to-outer so dragging
 * inside the inner viewport scrolls only the inner container (ADR-0230). */
static void test_touch_scroll_nested_claims_inner_only(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input in = {
        .display_size = {240, 200}, .dt_seconds = 0.016f, .pointer_kind = OPTICS_UI_POINTER_TOUCH};
    build_nested_touch_scroll_frame(ui, &in, nullptr);

    in.cursor = (optics_gfx_point){100.0f, 90.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_nested_touch_scroll_frame(ui, &in, nullptr);

    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    for (int f = 0; f < 4; ++f) {
        in.cursor.y -= 14.0f;
        build_nested_touch_scroll_frame(ui, &in, nullptr);
    }

    float inner_y = -1.0f;
    float outer_y = -1.0f;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_nested_touch_scroll_frame(ui, &in, &inner_y);
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "outer_s", .out_y = &outer_y}));
    OT_EXPECT(inner_y > 20.0f);
    OT_EXPECT(outer_y == 0.0f);

    optics_ui_release(ui);
}

/* Programmatic optics_ui_scroll_to cancels active touch fling momentum. */
static void test_scroll_to_cancels_touch_fling(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    bool clicked = false;
    optics_ui_input in = {
        .display_size = {240, 160}, .dt_seconds = 0.016f, .pointer_kind = OPTICS_UI_POINTER_TOUCH};
    build_touch_scroll_frame(ui, &in, &clicked);

    in.cursor = (optics_gfx_point){100.0f, 120.0f};
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &clicked);

    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    for (int f = 0; f < 4; ++f) {
        in.cursor.y -= 18.0f;
        build_touch_scroll_frame(ui, &in, &clicked);
    }
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    build_touch_scroll_frame(ui, &in, &clicked);

    /* Jump back to y=0 programmatically; subsequent idle frames must stay at 0. */
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = false;
    in.cursor = (optics_gfx_point){-1e9f, -1e9f};
    optics_ui_begin(ui, &in);
    optics_ui_scroll_to(ui, &(optics_ui_scroll_to_opts){.id = "touch_list", .x = 0.0f, .y = 0.0f});
    optics_ui_scroll_begin(
        ui, &(optics_ui_scroll_opts){.box = {.id = "touch_list", .width = 240, .height = 160}});
    for (int i = 0; i < 20; ++i) {
        char id[32];
        snprintf(id, sizeof id, "row_%d", i);
        (void)optics_ui_button(
            ui, &(optics_ui_button_opts){.label = id, .box = {.id = id, .height = 36}});
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    build_touch_scroll_frame(ui, &in, &clicked);
    float off_y = -1.0f;
    OT_EXPECT(optics_ui_scroll_offset(
        ui, &(optics_ui_scroll_offset_opts){.id = "touch_list", .out_y = &off_y}));
    OT_EXPECT_NEAR(off_y, 0.0f, 0.01f);

    optics_ui_release(ui);
}

int main(void) {
    test_end_anchor_follows_growth_until_user_scrolls_away();
    test_scroll_offset();
    test_precise_scroll_uses_pixel_distance();
    test_programmatic_scroll_is_applied_and_clamped();
    test_scrollbar_gutter_clips_overflowing_descendants();
    test_scrollbar_auto_hide_is_scoped_per_container();
    test_subpixel_overflow_does_not_reserve_gutter_or_draw_scrollbar();
    test_scrollbar_default_spacing_and_padding_reservation();
    test_wrap_label_reflows_without_explicit_max_width();
    test_wrap_label_reflows_inside_padded_scroll_and_flex_row();
    test_cursor_hint_stable_while_scrolling();
    test_touch_drag_slop_cancels_child_click_and_flings();
    test_touch_scroll_sparse_motion_and_pointer_switch();
    test_touch_scroll_ignores_scrollbar_track();
    test_touch_scroll_axis_lock_ignores_perpendicular_drag();
    test_touch_scroll_nested_claims_inner_only();
    test_scroll_to_cancels_touch_fling();
    return OT_REPORT();
}
