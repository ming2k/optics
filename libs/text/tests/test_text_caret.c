/*
 * text_caret — deterministic caret, selection and visual-movement geometry.
 *
 * The fuzz lane calls these functions with arbitrary bytes; this lane pins the
 * invariants that fuzzing cannot express:
 *
 *   - LTR caret x is non-decreasing across byte boundaries and ends at the
 *     measured width;
 *   - byte_for_x is monotonic and clamps to [0, len];
 *   - visual_move steps exactly one cluster in each direction and stops at
 *     the edges;
 *   - a multi-byte UTF-8 cluster is one caret step, not one per byte;
 *   - automatic script spacing is shared equally by the neighbouring
 *     selection cells and contributes to every following hit target;
 *   - a pure RTL run places the logical start at the right edge and the
 *     logical end at the left edge;
 *   - mixed-direction text keeps every caret/selection span inside the
 *     measured run.
 *
 * The font stack is a real boundary. A host without a shaping backend (or
 * without any Latin face) skips explicitly instead of passing vacuously.
 */

#include "optics_test.h"

#include <optics/gfx/canvas_cpu.h>
#include <optics/text.h>

#include <math.h>
#include <string.h>

static const optics_text_style STYLE = {
    .size_px = 32.0f,
    .weight = 400.0f,
    .color = 0xFFFFFFFFu,
    .family = OPTICS_TEXT_FAMILY_SANS,
};

static optics_text_metrics measure(optics_text_ctx *t, const char *s, size_t len,
                                   const optics_text_style *style) {
    return optics_text_measure(t,
                               &(optics_text_measure_opts){.utf8 = s, .len = len, .style = style});
}

static float caret_x(optics_text_ctx *t, const char *s, size_t len, size_t byte,
                     const optics_text_style *style) {
    return optics_text_x_for_byte(
        t, &(optics_text_x_for_byte_opts){.utf8 = s, .len = len, .byte = byte, .style = style});
}

static size_t caret_byte(optics_text_ctx *t, const char *s, size_t len, float x,
                         const optics_text_style *style) {
    return optics_text_byte_for_x(
        t, &(optics_text_byte_for_x_opts){.utf8 = s, .len = len, .local_x = x, .style = style});
}

static int selection(optics_text_ctx *t, const char *s, size_t len, size_t lo, size_t hi,
                     const optics_text_style *style, optics_text_xrange *out, int max) {
    return optics_text_selection_rects(
        t, &(optics_text_selection_rects_opts){
               .utf8 = s, .len = len, .lo = lo, .hi = hi, .style = style, .out = out, .max = max});
}

static size_t visual_move(optics_text_ctx *t, const char *s, size_t len, size_t byte, bool forward,
                          const optics_text_style *style) {
    return optics_text_visual_move(t, &(optics_text_visual_move_opts){
                                          .utf8 = s,
                                          .len = len,
                                          .byte = byte,
                                          .forward = forward,
                                          .style = style,
                                      });
}

static bool span_inside(optics_text_xrange r, float width) {
    return r.x0 >= -0.5f && r.x1 >= r.x0 && r.x1 <= width + 0.5f;
}

/* The separate measurements give the pen position on either side of a
 * script boundary independently of the caret implementation. */
static void check_boundary(optics_text_ctx *t, const char *s, size_t split, float gap,
                           const optics_text_style *style) {
    const size_t len = strlen(s);
    const float left = measure(t, s, split, style).width;
    const float right = measure(t, s + split, len - split, style).width;
    const float width = measure(t, s, len, style).width;
    const float stop = left + gap * 0.5f;
    OT_EXPECT_NEAR(width, left + gap + right, 0.01f);
    OT_EXPECT_NEAR(caret_x(t, s, len, split, style), stop, 0.01f);
    OT_EXPECT(caret_byte(t, s, len, stop, style) == split);

    optics_text_xrange a = {}, b = {};
    OT_REQUIRE(selection(t, s, len, 0, split, style, &a, 1) == 1);
    OT_REQUIRE(selection(t, s, len, split, len, style, &b, 1) == 1);
    OT_EXPECT_NEAR(a.x0, 0.0f, 0.01f);
    OT_EXPECT_NEAR(a.x1, stop, 0.01f);
    OT_EXPECT_NEAR(b.x0, stop, 0.01f);
    OT_EXPECT_NEAR(b.x1, width, 0.01f);
}

