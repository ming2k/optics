/* test_text_spans.c — styled-span paragraph layout contract (ADR-0204).
 *
 * Assertions are relative (a span measured alone, a plain paragraph laid out
 * in the same style), so they hold on the real shaping backend and on the
 * measure-only monospace fallback alike.
 */

#include "optics_test.h"
#include <math.h>
#include <optics/text.h>
#include <string.h>

static const optics_text_style BASE = {.size_px = 10.0f, .weight = 400.0f};

static bool near(float a, float b) {
    return fabsf(a - b) <= 0.05f;
}

static float width_of(optics_text_ctx *t, const char *s, size_t len, const optics_text_style *st) {
    return optics_text_measure(t, &(optics_text_measure_opts){.utf8 = s, .len = len, .style = st})
        .width;
}

typedef struct layout {
    optics_text_line lines[16];
    optics_text_line_run runs[64];
    optics_text_paragraph para;
    optics_gfx_result result;
} layout;

static void lay_out(optics_text_ctx *t, layout *l, const char *text, const optics_text_span *spans,
                    uint32_t span_count, float max_width, optics_text_align align) {
    *l = (layout){};
    l->result = optics_text_paragraph_layout(t,
                                             &(optics_text_paragraph_layout_opts){
                                                 .paragraph = {.utf8 = text,
                                                               .len = strlen(text),
                                                               .style = &BASE,
                                                               .max_width = max_width,
                                                               .align = align,
                                                               .spans = spans,
                                                               .span_count = span_count},
                                                 .lines = l->lines,
                                                 .line_capacity = 16,
                                                 .runs = l->runs,
                                                 .run_capacity = 64,
                                             },
                                             &l->para);
}

/* Every line's runs partition exactly its byte range. */
static bool runs_cover_lines(const layout *l) {
    for (uint32_t i = 0; i < l->para.line_count; i++) {
        const optics_text_line *L = &l->lines[i];
        size_t covered = 0;
        for (uint32_t r = 0; r < L->run_count; r++) {
            const optics_text_line_run *R = &l->runs[L->first_run + r];
            if (R->byte_start < L->byte_start || R->byte_end > L->byte_end)
                return false;
            covered += R->byte_end - R->byte_start;
        }
        if (covered != L->byte_end - L->byte_start)
            return false;
    }
    return true;
}

