/* test_selectable.c — selectable row click + selected-state semantics. */

#include "../../libs/ui/src/render/drawlist.h"
#include "../../libs/ui/src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static void pixel(const uint8_t *fb, uint32_t stride, uint32_t x, uint32_t y, uint8_t out[4]) {
    const uint8_t *p = fb + (size_t)y * stride + (size_t)x * 4;
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = p[3];
}

static void test_selectable_click(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Frame 1: establish prev_rect */
    optics_ui_begin(ui, &IN0);
    bool clicked =
        optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Note", .selected = false})
            .clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(!clicked);

    /* Frame 2: press (no click yet) */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 12};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    clicked =
        optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Note", .selected = false})
            .clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(!clicked);

    /* Frame 3: release inside -> click */
    in = IN0;
    in.cursor = (optics_gfx_point){20, 12};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    clicked =
        optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Note", .selected = false})
            .clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(clicked);

    optics_ui_release(ui);
}

/* The selected flag is surfaced to assistive tech as a checked state, and a
 * disabled selectable never reports a click. */
static void test_selectable_selected_and_disabled(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Note", .selected = true});
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 12};
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    bool clicked = optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Note",
                                                                         .selected = true,
                                                                         .box = {.disabled = true}})
                       .clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(!clicked);

    optics_ui_release(ui);
}

static void test_selected_surface_uses_theme(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme theme = optics_ui_theme_dark();
    theme.color_active = optics_gfx_color_rgba(0, 255, 0, 255);
    theme.color_accent = optics_gfx_color_rgba(255, 0, 0, 255);
    theme.corner_radius = 10.0f;
    optics_ui_set_theme(ui, theme);

    optics_ui_input input = {.display_size = {100, 40}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &input);
    optics_ui_size(ui, 100.0f, 40.0f);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Selected", .selected = true});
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
    uint8_t p[4];
    pixel(fb, stride, 1, 20, p);
    OT_EXPECT(p[0] < 5 && p[1] > 250 && p[2] < 5); /* themed surface, no red rail */
    pixel(fb, stride, 1, 1, p);
    OT_EXPECT(p[0] < 5 && p[1] < 5 && p[2] < 5); /* left corner remains rounded */

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* An opaque selection fill must not cover the inside half of the stroke.
 * Ordinary list rows stay borderless even when the theme has a stroke. */
static void test_selectable_outline(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme theme = optics_ui_theme_default();
    theme.border_width = 2.0f;
    optics_ui_set_theme(ui, theme);

    optics_ui_selectable_opts row = {
        .label = "Disk",
        .selected = true,
        .box.style = {.fields = OPTICS_UI_STYLE_BORDER | OPTICS_UI_STYLE_CORNER_RADIUS,
                      .border = optics_gfx_color_rgba(73, 78, 196, 255),
                      .corner_radius = 10.0f}};
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){300, 180};
    optics_ui_begin(ui, &in);
    optics_ui_id id = optics_ui_selectable(ui, &row).id;
    optics_ui_test_end(ui);
    const optics_ui_node *n = optics_ui_find(ui, id);
    OT_REQUIRE(n != nullptr && n->cmd_count == 2);
    OT_EXPECT(n->cmds[0].kind == OPTICS_UI_DRAW_RECT);
    OT_EXPECT(n->cmds[1].kind == OPTICS_UI_DRAW_TEXT);

    row.box.style.fields |= OPTICS_UI_STYLE_BORDER_WIDTH;
    row.box.style.border_width = 1.0f;
    optics_ui_begin(ui, &in);
    optics_ui_selectable(ui, &row);
    optics_ui_test_end(ui);
    n = optics_ui_find(ui, id);
    OT_REQUIRE(n != nullptr && n->cmd_count == 3);
    OT_EXPECT(n->cmds[0].kind == OPTICS_UI_DRAW_RECT);
    OT_EXPECT(n->cmds[1].kind == OPTICS_UI_DRAW_BORDER);
    OT_EXPECT(n->cmds[2].kind == OPTICS_UI_DRAW_TEXT);
    OT_EXPECT(n->cmds[1].color == row.box.style.border);
    OT_EXPECT(n->cmds[1].width == 1.0f);
    for (int i = 0; i < 2; ++i) {
        const optics_ui_draw_cmd *cmd = &n->cmds[i];
        OT_EXPECT(cmd->rel.x == 0 && cmd->rel.y == 0 && cmd->rel.w == 0 && cmd->rel.h == 0);
        OT_EXPECT(cmd->corner_radii.tl == 10 && cmd->corner_radii.tr == 10 &&
                  cmd->corner_radii.bl == 10 && cmd->corner_radii.br == 10);
    }

    row.selected = false;
    optics_ui_begin(ui, &in);
    optics_ui_selectable(ui, &row);
    optics_ui_test_end(ui);
    n = optics_ui_find(ui, id);
    OT_REQUIRE(n != nullptr && n->cmd_count == 2);
    OT_EXPECT(n->cmds[0].kind == OPTICS_UI_DRAW_BORDER);
    OT_EXPECT(n->cmds[1].kind == OPTICS_UI_DRAW_TEXT);
    optics_ui_release(ui);
}