static void check_mixed_spacing(optics_text_ctx *t) {
    optics_text_style style = STYLE;
    style.size_px = 17.0f;
    const float gap = style.size_px * 0.25f;
    static const char HAN[] = "\xE9\xA2\x98"; /* 题 */
    if (measure(t, HAN, strlen(HAN), &style).width <= 0.0f)
        return;
    check_boundary(t, "sfa\xE9\xA2\x98", 3, gap, &style);
    check_boundary(t, "\xE9\xA2\x98sfa", 3, gap, &style);

    /* A typed space has two reachable edges and suppresses autospace. */
    static const char SPACED[] = "sfa \xE9\xA2\x98";
    check_boundary(t, SPACED, 4, 0.0f, &style);
    OT_EXPECT(visual_move(t, SPACED, strlen(SPACED), 3, true, &style) == 4);
    OT_EXPECT(visual_move(t, SPACED, strlen(SPACED), 4, false, &style) == 3);

    /* Dropping the gaps while summing advances leads to accumulating hit
     * errors. Check both sides of each nearest-stop threshold as well. */
    static const char PAIR[] = "a\xE9\xA2\x98";
    char line[12 * (sizeof PAIR - 1)];
    const size_t len = sizeof line;
    for (size_t i = 0; i < len; i += sizeof PAIR - 1)
        memcpy(line + i, PAIR, sizeof PAIR - 1);
    float x = 0.0f;
    for (size_t i = 0; i < len;) {
        const size_t next = i + (line[i] == 'a' ? 1 : strlen(HAN));
        const float nx = caret_x(t, line, len, next, &style);
        const float mid = 0.5f * (x + nx);
        OT_EXPECT(nx > x);
        OT_EXPECT(caret_byte(t, line, len, nx, &style) == next);
        OT_EXPECT(caret_byte(t, line, len, mid - 0.1f, &style) == i);
        OT_EXPECT(caret_byte(t, line, len, mid + 0.1f, &style) == next);
        OT_EXPECT(visual_move(t, line, len, i, true, &style) == next);
        OT_EXPECT(visual_move(t, line, len, next, false, &style) == i);
        x = nx;
        i = next;
    }
    OT_EXPECT_NEAR(x, measure(t, line, len, &style).width, 0.01f);

    /* A compressed opening bracket can have a negative glyph origin.
     * Only its ink may overhang the first insertion point. */
    static const char BRACKETS[] = "\xEF\xBC\x88\xE9\xA2\x98\xEF\xBC\x89"; /* （题） */
    const size_t n = strlen(BRACKETS);
    const float width = measure(t, BRACKETS, n, &style).width;
    OT_EXPECT_NEAR(caret_x(t, BRACKETS, n, 0, &style), 0.0f, 0.01f);
    OT_EXPECT_NEAR(caret_x(t, BRACKETS, n, n, &style), width, 0.01f);
    optics_text_xrange all = {};
    OT_REQUIRE(selection(t, BRACKETS, n, 0, n, &style, &all, 1) == 1);
    OT_EXPECT_NEAR(all.x0, 0.0f, 0.01f);
    OT_EXPECT_NEAR(all.x1, width, 0.01f);
}

static float spacing(optics_text_ctx *t, const char *s, size_t byte, const optics_text_style *st) {
    return optics_text_spacing(t, &(optics_text_spacing_opts){.utf8 = s,
                                                              .len = strlen(s),
                                                              .byte = byte,
                                                              .size_px = st->size_px,
                                                              .left_family = st->family,
                                                              .right_family = st->family});
}

static const optics_text_spacing_policy TRACKED = {
    .cjk_tracking_em = 0.02f, .latin_tracking_em = 0.01f, .interscript_gap_em = 0.16f};

