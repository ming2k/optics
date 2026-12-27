#include "optics_test.h"

#include <optics/text.h>

#include <string.h>

int main(void) {
    optics_text_ctx *text = nullptr;
    OT_REQUIRE(optics_text_create(&(optics_text_desc){.device = nullptr, .scale = 1.0f}, &text) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(text != nullptr);

    static const char *const k_paragraphs[8] = {
        "Optics shapes multi-line paragraphs once and caches layout across steady frames.",
        "Zero-allocation steady-state frames require zero cache misses on repeated text.",
        "Partial damage tracks the exact sub-rectangle invalidated by a single widget.",
        "Cross-machine performance gates enforce algorithmic invariants first in CI.",
        "Vulkan offscreen surfaces validate GPU rendering parity without a compositor.",
        "Semantic accessibility trees let tests click buttons by role and label.",
        "Deterministic time stepping removes wall-clock flakiness from motion tests.",
        "Paragraph wrapping follows UAX#14 break opportunities and BiDi ordering.",
    };
    const optics_text_style style = {
        .size_px = 14.0f,
        .weight = 400.0f,
        .color = optics_gfx_color_rgba(235, 235, 240, 255),
        .family = OPTICS_TEXT_FAMILY_SANS,
    };

    optics_text_line lines[32] = {};
    optics_text_paragraph cold_out[8] = {};
    for (size_t i = 0; i < 8; i++) {
        const optics_text_paragraph_layout_opts lopts = {
            .paragraph =
                {
                    .utf8 = k_paragraphs[i],
                    .len = strlen(k_paragraphs[i]),
                    .style = &style,
                    .max_width = 220.0f,
                },
            .lines = lines,
            .line_capacity = 32,
        };
        OT_REQUIRE(optics_text_paragraph_layout(text, &lopts, &cold_out[i]) == OPTICS_GFX_OK);
        OT_EXPECT(cold_out[i].line_count >= 2);
        OT_EXPECT(cold_out[i].width > 0.0f && cold_out[i].height > 0.0f);
    }

    optics_text_stats stats_cold = {};
    optics_text_get_stats(text, &stats_cold);
    OT_EXPECT(stats_cold.paragraph_live == 8);
    OT_EXPECT(stats_cold.paragraph_misses >= 7);

    for (size_t i = 0; i < 8; i++) {
        optics_text_paragraph warm_out = {};
        const optics_text_paragraph_layout_opts lopts = {
            .paragraph =
                {
                    .utf8 = k_paragraphs[i],
                    .len = strlen(k_paragraphs[i]),
                    .style = &style,
                    .max_width = 220.0f,
                },
            .lines = lines,
            .line_capacity = 32,
        };
        OT_REQUIRE(optics_text_paragraph_layout(text, &lopts, &warm_out) == OPTICS_GFX_OK);
        OT_EXPECT(warm_out.line_count == cold_out[i].line_count);
        OT_EXPECT_NEAR(warm_out.width, cold_out[i].width, 1e-3);
        OT_EXPECT_NEAR(warm_out.height, cold_out[i].height, 1e-3);
    }

    optics_text_stats stats_warm = {};
    optics_text_get_stats(text, &stats_warm);
    OT_EXPECT(stats_warm.paragraph_misses == stats_cold.paragraph_misses);
    OT_EXPECT(stats_warm.paragraph_hits >= stats_cold.paragraph_hits + 8);
    OT_EXPECT(stats_warm.paragraph_evictions == 0);

    optics_text_release(text);
    return OT_REPORT();
}
