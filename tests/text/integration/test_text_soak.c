/*
 * Long-session text-engine soak (glyph cache + atlas under sustained churn).
 *
 * The resource-churn soak (test_soak.c) covers create/release cycling but
 * has no time dimension and never touches the text engine — the exact
 * place where the v0.0.24 "long-session churn" fixes landed (glyph LRU
 * eviction at cap, tombstone hygiene at saturation, atlas page advance
 * vs full clear). This test drives those paths with counters as the
 * oracle:
 *
 *   - a working set ABOVE glyph_max_cap/2 must produce evictions, and
 *     the live count must stay pinned at the ceiling (never creep up);
 *   - repeated draws of the SAME text must be near-pure cache hits:
 *     misses stop growing once the working set is resident, so steady
 *     frames do not re-rasterise (the original "lag after a while" bug);
 *   - at most one atlas grow-prefill is expected: pages advance before
 *     any clear, so atlas_clears stays 0 for a working set that fits
 *     the page budget — a climbing clears counter is the "clear storm"
 *     signature;
 *   - host memory stays flat: identical stats across two windows of the
 *     same workload (the high-water policy must not grow per frame).
 *
 * Headless CPU canvas. The Latin workload runs even without CJK fonts.
 */
#include "../../../libs/text/src/text_internal.h"
#include "optics_test.h"
#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>

/* one begin/end pair per frame */
#include <optics/gfx/math.h>
#include <optics/text.h>

#include <stdlib.h>
#include <string.h>

/* Each workload exceeds the production table's 8192 live-entry ceiling. */
enum { WORKING_SET = 9000, LABEL_SIZE = 16 };
static uint32_t cjk_codepoints[WORKING_SET];

static uint32_t collect_cjk(optics_text_ctx *t) {
    /* Trigger lazy fallback discovery with the complete UTF-8 for U+4E00.
     * Even .notdef can have a positive advance. Check the loaded faces'
     * actual character maps over the entire working set. */
    static const char probe[] = "\xE4\xB8\x80";
    (void)optics_text_measure(t,
                              &(optics_text_measure_opts){.utf8 = probe, .len = sizeof probe - 1});
    const txt_face_slot *slot = &t->slots[txt_family_to_slot(t->default_family, 400, false)];
    uint32_t count = 0;
    for (uint32_t cp = 0x4E00; cp <= 0x9FFF && count < WORKING_SET; ++cp) {
        for (int i = 0; i < slot->count; ++i) {
            const txt_face *face = &slot->faces[i];
            if (face->valid && FT_Get_Char_Index(face->face, cp) != 0) {
                cjk_codepoints[count++] = cp;
                break;
            }
        }
    }
    return count;
}

