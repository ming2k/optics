/*
 * test_e2e_perf_invariants.c — Layer 1 CI hardware-independent performance
 * invariants across gfx, ui, window, and text.
 *
 * Strictly deterministic work-accounting assertions (zero wall-clock timing
 * thresholds) so CI never flakes across noisy runners while still catching
 * algorithmic regressions (broken partial damage, cache misses, arena overflow,
 * missed static-frame skips, or non-deterministic replay).
 */
#include "optics_test.h"

#include <optics/optics.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_gfx_partial_damage_and_deterministic_replay(void) {
    enum : uint32_t { W = 256, H = 256 };

    optics_gfx_encoder *enc = nullptr;
    OT_REQUIRE(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) == OPTICS_GFX_OK);
    for (uint32_t i = 0; i < 200; i++) {
        const float x = (float)((i * 19u) % (W - 24u));
        const float y = (float)((i * 31u) % (H - 24u));
        const optics_gfx_color c =
            optics_gfx_color_rgba((uint8_t)(40u + (i % 180u)), (uint8_t)(80u + ((i * 3u) % 140u)),
                                  (uint8_t)(120u + ((i * 7u) % 120u)), 255);
        const optics_gfx_geometry geom = {
            .kind = OPTICS_GFX_GEOM_RECT,
            .rect = {.rect = {x, y, 20.0f, 16.0f}},
        };
        const optics_gfx_brush brush = {
            .kind = OPTICS_GFX_BRUSH_SOLID,
            .opacity = 1.0f,
            .solid = {.color = c},
        };
        optics_gfx_encoder_draw_geometry(
            enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &geom, .brush = &brush});
    }
    optics_gfx_display_list *dl = nullptr;
    OT_REQUIRE(optics_gfx_encoder_finish(enc, &dl) == OPTICS_GFX_OK);
    OT_REQUIRE(dl != nullptr);
    optics_gfx_encoder_destroy(enc);

    const optics_gfx_color bg = optics_gfx_color_rgba(18, 22, 28, 255);
    optics_gfx_canvas *ca = nullptr;
    optics_gfx_canvas *cb = nullptr;
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .width = W,
                                                           .height = H},
                                 &ca) == OPTICS_GFX_OK);
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .width = W,
                                                           .height = H},
                                 &cb) == OPTICS_GFX_OK);

    OT_REQUIRE(optics_gfx_canvas_begin(
                   ca, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &bg}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_submit_display_list(
                   ca, &(optics_gfx_canvas_submit_display_list_opts){.list = dl}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(ca) == OPTICS_GFX_OK);

    OT_REQUIRE(optics_gfx_canvas_begin(
                   cb, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &bg}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_submit_display_list(
                   cb, &(optics_gfx_canvas_submit_display_list_opts){.list = dl}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(cb) == OPTICS_GFX_OK);

    uint32_t wa = 0, ha = 0, stride_a = 0;
    uint32_t wb = 0, hb = 0, stride_b = 0;
    const uint8_t *px_a = optics_gfx_canvas_read_pixels(ca, &wa, &ha, &stride_a);
    const uint8_t *px_b = optics_gfx_canvas_read_pixels(cb, &wb, &hb, &stride_b);
    OT_REQUIRE(px_a != nullptr && px_b != nullptr);
    OT_EXPECT(wa == W && ha == H && wb == W && hb == H && stride_a == stride_b);
    OT_EXPECT_MEM_EQ(px_a, px_b, (size_t)H * stride_a);

    /* Partial damage pass: paint bright white everywhere, clipped to [32, 32, 64, 64].
     * Pixels outside the damage rect must remain byte-for-byte untouched. */
    const optics_gfx_rect dmg = {32.0f, 32.0f, 64.0f, 64.0f};
    const optics_gfx_color white = optics_gfx_color_rgba(255, 255, 255, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   cb, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &white,
                                                      .damage = {.rects = &dmg, .count = 1}}) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(cb) == OPTICS_GFX_OK);

    px_a = optics_gfx_canvas_read_pixels(ca, &wa, &ha, &stride_a);
    px_b = optics_gfx_canvas_read_pixels(cb, &wb, &hb, &stride_b);
    size_t changed_inside = 0;
    size_t changed_outside = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const size_t off = (size_t)y * stride_a + (size_t)x * 4u;
            const bool diff = memcmp(px_a + off, px_b + off, 4u) != 0;
            const bool inside = (x >= 32u && x < 96u && y >= 32u && y < 96u);
            if (diff && inside)
                changed_inside++;
            else if (diff && !inside)
                changed_outside++;
        }
    }
    OT_EXPECT(changed_inside == 64u * 64u);
    OT_EXPECT(changed_outside == 0u);

    optics_gfx_canvas_release(cb);
    optics_gfx_canvas_release(ca);
    optics_gfx_display_list_release(dl);
}