static void check_latin_tracking(optics_text_ctx *t) {
    /* The untracked shape is the reference, including any kerning. Fonts
     * can shape "office" with or without ligatures. Preserve their cluster
     * boundaries and add tracking only between distinct letter cells. */
    static const char word[] = "office";
    const optics_text_caret_cells_opts cells = {.utf8 = word, .len = strlen(word), .style = &STYLE};
    const size_t n = optics_text_caret_cells(t, &cells);
    OT_REQUIRE(n > 0);
    const float width = measure(t, word, strlen(word), &STYLE).width;
    const float kerned = measure(t, "AV", 2, &STYLE).width;
    const float stop = caret_x(t, "AV", 2, 1, &STYLE);
    const float gap = STYLE.size_px * TRACKED.latin_tracking_em;
    static const char marked[] = "e\xCC\x81"
                                 "b";
    static const char punct[] = "a-b.c d";
    const float accent = measure(t, marked, strlen(marked), &STYLE).width;
    const float separated = measure(t, punct, strlen(punct), &STYLE).width;
    optics_text_style mono = STYLE;
    mono.family = OPTICS_TEXT_FAMILY_MONO;
    const float fixed = measure(t, word, strlen(word), &mono).width;

    optics_text_set_spacing_policy(t, &TRACKED);
    OT_EXPECT(optics_text_caret_cells(t, &cells) == n);
    OT_EXPECT_NEAR(measure(t, word, strlen(word), &STYLE).width, width + (float)(n - 1) * gap,
                   0.001f);
    OT_EXPECT_NEAR(measure(t, "AV", 2, &STYLE).width, kerned + gap, 0.001f);
    const float midpoint = stop + gap * 0.5f;
    OT_EXPECT_NEAR(caret_x(t, "AV", 2, 1, &STYLE), midpoint, 0.001f);
    OT_EXPECT(caret_byte(t, "AV", 2, midpoint, &STYLE) == 1);
    optics_text_xrange left = {}, right = {};
    OT_REQUIRE(selection(t, "AV", 2, 0, 1, &STYLE, &left, 1) == 1);
    OT_REQUIRE(selection(t, "AV", 2, 1, 2, &STYLE, &right, 1) == 1);
    OT_EXPECT_NEAR(left.x1, midpoint, 0.001f);
    OT_EXPECT_NEAR(right.x0, midpoint, 0.001f);
    OT_EXPECT_NEAR(measure(t, marked, strlen(marked), &STYLE).width, accent + gap, 0.001f);
    OT_EXPECT_NEAR(spacing(t, marked, 1, &STYLE), 0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(t, marked, 3, &STYLE), gap, 0.001f);
    OT_EXPECT_NEAR(spacing(t,
                           "\xC3\xA9"
                           "b",
                           2, &STYLE),
                   gap, 0.001f);
    OT_EXPECT_NEAR(measure(t, punct, strlen(punct), &STYLE).width, separated, 0.001f);
    OT_EXPECT_NEAR(measure(t, word, strlen(word), &mono).width, fixed, 0.001f);
    OT_EXPECT_NEAR(spacing(t, word, 1, &mono), 0.0f, 0.001f);
    optics_text_set_spacing_policy(t, nullptr);
    OT_EXPECT_NEAR(measure(t, word, strlen(word), &STYLE).width, width, 0.001f);
}