static void draw_window(optics_text_ctx *t, optics_gfx_canvas *c, bool latin, uint32_t start,
                        uint32_t count) {
    /* Keep label boundaries fixed across replay windows so every cache key
     * keeps its original pen phase. The first 80 printable non-space ASCII
     * characters span five labels, four phases and 29 raster sizes. */
    enum { LATIN_CHARS = LABEL_SIZE * 5 };
    for (uint32_t i = start; i < start + count;) {
        char utf8[LABEL_SIZE * 3];
        size_t len = 0;
        float x = 8.0f;
        float size_px = 16.0f;
        if (latin) {
            const uint32_t group = i / LATIN_CHARS;
            x += (float)(group % TXT_SUBPIXEL_PHASES) / TXT_SUBPIXEL_PHASES;
            size_px = 8.0f + (float)(group / TXT_SUBPIXEL_PHASES);
        }
        const uint32_t next = i + LABEL_SIZE - i % LABEL_SIZE;
        for (; i < next && i < start + count; ++i) {
            if (latin) {
                utf8[len++] = (char)('!' + i % LATIN_CHARS);
            } else {
                const uint32_t cp = cjk_codepoints[i];
                utf8[len++] = (char)(0xE0 | (cp >> 12));
                utf8[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                utf8[len++] = (char)(0x80 | (cp & 0x3F));
            }
        }
        const optics_text_style style = {
            .size_px = size_px,
            .color = optics_gfx_color_rgba(255, 255, 255, 255),
        };
        optics_text_draw(t, &(optics_text_draw_opts){
                                .canvas = c,
                                .x = x,
                                .y = 8.0f,
                                .utf8 = utf8,
                                .len = len,
                                .style = &style,
                            });
    }
}

int main(int argc, char **argv) {
    const bool latin = argc == 2 && strcmp(argv[1], "--latin") == 0;
    OT_REQUIRE(argc == 1 || latin);
    const char *required = getenv("OPTICS_TEST_REQUIRE_CJK");
    const bool require_cjk = required && required[0] == '1';
    optics_text_ctx *t = nullptr;
    OT_REQUIRE(optics_text_create(&(optics_text_desc){.scale = 1.0f}, &t) == OPTICS_GFX_OK);
    OT_REQUIRE(t != nullptr);
    if (!t->has_backend) {
        optics_text_release(t);
        OT_REQUIRE(!require_cjk);
        OT_SKIP("no shaping backend");
    }
    if (!latin) {
        const uint32_t count = collect_cjk(t);
        if (count < WORKING_SET) {
            fprintf(stderr, "text_soak: only %u of %u required CJK characters covered\n", count,
                    WORKING_SET);
            optics_text_release(t);
            OT_REQUIRE(!require_cjk);
            OT_SKIP("insufficient CJK font coverage");
        }
    }

    optics_gfx_canvas *c = nullptr;
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 256,
                                                           .height = 128},
                                 &c) == OPTICS_GFX_OK);

    /* --- Phase 1: oversize working set (forces evictions, maybe pages). */
    for (uint32_t round = 0; round < 3; round++) {
        optics_gfx_color bg = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(
                      c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                        .clear_color = &bg}) == OPTICS_GFX_OK);
        draw_window(t, c, latin, 0, WORKING_SET);
        OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
    }
    optics_text_stats s1;
    optics_text_get_stats(t, &s1);
    OT_EXPECT(s1.glyph_count <= s1.glyph_max_cap / 2); /* pinned at ceiling */
    OT_EXPECT(s1.glyph_evictions > 0);                 /* oversize set evicted */
    OT_EXPECT(s1.glyph_grows <= 7);                    /* 256→16384 = 6 doublings */

    /* --- Phase 2: steady replay of a resident working set. Phase 1 may
     *     have evicted this window's entries (the oversize burst cycled
     *     the whole table), so allow ONE re-rasterisation pass — after
     *     that the same ~250 glyphs every frame must be pure hits.
     *     Frames: 1 miss pass (≤256) + 63 hit frames; a re-rasterise
     *     storm would add 256 misses per frame (64 x 256 = 16384). */
    for (int frame = 0; frame < 64; frame++) {
        optics_gfx_color bg = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(
                      c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                        .clear_color = &bg}) == OPTICS_GFX_OK);
        draw_window(t, c, latin, 96, 256);
        OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
    }
    optics_text_stats s2;
    optics_text_get_stats(t, &s2);
    OT_EXPECT(s2.glyph_hits > s1.glyph_hits); /* replay hit the cache */
    uint64_t new_misses = s2.glyph_misses - s1.glyph_misses;
    OT_EXPECT(new_misses < 512); /* one re-raster pass, no storm */

    /* --- Phase 3: two identical churn windows must land on identical
     *      counters (high-water steady state; no per-frame growth). */
    optics_text_stats wa, wb;
    for (int frame = 0; frame < 8; frame++) {
        optics_gfx_color bg = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(
                      c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                        .clear_color = &bg}) == OPTICS_GFX_OK);
        draw_window(t, c, latin, 0, 1024);
        OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
    }
    optics_text_get_stats(t, &wa);
    for (int frame = 0; frame < 8; frame++) {
        optics_gfx_color bg = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(
                      c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                        .clear_color = &bg}) == OPTICS_GFX_OK);
        draw_window(t, c, latin, 0, 1024);
        OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
    }
    optics_text_get_stats(t, &wb);
    OT_EXPECT(wb.glyph_count == wa.glyph_count); /* no creep */
    OT_EXPECT(wb.atlas_pages == wa.atlas_pages); /* no page growth per frame */
    /* A working set that fits the page budget must not storm-clear:
     * after the phase-1 oversize burst, clears must not climb again
     * while replaying resident content. */
    OT_EXPECT(wb.atlas_clears <= wa.atlas_clears);

    optics_gfx_canvas_release(c);
    optics_text_release(t);
    return OT_REPORT();
}