/* Hovering a selectable row over a container whose surface differs from
 * `theme.color_bg` must blend `color_hover` from transparent rather than
 * mixing in opaque `theme.color_bg`. */
static void test_selectable_hover_blends_from_transparent(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme theme = optics_ui_theme_default();
    theme.color_bg = optics_gfx_color_rgba(255, 255, 255, 255);
    theme.color_hover = optics_gfx_color_rgba(20, 24, 36, 48);
    theme.corner_radius = 6.0f;
    optics_ui_set_theme(ui, theme);

    const optics_gfx_color sidebar_bg = optics_gfx_color_rgba(210, 214, 224, 255);
    optics_ui_input input = {.display_size = {120, 40}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &input);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){.box = {.width = 120.0f, .height = 40.0f}, .bg = sidebar_bg});
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.width = 120.0f, .height = 40.0f},
                                                          .label = "Item",
                                                          .selected = false});
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);

    input.cursor = (optics_gfx_point){10.0f, 20.0f};
    optics_ui_begin(ui, &input);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){.box = {.width = 120.0f, .height = 40.0f}, .bg = sidebar_bg});
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.width = 120.0f, .height = 40.0f},
                                                          .label = "Item",
                                                          .selected = false});
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);

    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 120,
                                                           .height = 40},
                                 &canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .clear_color = &sidebar_bg}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t width = 0, height = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &width, &height, &stride);
    OT_EXPECT(fb != nullptr);
    uint8_t p[4];
    pixel(fb, stride, 110, 20, p);
    /* Dark translucent hover over (210, 214, 224) must darken, not lighten
     * toward white `theme.color_bg`. */
    OT_EXPECT(p[0] < 210 && p[1] < 214 && p[2] < 224);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* A hovered row is a clickable row: the default policy follows the interaction
 * seam and asks for the hand pointer. A row that selects DATA rather than
 * navigating opts into the desktop arrow; the row must not steal the cursor
 * from its container either way. */
static void test_selectable_hover_cursor_policy(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Frame 1: establish prev_rect. */
    optics_ui_begin(ui, &IN0);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "auto"}, .label = "Auto"});
    optics_ui_test_end(ui);

    /* Hovered, AUTO (default): hand. */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 12};
    optics_ui_begin(ui, &in);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "auto"}, .label = "Auto"});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_POINTER);

    /* Hovered, ARROW: standard arrow. */
    optics_ui_begin(ui, &in);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "auto"},
                                                          .label = "Auto",
                                                          .cursor = OPTICS_UI_CURSOR_POLICY_ARROW});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);

    /* Pointer away: nothing claims the hand. */
    optics_ui_input away = IN0;
    away.cursor = (optics_gfx_point){300, 150};
    optics_ui_begin(ui, &away);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "auto"}, .label = "Auto"});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_DEFAULT);

    optics_ui_release(ui);
}

