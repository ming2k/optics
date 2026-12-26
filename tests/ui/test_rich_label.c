/* test_rich_label.c — labels with styled spans (ADR-0204). CPU-only. */

#include "../../libs/ui/src/render/paint_bounds.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

static uint32_t count_cmds(const optics_ui_node *n, optics_ui_draw_kind kind) {
    uint32_t c = 0;
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        c += n->cmds[i].kind == kind;
    return c;
}

static const optics_ui_draw_cmd *text_cmd(const optics_ui_node *n, const char *text) {
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        if (n->cmds[i].kind == OPTICS_UI_DRAW_TEXT && strcmp(n->cmds[i].text, text) == 0)
            return &n->cmds[i];
    return nullptr;
}

static optics_ui_node *build_one(optics_ui *ui, const optics_ui_label_opts *opts) {
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, opts);
    optics_ui_test_end(ui);
    return optics_ui_node_first_child(optics_ui_root(ui));
}

static void test_single_span_matches_plain_label(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_text_span one[] = {{.byte_end = 11}};
    const optics_ui_label_opts cases[] = {
        {.text = "Hello world"},
        {.text = "Hello world", .box = {.width = 180, .height = 64}, .align = OPTICS_UI_CENTER},
        {.text = "Hello world", .box = {.width = 180, .height = 64}, .align = OPTICS_UI_END},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const optics_ui_node *plain = build_one(ui, &cases[i]);
        const optics_gfx_rect plain_rect = optics_ui_node_bounds(plain);
        const optics_ui_draw_cmd *plain_cmd = text_cmd(plain, cases[i].text);
        OT_REQUIRE(plain_cmd);
        const optics_gfx_rect plain_ink = optics_ui__cmd_paint_extent(plain_rect, plain_cmd);

        optics_ui_label_opts spanned = cases[i];
        spanned.spans = one;
        spanned.span_count = 1;
        const optics_ui_node *rich = build_one(ui, &spanned);
        const optics_gfx_rect rich_rect = optics_ui_node_bounds(rich);
        const optics_ui_draw_cmd *rich_cmd = text_cmd(rich, spanned.text);
        OT_REQUIRE(rich_cmd);
        const optics_gfx_rect rich_ink = optics_ui__cmd_paint_extent(rich_rect, rich_cmd);
        OT_EXPECT(rich_rect.w == plain_rect.w);
        OT_EXPECT(rich_rect.h == plain_rect.h);
        OT_EXPECT(rich_ink.x == plain_ink.x);
        OT_EXPECT(rich_ink.y == plain_ink.y);
        OT_EXPECT(rich_ink.w == plain_ink.w);
        OT_EXPECT(rich_ink.h == plain_ink.h);
    }
    optics_ui_release(ui);
}

static void test_runs_carry_their_styles(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const char *text = "use code and bold, italic";
    const optics_ui_text_span spans[] = {
        {.byte_end = 4},
        {.byte_end = 8, .family = OPTICS_UI_TEXT_FAMILY_MONO, .background = 0x40000000u},
        {.byte_end = 13},
        {.byte_end = 17, .weight = 700.0f, .color = 0xFFFF0000u},
        {.byte_end = 19},
        {.byte_end = 25, .italic = true},
    };
    const optics_ui_node *n =
        build_one(ui, &(optics_ui_label_opts){.text = text, .spans = spans, .span_count = 6});
    OT_EXPECT(count_cmds(n, OPTICS_UI_DRAW_TEXT) == 6);
    OT_EXPECT(count_cmds(n, OPTICS_UI_DRAW_RECT) == 1); /* the code chip */
    const optics_ui_draw_cmd *code = text_cmd(n, "code");
    const optics_ui_draw_cmd *bold = text_cmd(n, "bold");
    const optics_ui_draw_cmd *ital = text_cmd(n, "italic");
    const optics_ui_draw_cmd *use = text_cmd(n, "use ");
    OT_EXPECT(code && code->text_family == OPTICS_UI_TEXT_FAMILY_MONO);
    OT_EXPECT(bold && bold->text_weight == 700.0f && bold->color == 0xFFFF0000u);
    OT_EXPECT(ital && ital->text_italic);
    OT_EXPECT(use && code && bold && use->rel.x < code->rel.x && code->rel.x < bold->rel.x);
    OT_EXPECT(use && bold && use->color != bold->color); /* span colour vs foreground */
    optics_ui_release(ui);
}

static void test_spanned_label_wraps(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const char *text = "alpha beta gamma delta epsilon zeta eta theta";
    const optics_ui_text_span spans[] = {
        {.byte_end = 11}, {.byte_end = 22, .weight = 700.0f}, {.byte_end = strlen(text)}};
    const optics_ui_node *one =
        build_one(ui, &(optics_ui_label_opts){.text = text, .spans = spans, .span_count = 3});
    const float single_h = optics_ui_node_bounds(one).h;
    const optics_ui_node *n = build_one(ui, &(optics_ui_label_opts){.box = {.max_width = 120},
                                                                    .text = text,
                                                                    .wrap = true,
                                                                    .spans = spans,
                                                                    .span_count = 3});
    const optics_gfx_rect r = optics_ui_node_bounds(n);
    OT_EXPECT(r.w <= 120.0f);
    OT_EXPECT(r.h > 2.0f * single_h);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    optics_ui_release(ui);
}

static void test_invalid_spans_fall_back_to_plain_text(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_text_span bad[] = {{.byte_end = 2}};
    const optics_ui_node *n =
        build_one(ui, &(optics_ui_label_opts){.text = "abcdef", .spans = bad, .span_count = 1});
    OT_EXPECT(count_cmds(n, OPTICS_UI_DRAW_TEXT) == 1);
    OT_EXPECT(text_cmd(n, "abcdef") != nullptr);
    OT_EXPECT(optics_ui_node_bounds(n).w > 0.0f);
    optics_ui_release(ui);
}

int main(void) {
    test_single_span_matches_plain_label();
    test_runs_carry_their_styles();
    test_spanned_label_wraps();
    test_invalid_spans_fall_back_to_plain_text();
    return OT_REPORT();
}
