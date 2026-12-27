/* test_text_paragraph.c — paragraph layout contract (ADR-0186).
 *
 * A device-less context can still use proportional system fonts. Derive
 * wrap budgets from shaped text and pin only the requested line pitch.
 */

#include "optics_test.h"
#include <math.h>
#include <optics/text.h>
#include <stdio.h>
#include <string.h>

static bool near(float a, float b) {
    return fabsf(a - b) <= 0.05f;
}

static const optics_text_style STYLE_10 = {.size_px = 10.0f, .weight = 400.0f};

static optics_text_paragraph_layout_opts opts_for(const char *text, float max_width,
                                                  optics_text_line *lines, uint32_t cap) {
    return (optics_text_paragraph_layout_opts){
        .paragraph = {.utf8 = text,
                      .len = strlen(text),
                      .style = &STYLE_10,
                      .max_width = max_width,
                      .line_height = 14.0f,
                      .align = OPTICS_TEXT_ALIGN_START},
        .lines = lines,
        .line_capacity = cap,
    };
}

static float measure(const optics_text_ctx *t, const char *s) {
    return optics_text_measure(
               (optics_text_ctx *)t,
               &(optics_text_measure_opts){.utf8 = s, .len = strlen(s), .style = &STYLE_10})
        .width;
}