static void test_spans_split_runs_and_inherit(optics_text_ctx *t) {
    /* "plain " + bold "bold": two runs at measured offsets; the bold span
     * inherits the size and the line matches its plain twin's box. */
    const char *text = "plain bold";
    const optics_text_style bold = {.size_px = 10.0f, .weight = 700.0f};
    const optics_text_span spans[] = {{.byte_end = 6},
                                      {.byte_end = 10, .style = {.weight = 700.0f}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_OK);
    OT_EXPECT(l.para.line_count == 1 && l.lines[0].run_count == 2);
    OT_EXPECT(l.para.spans == spans && l.para.span_count == 2);
    const optics_text_line_run *r = &l.runs[l.lines[0].first_run];
    OT_EXPECT(r[0].span == 0 && r[0].byte_start == 0 && r[0].byte_end == 6 && r[0].x == 0.0f);
    OT_EXPECT(r[1].span == 1 && r[1].byte_start == 6 && r[1].byte_end == 10);
    OT_EXPECT(near(r[1].x, width_of(t, text, 6, &BASE)));
    OT_EXPECT(
        near(l.lines[0].width, width_of(t, text, 6, &BASE) + width_of(t, text + 6, 4, &bold)));
    OT_EXPECT(r[0].y == 0.0f && r[1].y == 0.0f);

    layout plain;
    lay_out(t, &plain, text, nullptr, 0, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(plain.lines[0].run_count == 0); /* plain text stays one stretch */
    OT_EXPECT(near(l.lines[0].height, plain.lines[0].height));
    OT_EXPECT(near(l.lines[0].baseline, plain.lines[0].baseline));
}

static void test_mixed_sizes_share_a_baseline(optics_text_ctx *t) {
    const char *text = "small BIG";
    const optics_text_span spans[] = {{.byte_end = 6},
                                      {.byte_end = 9, .style = {.size_px = 20.0f}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_OK);

    layout big;
    const optics_text_style s20 = {.size_px = 20.0f, .weight = 400.0f};
    big.result = optics_text_paragraph_layout(
        t,
        &(optics_text_paragraph_layout_opts){.paragraph = {.utf8 = "BIG", .len = 3, .style = &s20},
                                             .lines = big.lines,
                                             .line_capacity = 16},
        &big.para);
    /* The line box is the tallest span's, and both runs sit on its baseline:
     * the small run is pushed down by the difference in ascent. */
    OT_EXPECT(near(l.lines[0].height, big.lines[0].height));
    OT_EXPECT(near(l.lines[0].baseline, big.lines[0].baseline));
    const optics_text_line_run *r = &l.runs[l.lines[0].first_run];
    OT_EXPECT(r[1].y == 0.0f);
    OT_EXPECT(r[0].y > 0.0f);
}

static void test_wrapping_crosses_spans(optics_text_ctx *t) {
    const char *text = "one two three four five six";
    const optics_text_span spans[] = {
        {.byte_end = 8}, {.byte_end = 19, .style = {.weight = 700.0f}}, {.byte_end = 27}};
    const float width = width_of(t, "one two three", 13, &BASE);
    layout l;
    lay_out(t, &l, text, spans, 3, width, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_OK);
    OT_EXPECT(l.para.line_count >= 2);
    OT_EXPECT(runs_cover_lines(&l));
    for (uint32_t i = 0; i < l.para.line_count; i++)
        OT_EXPECT(l.lines[i].width <= width + 0.05f);
}

static void test_rtl_runs_are_in_visual_order(optics_text_ctx *t) {
    /* Hebrew split over two spans: the logically first run is drawn to the
     * right of the second (UBA L2), and x still increases along the list. */
    const char *text = "\xd7\x90\xd7\x91\xd7\x92 \xd7\x93\xd7\x94"; /* "אבג דה" */
    const size_t len = strlen(text);
    const optics_text_span spans[] = {{.byte_end = 6},
                                      {.byte_end = len, .style = {.weight = 700.0f}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_OK);
    OT_EXPECT(l.lines[0].run_count == 2);
    const optics_text_line_run *r = &l.runs[l.lines[0].first_run];
    OT_EXPECT(r[0].byte_start == 6);
    OT_EXPECT(r[1].byte_start == 0);
    OT_EXPECT(r[0].x < r[1].x);
    OT_EXPECT(runs_cover_lines(&l));
}

static void test_justified_spanned_lines_fill_the_width(optics_text_ctx *t) {
    const char *text = "aa bb cc dd ee ff gg hh";
    const optics_text_span spans[] = {{.byte_end = 9, .style = {.weight = 700.0f}},
                                      {.byte_end = 23}};
    const float width = width_of(t, "aa bb cc dd ee", 14, &BASE) + 3.0f;
    layout l;
    lay_out(t, &l, text, spans, 2, width, OPTICS_TEXT_ALIGN_JUSTIFY);
    OT_EXPECT(l.result == OPTICS_GFX_OK);
    OT_EXPECT(l.para.line_count >= 2);
    OT_EXPECT(near(l.lines[0].width, width));
    const optics_text_line *L = &l.lines[0];
    const optics_text_line_run *last = &l.runs[L->first_run + L->run_count - 1];
    const optics_text_style *st =
        last->span == 0 ? &(optics_text_style){.size_px = 10.0f, .weight = 700.0f} : &BASE;
    OT_EXPECT(
        near(last->x + width_of(t, text + last->byte_start, last->byte_end - last->byte_start, st),
             width));
    OT_EXPECT(runs_cover_lines(&l));
}

static void test_caret_measures_each_run_in_its_style(optics_text_ctx *t) {
    const char *text = "ab CD";
    const optics_text_span spans[] = {{.byte_end = 3},
                                      {.byte_end = 5, .style = {.size_px = 20.0f}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    const optics_text_style s20 = {.size_px = 20.0f, .weight = 400.0f};
    const float x_end = optics_text_paragraph_x_for_byte(
        t, &(optics_text_paragraph_x_for_byte_opts){
               .utf8 = text, .len = 5, .paragraph = &l.para, .line = 0, .byte = 5});
    OT_EXPECT(near(x_end, width_of(t, text, 3, &BASE) + width_of(t, "CD", 2, &s20)));
    const size_t hit = optics_text_paragraph_byte_at(
        t, &(optics_text_paragraph_byte_at_opts){
               .utf8 = text, .len = 5, .paragraph = &l.para, .line = 0, .local_x = x_end - 1.0f});
    OT_EXPECT(hit == 4 || hit == 5);
}

static float first_line_x(optics_text_ctx *t, const layout *l, const char *s, size_t byte) {
    return optics_text_paragraph_x_for_byte(
        t, &(optics_text_paragraph_x_for_byte_opts){
               .utf8 = s, .len = strlen(s), .paragraph = &l->para, .byte = byte});
}

static size_t first_line_hit(optics_text_ctx *t, const layout *l, const char *s, float x) {
    return optics_text_paragraph_byte_at(
        t, &(optics_text_paragraph_byte_at_opts){
               .utf8 = s, .len = strlen(s), .paragraph = &l->para, .local_x = x});
}

static void test_script_spacing_across_runs(optics_text_ctx *t, float gap_em) {
    static const char text[] = "a\xE9\xA2\x98"; /* a题 */
    const optics_text_span spans[] = {{.byte_end = 1}, {.byte_end = 4, .style = {.color = 1}}};
    const float latin = width_of(t, text, 1, &BASE);
    const float han = width_of(t, text + 1, 3, &BASE);
    const float gap = gap_em * BASE.size_px;
    const float total = latin + gap + han;
    const float stop = latin + gap * 0.5f;
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_REQUIRE(l.result == OPTICS_GFX_OK && l.para.run_count == 2);
    OT_EXPECT(near(l.para.width, total));
    OT_EXPECT(near(l.runs[1].x, latin + gap));
    OT_EXPECT(near(first_line_x(t, &l, text, 1), stop));
    OT_EXPECT(first_line_hit(t, &l, text, stop) == 1);
    OT_EXPECT(first_line_hit(t, &l, text, stop * 0.5f - 0.05f) == 0);
    OT_EXPECT(first_line_hit(t, &l, text, stop * 0.5f + 0.05f) == 1);
    OT_EXPECT(first_line_hit(t, &l, text, (stop + total) * 0.5f - 0.05f) == 1);
    OT_EXPECT(first_line_hit(t, &l, text, (stop + total) * 0.5f + 0.05f) == 4);

    /* Count the gap during fit, then drop it when the boundary wraps. */
    lay_out(t, &l, text, spans, 2, total - gap * 0.5f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.para.line_count == 2);
    OT_EXPECT(near(l.lines[0].width, latin));
    OT_EXPECT(near(l.lines[1].width, han));
    OT_EXPECT(near(l.runs[1].x, 0.0f));

    static const char spaced[] = "a \xE9\xA2\x98";
    const optics_text_span separated[] = {{.byte_end = 2}, {.byte_end = 5}};
    lay_out(t, &l, spaced, separated, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(near(l.runs[1].x, width_of(t, spaced, 2, &BASE)));
    OT_EXPECT(near(first_line_x(t, &l, spaced, 2), l.runs[1].x));

    /* Justification positions ink at the full gap, not the caret stop. */
    static const char multi[] = "a\xE9\xA2\x98\nz";
    const optics_text_span styled[] = {{.byte_end = 1}, {.byte_end = 6}};
    const float justified = total + 4.0f * han;
    for (uint32_t n = 0; n <= 2; n += 2) {
        lay_out(t, &l, multi, n ? styled : nullptr, n, justified, OPTICS_TEXT_ALIGN_JUSTIFY);
        OT_REQUIRE(l.result == OPTICS_GFX_OK && l.lines[0].run_count == 2);
        OT_EXPECT(near(l.runs[1].x + han, justified));
        const float x = first_line_x(t, &l, multi, 1);
        OT_EXPECT(near(x, (latin + l.runs[1].x) * 0.5f));
        OT_EXPECT(first_line_hit(t, &l, multi, x) == 1);
        OT_EXPECT(first_line_hit(t, &l, multi, (x + justified) * 0.5f + 0.05f) == 4);
    }
}

static const optics_text_spacing_policy TRACKED = {
    .cjk_tracking_em = 0.02f, .latin_tracking_em = 0.01f, .interscript_gap_em = 0.16f};

static void test_tracking_across_spans(optics_text_ctx *t, const char *text, size_t split,
                                       float em) {
    const optics_text_span spans[] = {{.byte_end = split},
                                      {.byte_end = strlen(text), .style = {.color = 1}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_REQUIRE(l.result == OPTICS_GFX_OK && l.para.run_count == 2);
    const float natural = l.para.width;
    const float pen = l.runs[1].x;
    const float gap = BASE.size_px * em;
    optics_text_stats before = {}, changed = {}, warm = {};
    optics_text_get_stats(t, &before);
    optics_text_set_spacing_policy(t, &TRACKED);
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    optics_text_get_stats(t, &changed);
    OT_EXPECT(changed.paragraph_misses == before.paragraph_misses + 1);
    OT_EXPECT(near(l.para.width, natural + gap));
    OT_EXPECT(near(l.runs[1].x, pen + gap));
    OT_EXPECT(near(first_line_x(t, &l, text, split), pen + gap * 0.5f));
    OT_EXPECT(first_line_hit(t, &l, text, pen + gap * 0.5f) == split);

    /* Reapplying the same policy or rejecting an invalid one must leave
     * cached geometry reachable. */
    optics_text_set_spacing_policy(t, &TRACKED);
    optics_text_set_spacing_policy(t, &(optics_text_spacing_policy){.interscript_gap_em = -1.0f});
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    optics_text_get_stats(t, &warm);
    OT_EXPECT(warm.paragraph_hits == changed.paragraph_hits + 1);
    OT_EXPECT(near(l.para.width, natural + gap));
    lay_out(t, &l, text, spans, 2, natural + gap * 0.5f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.para.line_count == 2);
    OT_EXPECT(near(l.runs[1].x, 0.0f));
    optics_text_set_spacing_policy(t, nullptr);
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(near(l.para.width, natural));
}

static void test_mono_spans_keep_their_spacing(optics_text_ctx *t) {
    /* An explicit mono span overrides a proportional paragraph family,
     * including the boundary between independently styled code runs. */
    const optics_text_span spans[] = {
        {.byte_end = 1, .style = {.family = OPTICS_TEXT_FAMILY_MONO}},
        {.byte_end = 2, .style = {.family = OPTICS_TEXT_FAMILY_MONO}},
        {.byte_end = 5, .style = {.family = OPTICS_TEXT_FAMILY_MONO}},
    };
    const char *text = "ab题";
    layout natural, tracked;
    lay_out(t, &natural, text, spans, 3, 0.0f, OPTICS_TEXT_ALIGN_START);
    const float stop = first_line_x(t, &natural, text, 2);
    optics_text_set_spacing_policy(t, &TRACKED);
    lay_out(t, &tracked, text, spans, 3, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_REQUIRE(natural.para.run_count == 3 && tracked.para.run_count == 3);
    OT_EXPECT(near(natural.para.width, tracked.para.width));
    OT_EXPECT(near(natural.runs[1].x, tracked.runs[1].x));
    OT_EXPECT(near(natural.runs[2].x, tracked.runs[2].x));
    OT_EXPECT(near(first_line_x(t, &tracked, text, 2), stop));
    optics_text_set_spacing_policy(t, nullptr);
}

static void test_cache_keys_layout_not_paint(optics_text_ctx *t) {
    const char *text = "cache me";
    optics_text_span spans[] = {{.byte_end = 6}, {.byte_end = 8, .style = {.color = 0xFF0000FFu}}};
    layout l;
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    optics_text_stats before = {};
    optics_text_get_stats(t, &before);
    spans[1].style.color = 0xFF00FF00u; /* paint only: same layout */
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    optics_text_stats after = {};
    optics_text_get_stats(t, &after);
    OT_EXPECT(after.paragraph_hits == before.paragraph_hits + 1);
    spans[1].style.weight = 700.0f; /* layout-relevant: a new entry */
    lay_out(t, &l, text, spans, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    optics_text_get_stats(t, &before);
    OT_EXPECT(before.paragraph_misses == after.paragraph_misses + 1);
}

static void test_invalid_spans_are_rejected(optics_text_ctx *t) {
    layout l;
    const optics_text_span short_spans[] = {{.byte_end = 2}};
    lay_out(t, &l, "abcd", short_spans, 1, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    const optics_text_span backwards[] = {{.byte_end = 3}, {.byte_end = 2}, {.byte_end = 4}};
    lay_out(t, &l, "abcd", backwards, 3, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    const optics_text_span mid_codepoint[] = {{.byte_end = 1}, {.byte_end = 2}};
    lay_out(t, &l, "\xd7\x90", mid_codepoint, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    lay_out(t, &l, "abcd", nullptr, 2, 0.0f, OPTICS_TEXT_ALIGN_START);
    OT_EXPECT(l.result == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
}

static void test_line_gap_adds_leading(optics_text_ctx *t) {
    layout a;
    lay_out(t, &a, "x\ny", nullptr, 0, 0.0f, OPTICS_TEXT_ALIGN_START);
    layout b = {};
    b.result = optics_text_paragraph_layout(
        t,
        &(optics_text_paragraph_layout_opts){
            .paragraph = {.utf8 = "x\ny", .len = 3, .style = &BASE, .line_gap = 4.0f},
            .lines = b.lines,
            .line_capacity = 16},
        &b.para);
    OT_EXPECT(near(b.lines[0].height, a.lines[0].height + 4.0f));
    OT_EXPECT(near(b.lines[0].baseline, a.lines[0].baseline + 2.0f));
    OT_EXPECT(near(b.lines[1].y, b.lines[0].height));
}

int main(void) {
    optics_text_ctx *t = nullptr;
    OT_EXPECT(optics_text_create(&(optics_text_desc){}, &t) == OPTICS_GFX_OK);
    test_spans_split_runs_and_inherit(t);
    test_mixed_sizes_share_a_baseline(t);
    test_wrapping_crosses_spans(t);
    test_rtl_runs_are_in_visual_order(t);
    test_justified_spanned_lines_fill_the_width(t);
    test_caret_measures_each_run_in_its_style(t);
    test_script_spacing_across_runs(t, 0.25f);
    optics_text_set_spacing_policy(t, &TRACKED);
    test_script_spacing_across_runs(t, TRACKED.interscript_gap_em);
    optics_text_set_spacing_policy(t, nullptr);
    test_tracking_across_spans(t, "题库", 3, TRACKED.cjk_tracking_em);
    test_tracking_across_spans(t, "ab", 1, TRACKED.latin_tracking_em);
    test_mono_spans_keep_their_spacing(t);
    test_cache_keys_layout_not_paint(t);
    test_invalid_spans_are_rejected(t);
    test_line_gap_adds_leading(t);
    optics_text_release(t);
    return OT_REPORT();
}