static void check_tracking(optics_text_ctx *text) {
    static const char PAIR[] = "题库";
    static const char PUNCT[] = "题。库";
    const float plain = measure(text, PAIR, strlen(PAIR), &STYLE).width;
    if (plain <= 0.0f)
        return;
    optics_text_style mono = STYLE;
    mono.family = OPTICS_TEXT_FAMILY_MONO;
    const float fixed = measure(text, PAIR, strlen(PAIR), &mono).width;
    const float punct = measure(text, PUNCT, strlen(PUNCT), &STYLE).width;
    const float tracking = TRACKED.cjk_tracking_em * STYLE.size_px;
    const float mixed = TRACKED.interscript_gap_em * STYLE.size_px;
    OT_EXPECT_NEAR(spacing(text, PAIR, 3, &STYLE), 0.0f, 0.001f);
    optics_text_set_spacing_policy(text, &TRACKED);
    /* Reject each invalid policy as a whole, including its valid fields. */
    const optics_text_spacing_policy invalid[] = {
        {.cjk_tracking_em = -0.1f}, {.latin_tracking_em = 1.1f}, {.interscript_gap_em = NAN}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        optics_text_set_spacing_policy(text, &invalid[i]);
        OT_EXPECT_NEAR(spacing(text, PAIR, 3, &STYLE), tracking, 0.001f);
        OT_EXPECT_NEAR(spacing(text, "ab", 1, &STYLE), TRACKED.latin_tracking_em * STYLE.size_px,
                       0.001f);
        OT_EXPECT_NEAR(spacing(text, "a题", 1, &STYLE), mixed, 0.001f);
    }
    OT_EXPECT_NEAR(spacing(text, PAIR, 3, &STYLE), tracking, 0.001f);
    OT_EXPECT_NEAR(measure(text, PAIR, strlen(PAIR), &STYLE).width, plain + tracking, 0.001f);
    check_boundary(text, PAIR, 3, tracking, &STYLE);
    check_boundary(text, "sfa题", 3, mixed, &STYLE);
    check_boundary(text, "题sfa", 3, mixed, &STYLE);
    check_boundary(text, "sfa 题", 4, 0.0f, &STYLE);
    check_boundary(text, "a题", 1, 0.25f * mono.size_px, &mono);
    OT_EXPECT_NEAR(spacing(text, "a题", 1, &mono), 0.25f * mono.size_px, 0.001f);
    OT_EXPECT_NEAR(measure(text, PAIR, strlen(PAIR), &mono).width, fixed, 0.001f);
    OT_EXPECT_NEAR(measure(text, PUNCT, strlen(PUNCT), &STYLE).width, punct, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "题。a", 6, &STYLE), mixed, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "。a", 3, &STYLE), mixed, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "（a", 3, &STYLE), 0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "题123库", 3, &STYLE), mixed, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "题123库", 6, &STYLE), mixed, 0.001f);
    OT_EXPECT_NEAR(spacing(text, "题123库", 4, &STYLE), 0.0f, 0.001f);
    check_boundary(text, "题1", 3, mixed, &STYLE);
    check_boundary(text, "1题", 1, mixed, &STYLE);
    OT_EXPECT_NEAR(spacing(text, "a\xE2\x80\x89题", 4, &STYLE), 0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(text,
                           "题\xE2\x80\xAF"
                           "a",
                           6, &STYLE),
                   0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(text, PAIR, 0, &STYLE), 0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(text, PAIR, 4, &STYLE), 0.0f, 0.001f);
    OT_EXPECT_NEAR(spacing(text, PAIR, strlen(PAIR), &STYLE), 0.0f, 0.001f);
    optics_text_set_spacing_policy(text, &(optics_text_spacing_policy){});
    check_boundary(text, "a题", 1, 0.0f, &STYLE);
    optics_text_set_spacing_policy(text, nullptr);
    check_boundary(text, "a题", 1, 0.25f * STYLE.size_px, &STYLE);
    OT_EXPECT_NEAR(measure(text, PAIR, strlen(PAIR), &STYLE).width, plain, 0.001f);
}

static void check_cells(optics_text_ctx *t, const char *s) {
    const size_t len = strlen(s);
    optics_text_caret_cells_opts opts = {.utf8 = s, .len = len, .style = &STYLE};
    size_t n = optics_text_caret_cells(t, &opts);
    optics_text_caret_cell cells[32] = {};
    OT_REQUIRE(n > 0 && n < 32);
    opts.out = cells;
    opts.max = n - 1;
    OT_EXPECT(optics_text_caret_cells(t, &opts) == n);
    OT_EXPECT(cells[n - 1].end == 0);
    opts.max = n;
    OT_EXPECT(optics_text_caret_cells(t, &opts) == n);
    size_t bytes = 0;
    float edge = 0.0f;
    for (size_t i = 0; i < n; i++) {
        const optics_text_caret_cell c = cells[i];
        OT_REQUIRE(c.byte < c.end && c.end <= len);
        bytes += c.end - c.byte;
        OT_EXPECT_NEAR(caret_x(t, s, len, c.byte, &STYLE), c.leading, 0.001f);
        if (c.end == len)
            OT_EXPECT_NEAR(caret_x(t, s, len, len, &STYLE), c.trailing, 0.001f);
        const bool rtl = c.leading > c.trailing;
        OT_EXPECT_NEAR(rtl ? c.trailing : c.leading, edge, 0.001f);
        edge = rtl ? c.leading : c.trailing;
    }
    OT_EXPECT(bytes == len);
    OT_EXPECT_NEAR(edge, measure(t, s, len, &STYLE).width, 0.001f);
}

static optics_text_ink_edges ink(optics_text_ctx *t, const char *s, size_t byte, float x) {
    return optics_text_caret_ink(
        t, &(optics_text_caret_ink_opts){
               .utf8 = s, .len = strlen(s), .byte = byte, .style = &STYLE, .x = x});
}