int main(void) {
    optics_text_ctx *t = nullptr;
    OT_EXPECT(optics_text_create(&(optics_text_desc){}, &t) == OPTICS_GFX_OK);
    OT_EXPECT(t != nullptr);

    optics_text_line lines[16] = {};
    optics_text_paragraph para = {};

    /* 1. Mandatory hard breaks, unconstrained width. */
    {
        optics_text_paragraph_layout_opts o = opts_for("aa\nbb\ncc", 0.0f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 3);
        OT_EXPECT(para.total_lines == 3);
        OT_EXPECT(!para.truncated);
        OT_EXPECT(lines[0].byte_start == 0 && lines[0].byte_end == 2);
        OT_EXPECT(lines[1].byte_start == 3 && lines[1].byte_end == 5);
        OT_EXPECT(lines[2].byte_start == 6 && lines[2].byte_end == 8);
        /* line_height is pinned to 14, so the pitch is exact; the baseline
         * lands inside the line box and the width matches the measurement. */
        OT_EXPECT(near(lines[1].y, 14.0f));
        OT_EXPECT(near(lines[2].y, 28.0f));
        OT_EXPECT(lines[0].baseline > 0.0f && lines[0].baseline < 14.0f);
        OT_EXPECT(near(lines[0].width, measure(t, "aa")));
        OT_EXPECT(near(para.height, 42.0f));
    }

    /* The cache owns full geometry. Each call supplies its own output storage
     * and paint, even when the first request had room for no lines. */
    {
        optics_text_style style = STYLE_10;
        style.color = 0xff102030u;
        optics_text_paragraph_layout_opts o = opts_for("paint\nonly", 0.0f, nullptr, 0);
        o.paragraph.style = &style;
        optics_text_paragraph cold = {};
        OT_REQUIRE(optics_text_paragraph_layout(t, &o, &cold) == OPTICS_GFX_OK);
        OT_EXPECT(cold.line_count == 0 && cold.total_lines == 2);
        OT_EXPECT(cold.style.color == style.color);

        optics_text_stats before = {}, after = {};
        optics_text_get_stats(t, &before);
        style.color = 0xff908070u;
        o.lines = lines;
        o.line_capacity = 1;
        optics_text_paragraph warm = {};
        OT_REQUIRE(optics_text_paragraph_layout(t, &o, &warm) == OPTICS_GFX_OK);
        optics_text_get_stats(t, &after);
        OT_EXPECT(after.paragraph_hits == before.paragraph_hits + 1);
        OT_EXPECT(warm.lines == lines && warm.line_count == 1 && warm.total_lines == 2);
        OT_EXPECT(warm.lines[0].byte_end == 5);
        OT_EXPECT(warm.width == cold.width && warm.height == cold.height);
        OT_EXPECT(warm.style.color == style.color);
    }

    /* 2. An empty hard line still occupies a line box. */
    {
        optics_text_paragraph_layout_opts o = opts_for("a\n\nb", 0.0f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 3);
        OT_EXPECT(lines[1].byte_start == lines[1].byte_end);
        OT_EXPECT(near(lines[1].width, 0.0f));
        OT_EXPECT(near(para.height, 42.0f));
    }

    /* 3. Soft wrapping on spaces. The budget is exactly one two-character
     * word, so "aaa" cannot fit but "aa" can — font-independent. */
    {
        const float budget = measure(t, "aa");
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa", budget, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 3);
        OT_EXPECT(lines[0].byte_start == 0 && lines[0].byte_end == 2);
        OT_EXPECT(lines[1].byte_start == 3 && lines[1].byte_end == 5);
        OT_EXPECT(lines[2].byte_start == 6 && lines[2].byte_end == 8);
        OT_EXPECT(near(lines[0].width, measure(t, "aa")));
        OT_EXPECT(near(para.width, measure(t, "aa")));
    }

    /* 4. Hard break when a single word cannot fit. */
    {
        /* Every pair has the same advance, even in proportional fonts. */
        const float pair = measure(t, "aa");
        const float triple = measure(t, "aaa");
        OT_REQUIRE(triple > pair);
        optics_text_paragraph_layout_opts o = opts_for("aaaaaa", (pair + triple) * 0.5f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 3);
        for (uint32_t i = 0; i < 3; ++i) {
            OT_EXPECT(lines[i].byte_start == 2 * i);
            OT_EXPECT(lines[i].byte_end == 2 * i + 2);
            OT_EXPECT(near(lines[i].width, pair));
        }
    }

    /* 5. Alignment offsets within max_width (font-independent expectations). */
    {
        const float w = measure(t, "aa");
        const float max_w = w + 8.0f;
        optics_text_paragraph_layout_opts o = opts_for("aa", max_w, lines, 16);
        o.paragraph.align = OPTICS_TEXT_ALIGN_CENTER;
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 1);
        OT_EXPECT(near(lines[0].x, (max_w - w) * 0.5f));
        o.paragraph.align = OPTICS_TEXT_ALIGN_END;
        optics_text_paragraph para2 = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para2) == OPTICS_GFX_OK);
        OT_EXPECT(near(lines[0].x, max_w - w));
    }

    /* 6. max_lines + ellipsis truncation. */
    {
        const float budget = measure(t, "aa");
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa aa", budget, lines, 16);
        o.paragraph.max_lines = 2;
        o.paragraph.overflow = OPTICS_TEXT_OVERFLOW_ELLIPSIS;
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.total_lines == 2);
        OT_EXPECT(para.truncated);
        OT_EXPECT(lines[1].ellipsized);
        OT_EXPECT(lines[1].width <= budget + 0.05f);
    }

    /* 7. CJK ideographs break between characters (UAX#14 ID ÷ ID). The
     * width budget is derived from measured widths so the case is
     * font-independent: two glyphs fit, three do not. */
    {
        const char *cjk = "\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xb8\x96\xe7\x95\x8c";
        const optics_text_style cst = {.size_px = 10.0f, .weight = 400.0f};
        const float w2 = optics_text_measure(
                             t, &(optics_text_measure_opts){.utf8 = cjk, .len = 6, .style = &cst})
                             .width;
        const float w3 = optics_text_measure(
                             t, &(optics_text_measure_opts){.utf8 = cjk, .len = 9, .style = &cst})
                             .width;
        optics_text_paragraph_layout_opts o = opts_for(cjk, (w2 + w3) * 0.5f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 2);
        OT_EXPECT(lines[0].byte_start == 0 && lines[0].byte_end == 6);
        OT_EXPECT(lines[1].byte_start == 6 && lines[1].byte_end == 12);
    }

    /* 8. Caller buffer smaller than the layout: counts, never overruns. */
    {
        optics_text_paragraph_layout_opts o = opts_for("aa\nbb\ncc", 0.0f, lines, 1);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 1);
        OT_EXPECT(para.total_lines == 3);
    }

    /* 9. Line-aware caret mapping. */
    {
        const float budget = measure(t, "aa");
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa", budget, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        const uint32_t li = 1; /* second "aa" at bytes 3..5 */
        OT_EXPECT(near(optics_text_paragraph_x_for_byte(t,
                                                        &(optics_text_paragraph_x_for_byte_opts){
                                                            .utf8 = "aa aa aa",
                                                            .len = 8,
                                                            .paragraph = &para,
                                                            .line = li,
                                                            .byte = 3,
                                                        }),
                       0.0f));
        OT_EXPECT(near(optics_text_paragraph_x_for_byte(t,
                                                        &(optics_text_paragraph_x_for_byte_opts){
                                                            .utf8 = "aa aa aa",
                                                            .len = 8,
                                                            .paragraph = &para,
                                                            .line = li,
                                                            .byte = 5,
                                                        }),
                       measure(t, "aa")));
        OT_EXPECT(optics_text_paragraph_byte_at(t, &(optics_text_paragraph_byte_at_opts){
                                                       .utf8 = "aa aa aa",
                                                       .len = 8,
                                                       .paragraph = &para,
                                                       .line = li,
                                                       .local_x = 0.0f,
                                                   }) == 3);
        OT_EXPECT(optics_text_paragraph_byte_at(t, &(optics_text_paragraph_byte_at_opts){
                                                       .utf8 = "aa aa aa",
                                                       .len = 8,
                                                       .paragraph = &para,
                                                       .line = li,
                                                       .local_x = 1000.0f,
                                                   }) == 5);
    }

    /* 10. The cache returns an identical layout on the second call. */
    {
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa", 12.0f, lines, 16);
        optics_text_paragraph a = {};
        optics_text_paragraph b = {};
        optics_text_line lines_b[16] = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &a) == OPTICS_GFX_OK);
        o.lines = lines_b;
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &b) == OPTICS_GFX_OK);
        OT_EXPECT(a.total_lines == b.total_lines);
        OT_EXPECT(near(a.width, b.width) && near(a.height, b.height));
        for (uint32_t i = 0; i < a.line_count; i++) {
            OT_EXPECT(lines[i].byte_start == lines_b[i].byte_start);
            OT_EXPECT(lines[i].byte_end == lines_b[i].byte_end);
            OT_EXPECT(near(lines[i].x, lines_b[i].x));
        }
    }

    /* 10b. Justification: per-gap runs, last line start-aligned. */
    {
        const float w2 = measure(t, "aa aa");
        const float w3 = measure(t, "aa aa aa");
        OT_REQUIRE(w3 > w2);
        const float max_w = (w2 + w3) * 0.5f;
        optics_text_line_run runs[16] = {};
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa", max_w, lines, 16);
        o.runs = runs;
        o.run_capacity = 16;
        o.paragraph.align = OPTICS_TEXT_ALIGN_JUSTIFY;
        optics_text_paragraph p = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &p) == OPTICS_GFX_OK);
        OT_EXPECT(p.total_lines == 2);
        OT_EXPECT(lines[0].byte_end == 5);
        OT_EXPECT(lines[0].run_count == 2);
        OT_EXPECT(p.total_runs == 2);
        OT_EXPECT(runs[0].byte_start == 0);
        OT_EXPECT(runs[0].x == 0.0f);
        /* The single gap absorbs the spare width. */
        OT_EXPECT(near(runs[1].x, measure(t, "aa ") + (max_w - w2)));
        OT_EXPECT(runs[1].byte_end == lines[0].byte_end);
        /* The last line is not justified. */
        OT_EXPECT(lines[p.line_count - 1].run_count == 0);
        /* A justified line fills the measure. */
        OT_EXPECT(near(lines[0].width, max_w));

        /* Caret queries follow the runs: the second word's first byte sits
         * after the widened gap, and a point there maps back to it. */
        const char *jt = o.paragraph.utf8;
        const size_t jl = o.paragraph.len;
        OT_EXPECT(near(optics_text_paragraph_x_for_byte(
                           t,
                           &(optics_text_paragraph_x_for_byte_opts){
                               .utf8 = jt, .len = jl, .paragraph = &p, .line = 0, .byte = 3}),
                       runs[1].x));
        OT_EXPECT(near(optics_text_paragraph_x_for_byte(
                           t,
                           &(optics_text_paragraph_x_for_byte_opts){
                               .utf8 = jt, .len = jl, .paragraph = &p, .line = 0, .byte = 1}),
                       measure(t, "a")));
        OT_EXPECT(optics_text_paragraph_byte_at(
                      t, &(optics_text_paragraph_byte_at_opts){.utf8 = jt,
                                                               .len = jl,
                                                               .paragraph = &p,
                                                               .line = 0,
                                                               .local_x = runs[1].x + 0.1f}) == 3);

        /* Run-count query without a buffer. */
        optics_text_line_run none[1] = {};
        o.runs = none;
        o.run_capacity = 0;
        optics_text_paragraph q = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &q) == OPTICS_GFX_OK);
        OT_EXPECT(q.run_count == 0);
        OT_EXPECT(q.total_runs == 2);
    }

    /* 10c. Justification never reorders RTL text: an RTL line stays
     * start-aligned (run_count == 0) rather than being stretched in logical
     * order, which would draw its runs left-to-right. */
    {
        const char *rtl = "\xd8\xa7 \xd8\xa7 \xd8\xa7"; /* alef SP alef SP alef */
        const float w2 = measure(t, "\xd8\xa7 \xd8\xa7");
        const float w3 = measure(t, rtl);
        optics_text_line_run runs[8] = {};
        optics_text_paragraph_layout_opts o = opts_for(rtl, (w2 + w3) * 0.5f, lines, 16);
        o.runs = runs;
        o.run_capacity = 8;
        o.paragraph.align = OPTICS_TEXT_ALIGN_JUSTIFY;
        optics_text_paragraph p = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &p) == OPTICS_GFX_OK);
        OT_EXPECT(p.line_count >= 2);
        OT_EXPECT(lines[0].run_count == 0);
        OT_EXPECT(p.total_runs == 0);
        OT_EXPECT(near(lines[0].width, w2));
    }

    /* 10e. Trailing spaces hang: a line whose text fits exactly breaks at
     * the space after it, even though text + space would overflow.
     * Font-independent: the budget is the measured width of the line. */
    {
        const optics_text_paragraph_layout_opts o =
            opts_for("aa aa aa", measure(t, "aa aa"), lines, 16);
        optics_text_paragraph p = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &p) == OPTICS_GFX_OK);
        OT_EXPECT(p.line_count == 2);
        OT_EXPECT(lines[0].byte_start == 0 && lines[0].byte_end == 5);
    }

    /* 10d. A truncated/ellipsized last line is never justified. */
    {
        const float budget = measure(t, "aa");
        optics_text_line_run runs[8] = {};
        optics_text_paragraph_layout_opts o = opts_for("aa aa aa aa", budget, lines, 16);
        o.runs = runs;
        o.run_capacity = 8;
        o.paragraph.align = OPTICS_TEXT_ALIGN_JUSTIFY;
        o.paragraph.max_lines = 2;
        o.paragraph.overflow = OPTICS_TEXT_OVERFLOW_ELLIPSIS;
        optics_text_paragraph p = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &p) == OPTICS_GFX_OK);
        OT_EXPECT(p.total_lines == 2);
        OT_EXPECT(p.truncated);
        OT_EXPECT(lines[1].ellipsized);
        OT_EXPECT(lines[1].run_count == 0);
    }

    /* 11. Argument contract. */
    OT_EXPECT(optics_text_paragraph_layout(nullptr, nullptr, nullptr) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    {
        optics_text_paragraph_layout_opts o = opts_for("x", 10.0f, nullptr, 4);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        o = opts_for("", 10.0f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count == 0);
    }

    /* 11b. The cache evicts cleanly: more distinct paragraphs than its
     * capacity must still lay out correctly, and the evicted one recomputes. */
    {
        optics_text_line l[4] = {};
        for (int i = 0; i < 200; i++) {
            char text[16];
            snprintf(text, sizeof text, "%0*d", 1 + (i % 7), i);
            optics_text_paragraph_layout_opts o = opts_for(text, 0.0f, l, 4);
            optics_text_paragraph parsed = {};
            OT_EXPECT(optics_text_paragraph_layout(t, &o, &parsed) == OPTICS_GFX_OK);
            OT_EXPECT(parsed.total_lines == 1);
        }
        optics_text_paragraph_layout_opts o = opts_for("42", 0.0f, l, 4);
        optics_text_paragraph again = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &again) == OPTICS_GFX_OK);
        OT_EXPECT(again.total_lines == 1);
    }

    /* 11c. Invariants over pseudo-random input: line ranges progress, boxes
     * advance by exactly one line pitch, runs stay inside their line and end
     * where the line does. */
    {
        uint32_t seed = 0x1234567u;
        char buf[96];
        optics_text_line l[128];
        optics_text_line_run runs[256];
        for (int iter = 0; iter < 300; iter++) {
            seed = seed * 1664525u + 1013904223u;
            const size_t len = (seed >> 8) % 60;
            for (size_t i = 0; i < len; i++) {
                seed = seed * 1664525u + 1013904223u;
                const uint32_t pick = (seed >> 16) % 10;
                buf[i] = pick == 0 ? '\n' : (pick < 3 ? ' ' : (char)('a' + (pick % 26)));
            }
            buf[len] = '\0';
            const float width = ((seed >> 5) % 4) == 0 ? 0.0f : 20.0f + (float)((seed >> 3) % 180);
            optics_text_paragraph_layout_opts o = opts_for(buf, width, l, 128);
            o.runs = runs;
            o.run_capacity = 256;
            optics_text_paragraph p = {};
            OT_EXPECT(optics_text_paragraph_layout(t, &o, &p) == OPTICS_GFX_OK);
            size_t prev_end = 0;
            for (uint32_t i = 0; i < p.line_count; i++) {
                OT_EXPECT(l[i].byte_start >= prev_end);
                OT_EXPECT(l[i].byte_start <= l[i].byte_end);
                OT_EXPECT(l[i].byte_end <= len);
                prev_end = l[i].byte_end;
                OT_EXPECT(near(l[i].y, (float)i * 14.0f));
                OT_EXPECT(l[i].height > 0.0f);
                float prev_x = -1.0f;
                for (uint32_t r = 0; r < l[i].run_count; r++) {
                    const optics_text_line_run *R = &p.runs[l[i].first_run + r];
                    OT_EXPECT(R->byte_start >= l[i].byte_start && R->byte_end <= l[i].byte_end);
                    OT_EXPECT(R->x >= prev_x);
                    prev_x = R->x;
                }
                if (l[i].run_count > 0) {
                    const optics_text_line_run *last = &p.runs[l[i].first_run + l[i].run_count - 1];
                    OT_EXPECT(last->byte_end == l[i].byte_end);
                }
            }
            OT_EXPECT(near(p.height, (float)p.line_count * 14.0f));
        }
    }

    /* 11d. Working-set stability. The cache's job is to hold one dense
     * frame's whole working set: a library table, a sidebar and an open queue
     * drawer issue a few hundred distinct layouts per frame. Laying the same
     * set out twice must be all hits on the second pass — a miss there means
     * a real frame re-shapes and re-allocates strings it already laid out on
     * the previous frame, which is both the most expensive text path in the
     * engine and a violation of the zero-allocation frame contract. */
    {
        enum { RUNS = 600 };
        optics_text_line ws_lines[4] = {};
        char text[32];
        optics_text_stats before = {};
        optics_text_stats after = {};
        for (int pass = 0; pass < 2; pass++) {
            optics_text_get_stats(t, &before);
            for (int i = 0; i < RUNS; i++) {
                snprintf(text, sizeof text, "Row %d — a library entry", i);
                optics_text_paragraph_layout_opts o = opts_for(text, 220.0f, ws_lines, 4);
                optics_text_paragraph parsed = {};
                OT_EXPECT(optics_text_paragraph_layout(t, &o, &parsed) == OPTICS_GFX_OK);
                OT_EXPECT(parsed.total_lines >= 1);
                OT_EXPECT(parsed.total_lines == parsed.line_count);
            }
            optics_text_get_stats(t, &after);
            OT_EXPECT(after.paragraph_live >= RUNS);
            if (pass == 1) {
                OT_EXPECT(after.paragraph_misses == before.paragraph_misses);
                OT_EXPECT(after.paragraph_evictions == before.paragraph_evictions);
                OT_EXPECT(after.paragraph_hits > before.paragraph_hits);
            }
        }
        /* The table must have grown past its floor to hold the set. */
        OT_EXPECT(after.paragraph_cap >= 2048);
    }

    /* 11e. Growth past the ceiling stays bounded and correct: twice the
     * maximum working set still lays out, and the live count never exceeds
     * half the table (the load factor that keeps probes short). */
    {
        enum { RUNS = 5000 };
        optics_text_line ws_lines[4] = {};
        char text[32];
        for (int i = 0; i < RUNS; i++) {
            snprintf(text, sizeof text, "Overflow %d", i);
            optics_text_paragraph_layout_opts o = opts_for(text, 0.0f, ws_lines, 4);
            optics_text_paragraph parsed = {};
            OT_EXPECT(optics_text_paragraph_layout(t, &o, &parsed) == OPTICS_GFX_OK);
            OT_EXPECT(parsed.total_lines == 1);
        }
        optics_text_stats st = {};
        optics_text_get_stats(t, &st);
        OT_EXPECT(st.paragraph_live * 2 <= st.paragraph_cap);
        OT_EXPECT(st.paragraph_evictions > 0);
        /* A recent entry is still served from the cache after the storm. */
        optics_text_stats before = {};
        optics_text_get_stats(t, &before);
        optics_text_paragraph_layout_opts o = opts_for("Overflow 4999", 0.0f, ws_lines, 4);
        optics_text_paragraph parsed = {};
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &parsed) == OPTICS_GFX_OK);
        optics_text_stats after = {};
        optics_text_get_stats(t, &after);
        OT_EXPECT(after.paragraph_misses == before.paragraph_misses);
    }

    /* 12. Compaction releases paragraph scratch; the next call still works. */
    optics_text_compact(t);
    {
        optics_text_paragraph_layout_opts o = opts_for("aa bb", 12.0f, lines, 16);
        OT_EXPECT(optics_text_paragraph_layout(t, &o, &para) == OPTICS_GFX_OK);
        OT_EXPECT(para.line_count >= 1);
    }

    optics_text_release(t);
    return OT_REPORT();
}