static void build_grid_ui(optics_ui *ui, const optics_ui_input *in, uint32_t count,
                          uint32_t mutated_index, uint32_t generation) {
    optics_ui_begin(ui, in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 2.0f});
    for (uint32_t i = 0; i < count; i++) {
        char id_buf[32];
        char label_buf[64];
        snprintf(id_buf, sizeof id_buf, "row_%u", i);
        if (i == mutated_index)
            snprintf(label_buf, sizeof label_buf, "Row %u (rev %u)", i, generation);
        else
            snprintf(label_buf, sizeof label_buf, "Row %u", i);
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = id_buf}, .text = label_buf});
    }
    optics_ui_column_end(ui);
    optics_ui_end(ui);
}

static void test_ui_steady_damage_localized_mutation_and_scaling(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_REQUIRE(ui != nullptr);

    optics_ui_input in = {};
    in.size = sizeof in;
    in.display_size = (optics_gfx_point){800.0f, 1200.0f};
    in.dt_seconds = 1.0f / 60.0f;

    /* Frame 1: cold build of 64 rows */
    build_grid_ui(ui, &in, 64, UINT32_MAX, 0);
    optics_ui_scene_snapshot *snap1 = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(ui, &snap1) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_activate(ui, snap1) == OPTICS_GFX_OK);
    optics_ui_snapshot_release(snap1);

    /* Frame 2: identical steady-state frame must report zero damage rects */
    build_grid_ui(ui, &in, 64, UINT32_MAX, 0);
    optics_ui_stats stats_steady = {};
    OT_EXPECT(optics_ui_get_stats(ui, &stats_steady));
    OT_EXPECT(stats_steady.overflow == 0);
    OT_EXPECT(stats_steady.duplicate_count == 0);
    OT_EXPECT(stats_steady.arena_used > 0 && stats_steady.arena_used < stats_steady.arena_capacity);

    optics_gfx_rect rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY] = {};
    const uint32_t steady_dmg = optics_ui_damage_rects(
        ui, &(optics_ui_damage_opts){.rects = rects, .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY});
    OT_EXPECT(steady_dmg == 0);

    optics_ui_scene_snapshot *snap2 = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(ui, &snap2) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_activate(ui, snap2) == OPTICS_GFX_OK);
    optics_ui_snapshot_release(snap2);

    /* Frame 3: mutate 1 leaf out of 64 -> localized partial damage < 10% of viewport */
    build_grid_ui(ui, &in, 64, 17, 1);
    const uint32_t mut_dmg = optics_ui_damage_rects(
        ui, &(optics_ui_damage_opts){.rects = rects, .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY});
    OT_EXPECT(mut_dmg > 0);
    double dmg_area = 0.0;
    for (uint32_t i = 0; i < mut_dmg; i++)
        dmg_area += (double)rects[i].w * (double)rects[i].h;
    const double viewport_area = (double)in.display_size.x * (double)in.display_size.y;
    OT_EXPECT(dmg_area / viewport_area < 0.10);

    /* Frame 4: scale up to 500 retained widgets without overflow or id collision */
    build_grid_ui(ui, &in, 500, UINT32_MAX, 0);
    optics_ui_stats stats_500 = {};
    OT_EXPECT(optics_ui_get_stats(ui, &stats_500));
    OT_EXPECT(stats_500.live_nodes >= 500);
    OT_EXPECT(stats_500.overflow == 0);
    OT_EXPECT(stats_500.duplicate_count == 0);

    optics_ui_scene_snapshot *snap500 = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(ui, &snap500) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_display_list(snap500) != nullptr);
    optics_ui_snapshot_release(snap500);

    optics_ui_release(ui);
}