static void expect_atlas_unchanged(optics_text_ctx *t, const optics_text_stats *before) {
    optics_text_stats after = {};
    optics_text_get_stats(t, &after);
    OT_EXPECT(after.glyph_count == before->glyph_count);
    OT_EXPECT(after.glyph_hits == before->glyph_hits);
    OT_EXPECT(after.glyph_misses == before->glyph_misses);
    OT_EXPECT(after.glyph_evictions == before->glyph_evictions);
    OT_EXPECT(after.atlas_pages == before->atlas_pages);
    OT_EXPECT(after.atlas_clears == before->atlas_clears);
    OT_EXPECT(after.atlas_uploads == before->atlas_uploads);
    OT_EXPECT(!optics_text_has_pending_uploads(t));
}

static void check_ink(optics_text_ctx *t) {
    const float scale = optics_text_scale(t);
    const float origin = 8.375f;
    static const char text[] = "sfa题";
    const float axis = (origin + caret_x(t, text, strlen(text), 3, &STYLE)) * scale;
    /* Exercise a cold probe after a different size became active. */
    optics_text_style small = STYLE;
    small.size_px = 19.25f;
    (void)measure(t, text, strlen(text), &small);
    optics_text_stats before = {};
    optics_text_get_stats(t, &before);
    const optics_text_ink_edges cold = ink(t, text, 3, origin);
    OT_EXPECT(cold.has_left && cold.has_right);
    const optics_text_ink_edges space_l = ink(t, "a a", 1, origin);
    const optics_text_ink_edges space_r = ink(t, "a a", 2, origin);
    OT_EXPECT(space_l.has_left && !space_l.has_right);
    OT_EXPECT(!space_r.has_left && space_r.has_right);
    const optics_text_ink_edges interior = ink(t, text, 4, origin);
    OT_EXPECT(!interior.has_left && !interior.has_right);
    /* Straddle half a device pixel. Flooring both pens would lose this step. */
    const optics_text_ink_edges low = ink(t, "题", 0, 0.25f / scale);
    const optics_text_ink_edges high = ink(t, "题", 0, 0.75f / scale);
    OT_EXPECT(!low.has_left && low.has_right && high.has_right);
    OT_EXPECT_NEAR((high.right - low.right) * scale, 1.0f, 0.001f);
    const optics_text_ink_edges minus = ink(t, "题", 0, -0.5f / scale);
    const optics_text_ink_edges plus = ink(t, "题", 0, 0.5f / scale);
    OT_EXPECT(minus.has_right && plus.has_right);
    OT_EXPECT_NEAR((plus.right - minus.right) * scale, 1.0f, 0.001f);
    expect_atlas_unchanged(t, &before);

    /* Independent pixel oracle. Drawing uses fractional Latin phases and
     * an integer CJK origin. Check exclusive/inclusive edges against actual
     * nonzero coverage on both sides of the wide script gap. */
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .width = 320,
                                                           .height = 160,
                                                           .scale = scale},
                                 &canvas) == OPTICS_GFX_OK);
    optics_gfx_color clear = 0;
    OT_REQUIRE(optics_gfx_canvas_begin(
                   canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .clear_color = &clear}) == OPTICS_GFX_OK);
    optics_text_draw(t, &(optics_text_draw_opts){.canvas = canvas,
                                                 .x = origin,
                                                 .y = 8.0f,
                                                 .utf8 = text,
                                                 .len = strlen(text),
                                                 .style = &STYLE});
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    uint32_t w, h, stride;
    const uint8_t *mask = optics_gfx_canvas_cpu_coverage(canvas, &w, &h, &stride);
    OT_REQUIRE(mask != nullptr);
    uint32_t left = 0, right = w;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            if (!mask[(size_t)y * stride + x])
                continue;
            if ((float)x + 0.5f < axis) {
                if (x + 1 > left)
                    left = x + 1;
            } else if (x < right)
                right = x;
        }
    }
    OT_EXPECT(left > 0 && right < w);
    OT_EXPECT_NEAR(cold.left * scale, left, 0.001f);
    OT_EXPECT_NEAR(cold.right * scale, right, 0.001f);
    optics_gfx_canvas_release(canvas);

    optics_text_stats painted = {};
    optics_text_get_stats(t, &painted);
    OT_EXPECT(painted.glyph_count > before.glyph_count);
    const optics_text_ink_edges warm = ink(t, text, 3, origin);
    OT_EXPECT(warm.has_left && warm.has_right);
    OT_EXPECT_NEAR(warm.left, cold.left, 0.001f);
    OT_EXPECT_NEAR(warm.right, cold.right, 0.001f);
    expect_atlas_unchanged(t, &painted);
}

