/* test_text_containment.c — text never paints outside the box it belongs to
 * (ADR-0185). Pixels, not just commands.
 *
 * Every case renders the same tree twice on the CPU canvas — once with an
 * over-long string, once with the string empty — and diffs the frames. The
 * pixels the string changes must all lie inside the widget's solved box, and
 * there must be some (so a widget that painted no text at all cannot pass).
 *
 * Asserts:
 *   1. a selectable label (default CLIP policy) wider than its box is cut at
 *      the box edge — replay clips a measured run to the extent the damage
 *      walk reports for it;
 *   2. a text edit holding an over-long line paints only inside its box,
 *      both at rest and focused with the caret scrolled to the end;
 *   3. a closable tab's over-long title is ellipsized into the space left of
 *      the reserved close slot.
 *
 * CPU backend on purpose: no device, no ICD.
 */
#include "../../src/render/drawlist.h"
#include "../../src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"

#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>
#include <optics/ui/patterns.h>

#include <stdio.h>
#include <string.h>

#define W 360
#define H 120
#define PAD 40.0f
#define BOX_W 120.0f
#define BOX_H 32.0f

static const optics_ui_input IN0 = {.display_size = {W, H}, .dt_seconds = 0.016f};
static const char LONG_TEXT[] = "kling_20261026_works__image1_strict_2187_0_1_final";

typedef enum widget : uint32_t {
    WIDGET_SELECTABLE,
    WIDGET_TEXTEDIT,
} widget;

typedef struct fixture {
    optics_ui *ui;
    optics_gfx_canvas *canvas;
} fixture;

static void fixture_open(fixture *f) {
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &f->ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = W,
                                                           .height = H},
                                 &f->canvas) == OPTICS_GFX_OK);
}

static void fixture_close(fixture *f) {
    optics_gfx_canvas_release(f->canvas);
    optics_ui_release(f->ui);
}

/* One frame: a padded root holding one fixed-size widget, so there is room
 * on every side for an overflow to show. Returns the widget's response. */
static optics_ui_response build(fixture *f, widget kind, char *buf, size_t cap, bool caret_end) {
    optics_ui_begin(f->ui, &IN0);
    optics_ui_column_begin(f->ui, &(optics_ui_layout_opts){
                                      .box = {.id = "root", .width = W, .height = H},
                                      .padding = optics_ui_insets_all(PAD),
                                  });
    optics_ui_response r = {};
    const optics_ui_box box = {.id = "w", .width = BOX_W, .height = BOX_H};
    if (kind == WIDGET_SELECTABLE)
        r = optics_ui_selectable(f->ui, &(optics_ui_selectable_opts){.box = box, .label = buf});
    else if (caret_end) /* inside the parent's id scope, where "w" resolves */
        optics_ui_textedit_set_caret(f->ui, &(optics_ui_textedit_set_caret_opts){
                                                .label = "w", .caret = (uint32_t)strlen(buf)});
    if (kind == WIDGET_TEXTEDIT)
        r = optics_ui_textedit(f->ui,
                               &(optics_ui_textedit_opts){.box = box, .buf = buf, .cap = cap});
    optics_ui_column_end(f->ui);
    optics_ui_test_end(f->ui);
    return r;
}

static void paint(fixture *f) {
    optics_gfx_color white = optics_gfx_color_rgba(255, 255, 255, 255);
    OT_EXPECT(optics_gfx_canvas_begin(f->canvas, &(optics_gfx_canvas_pass_desc){
                                                     .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                     .clear_color = &white}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(f->ui, f->canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(f->canvas) == OPTICS_GFX_OK);
}

static void grab(fixture *f, uint8_t *out) {
    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *px = optics_gfx_canvas_cpu_pixels(f->canvas, &w, &h, &stride);
    OT_REQUIRE(px != nullptr && w == W && h == H);
    for (uint32_t y = 0; y < H; y++)
        memcpy(out + (size_t)y * W * 4u, px + (size_t)y * stride, (size_t)W * 4u);
}

/* Changed pixels inside / outside `box` between two frames. */
static void diff(const uint8_t *a, const uint8_t *b, optics_gfx_rect box, uint32_t *inside,
                 uint32_t *outside) {
    *inside = 0;
    *outside = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const size_t o = ((size_t)y * W + (size_t)x) * 4u;
            if (memcmp(a + o, b + o, 4) == 0)
                continue;
            const bool in = (float)x >= box.x && (float)x < box.x + box.w && (float)y >= box.y &&
                            (float)y < box.y + box.h;
            *(in ? inside : outside) += 1u;
        }
    }
}

static uint8_t frame_long[W * H * 4];
static uint8_t frame_empty[W * H * 4];

/* Render the widget with `text` and with nothing; diff the two. When `focus_end`
 * is set the widget is focused with its caret at the end of the text (the
 * empty frame keeps the focus, so only the text differs). */