static void test_selectable_ink_hierarchy(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_theme th = optics_ui_theme_dark();
    optics_ui_set_theme(ui, th);

    const optics_gfx_color explicit_fg = optics_gfx_color_rgba(0x11, 0xaa, 0x44, 0xff);
    optics_ui_begin(ui, &IN0);
    optics_ui_id sel_id =
        optics_ui_selectable(
            ui,
            &(optics_ui_selectable_opts){.box = {.id = "sel"}, .label = "Active", .selected = true})
            .id;
    optics_ui_id unsel_id =
        optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "unsel"},
                                                              .label = "Idle",
                                                              .selected = false})
            .id;
    optics_ui_id custom_id =
        optics_ui_selectable(
            ui,
            &(optics_ui_selectable_opts){
                .box = {.id = "custom", .style = {.fields = OPTICS_UI_STYLE_FG, .fg = explicit_fg}},
                .label = "Custom",
                .selected = false})
            .id;
    optics_ui_test_end(ui);

    const optics_ui_node *sel = optics_ui_find(ui, sel_id);
    const optics_ui_node *unsel = optics_ui_find(ui, unsel_id);
    const optics_ui_node *custom = optics_ui_find(ui, custom_id);
    OT_REQUIRE(sel != nullptr && sel->cmd_count >= 1);
    OT_REQUIRE(unsel != nullptr && unsel->cmd_count >= 1);
    OT_REQUIRE(custom != nullptr && custom->cmd_count >= 1);

    const optics_ui_draw_cmd *sel_txt = &sel->cmds[sel->cmd_count - 1];
    const optics_ui_draw_cmd *unsel_txt = &unsel->cmds[unsel->cmd_count - 1];
    const optics_ui_draw_cmd *custom_txt = &custom->cmds[custom->cmd_count - 1];
    OT_REQUIRE(sel_txt->kind == OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(unsel_txt->kind == OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(custom_txt->kind == OPTICS_UI_DRAW_TEXT);

    OT_EXPECT(sel_txt->color == th.color_fg);
    OT_EXPECT(unsel_txt->color != th.color_fg);
    OT_EXPECT(unsel_txt->color != th.color_disabled);
    OT_EXPECT(custom_txt->color == explicit_fg);
    OT_EXPECT_NEAR(sel_txt->text_weight, 0.5f * (th.font_weight + th.font_weight_bold), 0.01f);
    OT_EXPECT_NEAR(unsel_txt->text_weight, th.font_weight, 0.01f);

    optics_ui_release(ui);
}

/* Optical rail alignment: a selectable row stacked beneath a textedit shares
 * the same horizontal text inset (`theme.padding`), while keeping its vertical
 * inset compact (`theme.gap`). */
static void test_selectable_aligns_with_textedit_rail(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_theme th = optics_ui_theme_dark();
    optics_ui_set_theme(ui, th);

    char buf[32] = "Filter";
    optics_ui_begin(ui, &IN0);
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){.box = {.width = 220.0f}, .cross = OPTICS_UI_STRETCH});
    optics_ui_id te_id =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "filter"}, .buf = buf, .cap = sizeof buf})
            .id;
    optics_ui_id row_id =
        optics_ui_selectable(ui,
                             &(optics_ui_selectable_opts){.box = {.id = "row"}, .label = "General"})
            .id;
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    const optics_ui_node *te = optics_ui_find(ui, te_id);
    const optics_ui_node *row = optics_ui_find(ui, row_id);
    OT_REQUIRE(te != nullptr && row != nullptr);

    float te_text_x = -1.0f;
    for (uint32_t i = 0; i < te->cmd_count; i++) {
        if (te->cmds[i].kind == OPTICS_UI_DRAW_TEXT) {
            te_text_x = te->cmds[i].rel.x;
            break;
        }
    }
    float row_text_x = -1.0f;
    for (uint32_t i = 0; i < row->cmd_count; i++) {
        if (row->cmds[i].kind == OPTICS_UI_DRAW_TEXT) {
            row_text_x = row->cmds[i].rel.x;
            break;
        }
    }
    OT_EXPECT(te_text_x >= 0.0f && row_text_x >= 0.0f);
    OT_EXPECT_NEAR(row_text_x, te_text_x, 0.51f);
    OT_EXPECT_NEAR(row_text_x, th.padding, 0.51f);
    OT_EXPECT_NEAR(row->final_rect.h, th.font_size + 2.0f * th.gap, 0.51f);

    optics_ui_release(ui);
}

int main(void) {
    test_selectable_click();
    test_selectable_selected_and_disabled();
    test_selected_surface_uses_theme();
    test_selectable_outline();
    test_selectable_hover_blends_from_transparent();
    test_selectable_hover_cursor_policy();
    test_selectable_ink_hierarchy();
    test_selectable_aligns_with_textedit_rail();
    return OT_REPORT();
}