typedef struct static_host_ctx {
    bool mark_static;
    uint32_t record_calls;
} static_host_ctx;

static void static_host_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    static_host_ctx *ctx = user;
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Static Host"});
    if (ctx->mark_static)
        optics_window_record_mark_static();
}

static void static_host_record(optics_gfx_encoder *enc, float scale, void *user) {
    static_host_ctx *ctx = user;
    ctx->record_calls++;
    optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){.sx = scale, .sy = scale});
    const optics_gfx_geometry geom = {
        .kind = OPTICS_GFX_GEOM_RECT,
        .rect = {.rect = {0.0f, 0.0f, 32.0f, 32.0f}},
    };
    const optics_gfx_brush brush = {
        .kind = OPTICS_GFX_BRUSH_SOLID,
        .opacity = 1.0f,
        .solid = {.color = optics_gfx_color_rgba(64, 128, 192, 255)},
    };
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &geom, .brush = &brush});
}

static void test_window_static_frame_skip_invariant(void) {
    static_host_ctx ctx = {.mark_static = false, .record_calls = 0};
    optics_app_headless_opts opts = {
        .app =
            {
                .title = "Static Skip Invariant",
                .width = 320,
                .height = 240,
                .build = static_host_build,
                .record = static_host_record,
                .user = &ctx,
            },
    };
    optics_app_headless *app = nullptr;
    OT_REQUIRE(optics_app_headless_create(&opts, &app) == OPTICS_GFX_OK);
    optics_window_headless *win = optics_app_headless_window(app);

    /* First frame always presents */
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 1);

    /* Second frame still not static -> presents */
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 2);

    /* Declare host static with zero UI damage -> presentation and record must skip */
    ctx.mark_static = true;
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(!optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 2);

    /* Any user input overrides static skip on the next frame */
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_POINTER_MOVE,
        .pointer = {.x = 50.0f, .y = 50.0f},
    };
    OT_EXPECT(optics_window_headless_push_event(win, &ev));
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 3);

    optics_app_headless_destroy(app);
}

static void test_text_paragraph_cache_invariant(void) {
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
}

static void test_window_headless_lifecycle(void) {
    optics_window_headless *win = nullptr;
    OT_REQUIRE(optics_window_headless_create(
                   &(optics_window_headless_desc){.width = 160, .height = 120, .scale = 1.0f},
                   &win) == OPTICS_GFX_OK);
    OT_REQUIRE(win != nullptr);
    OT_REQUIRE(optics_window_headless_step(win, 1.0f / 60.0f) == OPTICS_GFX_OK);
    uint32_t pw = 0, ph = 0;
    OT_EXPECT(optics_window_headless_pixel_size(win, &pw, &ph));
    OT_EXPECT(pw == 160u && ph == 120u);
    optics_window_headless_destroy(win);
}

int main(void) {
    test_gfx_partial_damage_and_deterministic_replay();
    test_ui_steady_damage_localized_mutation_and_scaling();
    test_window_headless_lifecycle();
    test_window_static_frame_skip_invariant();
    test_text_paragraph_cache_invariant();
    return OT_REPORT();
}