static void check_contained(widget kind, bool focus_end, const char *what) {
    fixture f = {};
    fixture_open(&f);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);

    optics_ui_response r = build(&f, kind, buf, sizeof buf, false);
    if (focus_end) {
        optics_ui_set_focus(f.ui, r.id);
        build(&f, kind, buf, sizeof buf, true);
    }
    /* Settle: interaction and scroll resolve against the previous frame. */
    build(&f, kind, buf, sizeof buf, false);
    r = build(&f, kind, buf, sizeof buf, false);
    const optics_gfx_rect box = r.rect;
    if (focus_end) {
        /* Really scrolled: focused, caret at the viewport's trailing edge. */
        OT_EXPECT(optics_ui_focused(f.ui, r.id));
        const optics_gfx_rect caret = optics_ui_caret_rect(f.ui);
        OT_EXPECT(caret.x > box.x + box.w * 0.5f && caret.x < box.x + box.w);
    }
    paint(&f);
    grab(&f, frame_long);

    buf[0] = '\0';
    build(&f, kind, buf, sizeof buf, false);
    paint(&f);
    grab(&f, frame_empty);

    uint32_t inside = 0, outside = 0;
    diff(frame_long, frame_empty, box, &inside, &outside);
    if (outside != 0 || inside == 0)
        fprintf(stderr, "%s: %u px changed inside, %u outside box (%.1f,%.1f %.1fx%.1f)\n", what,
                inside, outside, box.x, box.y, box.w, box.h);
    OT_EXPECT(inside > 0u);
    OT_EXPECT(outside == 0u);
    if (focus_end) {
        /* Exclude both caret positions. Even a completely culled text run
         * would move the caret between the two frames. */
        const optics_gfx_rect middle = {box.x + box.w * 0.25f, box.y, box.w * 0.5f, box.h};
        diff(frame_long, frame_empty, middle, &inside, &outside);
        OT_EXPECT(inside > 0u);
    }
    fixture_close(&f);
}

static void test_selectable_label_is_cut_at_box(void) {
    check_contained(WIDGET_SELECTABLE, false, "selectable");
}

static void test_textedit_at_rest_is_contained(void) {
    check_contained(WIDGET_TEXTEDIT, false, "textedit at rest");
}

static void test_textedit_scrolled_to_end_is_contained(void) {
    check_contained(WIDGET_TEXTEDIT, true, "textedit scrolled");
}

/* First frame, then a resize. Neither the field's intrinsic width nor
 * the preceding frame's viewport can stand in for this frame's layout. */
static void test_textedit_flex_clip_tracks_solved_width(void) {
    fixture f = {};
    fixture_open(&f);
    char buf[128];
    const float widths[] = {W - 2 * PAD, BOX_W};
    for (int i = 0; i < 2; i++) {
        const optics_gfx_rect box = {PAD, PAD, widths[i], BOX_H};
        for (int empty = 0; empty < 2; empty++) {
            snprintf(buf, sizeof buf, "%s", empty ? "" : LONG_TEXT);
            optics_ui_begin(f.ui, &IN0);
            optics_ui_column_begin(f.ui, &(optics_ui_layout_opts){
                                             .box = {.width = box.w + 2 * PAD, .height = H},
                                             .cross = OPTICS_UI_STRETCH,
                                             .padding = optics_ui_insets_all(PAD),
                                         });
            optics_ui_response response =
                optics_ui_textedit(f.ui, &(optics_ui_textedit_opts){
                                             .box = {.id = "search", .height = BOX_H},
                                             .leading_icon = OPTICS_UI_ICON_CHECK,
                                             .leading_icon_size = 16.0f,
                                             .buf = buf,
                                             .cap = sizeof buf,
                                         });
            optics_ui_column_end(f.ui);
            optics_ui_test_end(f.ui);
            const optics_gfx_rect actual = optics_ui_node_bounds(optics_ui_find(f.ui, response.id));
            OT_EXPECT(actual.x == box.x && actual.w == box.w);
            paint(&f);
            grab(&f, empty ? frame_empty : frame_long);
        }
        uint32_t inside = 0, outside = 0;
        diff(frame_long, frame_empty, box, &inside, &outside);
        OT_EXPECT(outside == 0);
        const optics_gfx_rect tail = {box.x + box.w - 48, box.y, 48, box.h};
        diff(frame_long, frame_empty, tail, &inside, &outside);
        OT_EXPECT(inside > 0);
    }
    fixture_close(&f);
}