int main(void) {
    optics_text_ctx *text = nullptr;
    OT_REQUIRE(optics_text_create(&(optics_text_desc){.device = nullptr, .scale = 1.0f}, &text) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(text != nullptr);

    static const char LTR[] = "abc";
    optics_text_metrics ltr = measure(text, LTR, strlen(LTR), &STYLE);
    OT_SKIP_IF(ltr.width <= 0.0f, "no shaping backend or Latin face");

    float x0 = caret_x(text, LTR, strlen(LTR), 0, &STYLE);
    float x1 = caret_x(text, LTR, strlen(LTR), 1, &STYLE);
    float x2 = caret_x(text, LTR, strlen(LTR), 2, &STYLE);
    float x3 = caret_x(text, LTR, strlen(LTR), 3, &STYLE);
    OT_EXPECT_NEAR(x0, 0.0f, 0.01f);
    OT_EXPECT(x1 > x0);
    OT_EXPECT(x2 > x1);
    OT_EXPECT(x3 > x2);
    OT_EXPECT_NEAR(x3, ltr.width, 0.5f);

    /* Out-of-range bytes clamp to the trailing edge; never negative. */
    OT_EXPECT(caret_x(text, LTR, strlen(LTR), 99, &STYLE) >= x3 - 0.01f);

    /* byte_for_x is monotonic and clamps at both ends. */
    size_t previous = 0;
    for (int i = 0; i <= 32; i++) {
        float x = ltr.width * (float)i / 32.0f;
        size_t at = caret_byte(text, LTR, strlen(LTR), x, &STYLE);
        OT_EXPECT(at >= previous);
        OT_EXPECT(at <= strlen(LTR));
        previous = at;
    }
    OT_EXPECT(caret_byte(text, LTR, strlen(LTR), 0.0f, &STYLE) == 0);
    OT_EXPECT(caret_byte(text, LTR, strlen(LTR), ltr.width, &STYLE) == strlen(LTR));

    /* One cluster per step, and the edges are sticky. */
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 0, true, &STYLE) == 1);
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 1, false, &STYLE) == 0);
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 2, true, &STYLE) == 3);
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 3, false, &STYLE) == 2);
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 0, false, &STYLE) == 0);
    OT_EXPECT(visual_move(text, LTR, strlen(LTR), 3, true, &STYLE) == 3);

    /* A selection is a forward span inside the run; an empty range is none. */
    optics_text_xrange rects[8] = {};
    int n = selection(text, LTR, strlen(LTR), 0, 2, &STYLE, rects, 8);
    OT_EXPECT(n >= 1);
    for (int i = 0; i < n; i++)
        OT_EXPECT(span_inside(rects[i], ltr.width));
    OT_EXPECT(selection(text, LTR, strlen(LTR), 1, 1, &STYLE, rects, 8) == 0);
    OT_EXPECT(selection(text, LTR, strlen(LTR), 0, 3, &STYLE, rects, 0) == 0);

    /* The accent can share a cell with a committed base. Even the suffix
     * alone must produce the same mark for that indivisible cell. */
    static const char accent[] = "e\xCC\x81";
    optics_text_caret_cell first = {};
    const size_t cells = optics_text_caret_cells(
        text, &(optics_text_caret_cells_opts){
                  .utf8 = accent, .len = 3, .style = &STYLE, .out = &first, .max = 1});
    OT_REQUIRE(selection(text, accent, 3, 1, 3, &STYLE, rects, 8) == 1);
    if (cells == 1) {
        OT_EXPECT_NEAR(rects[0].x0, first.leading, 0.001f);
        OT_EXPECT_NEAR(rects[0].x1, first.trailing, 0.001f);
    }

    check_cells(text, "sfa题库ffi");
    check_cells(text, "ab\xD7\x90\xD7\x91\xD7\x92");
    check_cells(text, "e\xCC\x81");
    check_latin_tracking(text);
    check_tracking(text);
    check_mixed_spacing(text);
    optics_text_set_scale(text, 1.25f);
    check_mixed_spacing(text);
    optics_text_set_scale(text, 2.0f);
    check_mixed_spacing(text);
    check_ink(text);
    optics_text_set_scale(text, 1.0f);

    /* A two-byte cluster is one visual step. */
    static const char ACUTE[] = "\xC3\xA9"; /* U+00E9 é */
    optics_text_metrics acute = measure(text, ACUTE, strlen(ACUTE), &STYLE);
    if (acute.width > 0.0f) {
        float a0 = caret_x(text, ACUTE, strlen(ACUTE), 0, &STYLE);
        float a2 = caret_x(text, ACUTE, strlen(ACUTE), 2, &STYLE);
        OT_EXPECT(a2 > a0);
        OT_EXPECT_NEAR(a2, acute.width, 0.5f);
        OT_EXPECT(visual_move(text, ACUTE, strlen(ACUTE), 0, true, &STYLE) == 2);
        OT_EXPECT(visual_move(text, ACUTE, strlen(ACUTE), 2, false, &STYLE) == 0);
    }

    /* Pure RTL: logical start is the right edge, logical end the left edge. */
    static const char RTL[] = "\xD7\x90\xD7\x91\xD7\x92"; /* אבג */
    optics_text_metrics rtl = measure(text, RTL, strlen(RTL), &STYLE);
    if (rtl.width > 0.0f) {
        float start = caret_x(text, RTL, strlen(RTL), 0, &STYLE);
        float end = caret_x(text, RTL, strlen(RTL), strlen(RTL), &STYLE);
        OT_EXPECT(start > end);
        OT_EXPECT(start <= rtl.width + 0.5f);
        OT_EXPECT(end >= -0.5f);
        const optics_text_ink_edges first = ink(text, RTL, 0, 0);
        const optics_text_ink_edges last = ink(text, RTL, strlen(RTL), 0);
        OT_EXPECT(first.has_left && !first.has_right);
        OT_EXPECT(!last.has_left && last.has_right);
        OT_EXPECT(first.left > last.right);
        for (size_t i = 0; i <= strlen(RTL); i += 2) {
            const float x = caret_x(text, RTL, strlen(RTL), i, &STYLE);
            OT_EXPECT(caret_byte(text, RTL, strlen(RTL), x, &STYLE) == i);
        }

        n = selection(text, RTL, strlen(RTL), 0, strlen(RTL), &STYLE, rects, 8);
        OT_EXPECT(n >= 1);
        for (int i = 0; i < n; i++)
            OT_EXPECT(span_inside(rects[i], rtl.width));

        size_t moved = visual_move(text, RTL, strlen(RTL), 0, true, &STYLE);
        OT_EXPECT(moved <= strlen(RTL));
        moved = visual_move(text, RTL, strlen(RTL), strlen(RTL), false, &STYLE);
        OT_EXPECT(moved <= strlen(RTL));
    }

    /* Mixed LTR/RTL: every reported span stays inside the measured run and
     * movement never escapes the byte range. */
    static const char MIXED[] = "abc\xD7\x90\xD7\x91\xD7\x92";
    optics_text_metrics mixed = measure(text, MIXED, strlen(MIXED), &STYLE);
    if (mixed.width > 0.0f) {
        for (size_t b = 0; b <= strlen(MIXED); b++) {
            float x = caret_x(text, MIXED, strlen(MIXED), b, &STYLE);
            OT_EXPECT(x >= -0.5f && x <= mixed.width + 0.5f);
        }
        n = selection(text, MIXED, strlen(MIXED), 0, strlen(MIXED), &STYLE, rects, 8);
        OT_EXPECT(n >= 1);
        for (int i = 0; i < n; i++)
            OT_EXPECT(span_inside(rects[i], mixed.width));

        size_t start = 0;
        for (int step = 0; step < 32; step++) {
            size_t next = visual_move(text, MIXED, strlen(MIXED), start, true, &STYLE);
            OT_EXPECT(next <= strlen(MIXED));
            if (next == start)
                break;
            start = next;
        }
        OT_EXPECT(start <= strlen(MIXED));
    }

    optics_text_compact(text);
    optics_text_metrics after = measure(text, LTR, strlen(LTR), &STYLE);
    OT_EXPECT_NEAR(after.width, ltr.width, 0.001f);

    optics_text_release(text);
    return OT_REPORT();
}