static void test_tab_title_ellipsized_before_close_slot(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_tab_item tabs[2] = {
        {.title = LONG_TEXT, .icon = OPTICS_UI_ICON_NONE, .closable = true},
        {.title = LONG_TEXT, .icon = OPTICS_UI_ICON_NONE, .closable = false},
    };
    for (int frame = 0; frame < 2; frame++) {
        optics_ui_begin(ui, &(optics_ui_input){.display_size = {800, 60}, .dt_seconds = 0.016f});
        (void)optics_ui_tab_strip(ui, &(optics_ui_tab_strip_opts){.id = "tabs",
                                                                  .tabs = tabs,
                                                                  .tab_count = 2,
                                                                  .height = 36.0f,
                                                                  .min_tab_width = 100.0f,
                                                                  .max_tab_width = 180.0f});
        optics_ui_test_end(ui);
    }

    /* root -> strip row -> tab_0, tab_1 */
    optics_ui_node *root = optics_ui_root(ui);
    optics_ui_node *strip = root ? root->first_child : nullptr;
    optics_ui_node *n = strip ? strip->first_child : nullptr;
    for (uint32_t i = 0; i < 2; i++, n = n ? n->next_sibling : nullptr) {
        OT_REQUIRE(n != nullptr);
        OT_EXPECT(n->final_rect.w <= 180.0f + 0.01f);

        const optics_ui_draw_cmd *title = nullptr;
        for (uint32_t k = 0; k < n->cmd_count; k++)
            if (n->cmds[k].kind == OPTICS_UI_DRAW_TEXT)
                title = &n->cmds[k];
        OT_REQUIRE(title != nullptr && title->text != nullptr);
        const size_t tl = strlen(title->text);
        OT_EXPECT(tl >= 3 && memcmp(title->text + tl - 3, "\xe2\x80\xa6", 3) == 0);
        OT_EXPECT(title->text_advance <= n->final_rect.w - title->text_fit_inset + 0.5f);

        /* The closable tab keeps the close slot (16 + 6 px) free of its title. */
        const float close_slot = i == 0 ? 22.0f : 0.0f;
        const float title_end = title->rel.x + title->text_advance;
        OT_EXPECT(title_end <= n->final_rect.w - close_slot + 0.5f);
    }

    optics_ui_release(ui);
}

static void test_hovered_link_underline_is_contained(void) {
    fixture f = {};
    fixture_open(&f);
    const optics_gfx_rect box = {PAD, PAD, BOX_W, BOX_H};
    const optics_ui_input hover = {
        .display_size = {W, H},
        .dt_seconds = 0.05f,
        .cursor = {box.x + 12.0f, box.y + box.h * 0.5f},
    };
    for (int empty = 0; empty < 2; empty++) {
        const char *label = empty ? "" : LONG_TEXT;
        for (int frame = 0; frame < 6; frame++) {
            optics_ui_begin(f.ui, &hover);
            optics_ui_column_begin(f.ui, &(optics_ui_layout_opts){
                                             .box = {.id = "root", .width = W, .height = H},
                                             .padding = optics_ui_insets_all(PAD),
                                         });
            optics_ui_button(f.ui, &(optics_ui_button_opts){
                                       .box = {.id = "lnk", .width = BOX_W, .height = BOX_H},
                                       .label = label,
                                       .variant = OPTICS_UI_BUTTON_LINK,
                                   });
            optics_ui_column_end(f.ui);
            optics_ui_test_end(f.ui);
        }
        paint(&f);
        grab(&f, empty ? frame_empty : frame_long);
    }
    uint32_t inside = 0, outside = 0;
    diff(frame_long, frame_empty, box, &inside, &outside);
    if (outside != 0 || inside == 0)
        fprintf(stderr, "link underline: %u px inside, %u outside\n", inside, outside);
    OT_EXPECT(inside > 0u);
    OT_EXPECT(outside == 0u);
    fixture_close(&f);
}

static void test_rich_label_decorations_are_contained(void) {
    fixture f = {};
    fixture_open(&f);
    const optics_gfx_rect box = {PAD, PAD, BOX_W, BOX_H};
    const optics_ui_text_span spans[] = {{
        .byte_end = strlen(LONG_TEXT),
        .background = optics_gfx_color_rgba(80, 120, 220, 96),
        .underline = true,
        .strikethrough = true,
    }};
    for (int empty = 0; empty < 2; empty++) {
        optics_ui_begin(f.ui, &IN0);
        optics_ui_column_begin(f.ui, &(optics_ui_layout_opts){
                                         .box = {.id = "root", .width = W, .height = H},
                                         .padding = optics_ui_insets_all(PAD),
                                     });
        optics_ui_label(f.ui, &(optics_ui_label_opts){
                                  .box = {.id = "rich", .width = BOX_W, .height = BOX_H},
                                  .text = empty ? "" : LONG_TEXT,
                                  .spans = empty ? nullptr : spans,
                                  .span_count = empty ? 0u : 1u,
                              });
        optics_ui_column_end(f.ui);
        optics_ui_test_end(f.ui);
        paint(&f);
        grab(&f, empty ? frame_empty : frame_long);
    }
    uint32_t inside = 0, outside = 0;
    diff(frame_long, frame_empty, box, &inside, &outside);
    if (outside != 0 || inside == 0)
        fprintf(stderr, "rich label: %u px inside, %u outside\n", inside, outside);
    OT_EXPECT(inside > 0u);
    OT_EXPECT(outside == 0u);
    fixture_close(&f);
}

int main(void) {
    test_selectable_label_is_cut_at_box();
    test_textedit_at_rest_is_contained();
    test_textedit_scrolled_to_end_is_contained();
    test_textedit_flex_clip_tracks_solved_width();
    test_tab_title_ellipsized_before_close_slot();
    test_hovered_link_underline_is_contained();
    test_rich_label_decorations_are_contained();
    return OT_REPORT();
}
