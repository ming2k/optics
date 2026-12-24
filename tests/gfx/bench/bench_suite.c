/*
 * bench_suite.c — Cross-machine normalized 3-layer performance suite for Optics
 * covering gfx (GPU partial-vs-full ABBA damage), ui (retained reconciliation
 * scaling & steady-state damage), and text (paragraph shaping cache).
 *
 * Environment variables:
 *   OPTICS_PERF_SAMPLES      Number of measured samples per mode (default 60, range 10..400)
 *   OPTICS_PERF_REPORT_JSON  Path to write Schema v1 JSON report (overwrites cleanly)
 *   OPTICS_PERF_BASELINE     Path to a Schema v1 baseline JSON report; compares metrics
 *                            and exits non-zero on parse/schema error, zero overlap, or
 *                            any Layer 1 deterministic work regression.
 *
 * Flags:
 *   --self-test              Run deterministic unit tests for the JSON parser and
 *                            fail-closed baseline regression gate (no GPU required).
 */
#include "bench_helpers.h"

#include <optics/optics.h>

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#endif

enum : uint32_t {
    SUITE_SCHEMA_VERSION = 1,
    GPU_WIDTH = 1920,
    GPU_HEIGHT = 1080,
    GPU_WARMUP = 10,
    DEFAULT_SAMPLES = 60,
    MIN_SAMPLES = 10,
    MAX_SAMPLES = 400,
    MAX_SCENARIOS = 8,
};

typedef struct stats_summary {
    double p50;
    double p95;
    double p99;
    double max;
    double mean;
} stats_summary;

typedef struct gpu_scenario_spec {
    const char *name;
    optics_gfx_rect rects[16];
    uint32_t rect_count;
} gpu_scenario_spec;

typedef struct gpu_scenario_result {
    char name[64];
    uint64_t expected_repaint_px;
    uint64_t repaint_px;
    uint64_t full_px;
    double repaint_ratio;
    stats_summary full_ms;
    stats_summary partial_ms;
    double gpu_full_ms;
    double gpu_partial_ms;
    bool gpu_timestamps;
    double speedup_ratio;
    double jitter_ratio;
    double budget_60hz_p99_pct;
    double budget_120hz_p99_pct;
    double budget_240hz_p99_pct;
    char achieved_tier[16];
} gpu_scenario_result;

typedef struct ui_bench_result {
    stats_summary steady_16_us;
    stats_summary steady_256_us;
    stats_summary mutated_256_us;
    uint32_t steady_16_damage;
    uint32_t steady_256_damage;
    uint32_t mutated_256_damage;
    double scaling_256_over_16;
} ui_bench_result;

typedef struct text_bench_result {
    stats_summary cold_us;
    stats_summary warm_us;
    double cache_speedup_ratio;
    uint64_t warm_cache_misses;
} text_bench_result;

typedef struct suite_report {
    uint32_t schema_version;
    char platform[32];
    char arch[32];
    char cpu_model[128];
    uint32_t samples;
    bool gpu_available;
    uint32_t gpu_count;
    gpu_scenario_result gpu[MAX_SCENARIOS];
    ui_bench_result ui;
    text_bench_result text;
} suite_report;

/* -------------------------------------------------------------------------- */
/*  Math & Statistics Helpers                                                 */
/* -------------------------------------------------------------------------- */

static int cmp_double(const void *a, const void *b) {
    const double da = *(const double *)a;
    const double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double percentile_sorted(const double *sorted, size_t n, double p) {
    if (n == 0)
        return 0.0;
    if (n == 1)
        return sorted[0];
    const double idx = (p / 100.0) * (double)(n - 1);
    const size_t lo = (size_t)idx;
    const size_t hi = (lo + 1 < n) ? lo + 1 : lo;
    const double frac = idx - (double)lo;
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

static stats_summary summarize_samples(double *values, size_t n) {
    stats_summary s = {};
    if (n == 0)
        return s;
    double sum = 0.0;
    for (size_t i = 0; i < n; i++)
        sum += values[i];
    qsort(values, n, sizeof(double), cmp_double);
    s.p50 = percentile_sorted(values, n, 50.0);
    s.p95 = percentile_sorted(values, n, 95.0);
    s.p99 = percentile_sorted(values, n, 99.0);
    s.max = values[n - 1];
    s.mean = sum / (double)n;
    return s;
}

static const char *classify_tier(double p99_ms) {
    if (p99_ms <= 1000.0 / 240.0)
        return "240Hz";
    if (p99_ms <= 1000.0 / 120.0)
        return "120Hz";
    if (p99_ms <= 1000.0 / 60.0)
        return "60Hz";
    return "below-60Hz";
}

static uint64_t rect_area_clamped(const optics_gfx_rect *rects, uint32_t count, uint32_t w,
                                  uint32_t h) {
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; i++) {
        const double x0 = fmax(0.0, fmin((double)w, (double)rects[i].x));
        const double y0 = fmax(0.0, fmin((double)h, (double)rects[i].y));
        const double x1 = fmax(x0, fmin((double)w, (double)rects[i].x + (double)rects[i].w));
        const double y1 = fmax(y0, fmin((double)h, (double)rects[i].y + (double)rects[i].h));
        total += (uint64_t)llround((x1 - x0) * (y1 - y0));
    }
    const uint64_t cap = (uint64_t)w * (uint64_t)h;
    return total > cap ? cap : total;
}

static void detect_hardware(suite_report *rep) {
#if defined(__linux__)
    snprintf(rep->platform, sizeof rep->platform, "linux");
#elif defined(__APPLE__)
    snprintf(rep->platform, sizeof rep->platform, "macos");
#elif defined(_WIN32)
    snprintf(rep->platform, sizeof rep->platform, "windows");
#else
    snprintf(rep->platform, sizeof rep->platform, "unknown");
#endif

#if defined(__x86_64__) || defined(_M_X64)
    snprintf(rep->arch, sizeof rep->arch, "x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    snprintf(rep->arch, sizeof rep->arch, "aarch64");
#else
    snprintf(rep->arch, sizeof rep->arch, "unknown");
#endif

    snprintf(rep->cpu_model, sizeof rep->cpu_model, "unknown");
#if defined(__linux__)
    FILE *f = fopen("/proc/cpuinfo", "rb");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "model name", 10) == 0) {
                char *colon = strchr(line, ':');
                if (colon) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t')
                        colon++;
                    size_t len = strlen(colon);
                    while (len > 0 && (colon[len - 1] == '\n' || colon[len - 1] == '\r'))
                        colon[--len] = '\0';
                    snprintf(rep->cpu_model, sizeof rep->cpu_model, "%s", colon);
                    break;
                }
            }
        }
        fclose(f);
    }
#endif
}

static uint32_t parse_sample_count(void) {
    const char *env = getenv("OPTICS_PERF_SAMPLES");
    if (!env || env[0] == '\0')
        return DEFAULT_SAMPLES;
    char *end = nullptr;
    const long v = strtol(env, &end, 10);
    if (!end || *end != '\0' || v < (long)MIN_SAMPLES)
        return MIN_SAMPLES;
    if (v > (long)MAX_SAMPLES)
        return MAX_SAMPLES;
    return (uint32_t)v;
}

/* -------------------------------------------------------------------------- */
/*  GPU Benchmark (ABBA Interleaved Partial vs Full Damage)                   */
/* -------------------------------------------------------------------------- */

static void check_gfx_ok(optics_gfx_result rc, const char *what) {
    if (rc != OPTICS_GFX_OK) {
        fprintf(stderr, "bench_suite: %s failed (rc=%d)\n", what, (int)rc);
        exit(EXIT_FAILURE);
    }
}

static optics_gfx_display_list *build_gpu_scene(optics_gfx_image *bg_image) {
    optics_gfx_encoder *enc = nullptr;
    check_gfx_ok(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc), "encoder_create");
    if (bg_image) {
        const optics_gfx_geometry bg_geom = {
            .kind = OPTICS_GFX_GEOM_RECT,
            .rect = {.rect = {0.0f, 0.0f, (float)GPU_WIDTH, (float)GPU_HEIGHT}},
        };
        const optics_gfx_brush bg_brush = {
            .kind = OPTICS_GFX_BRUSH_IMAGE_PATTERN,
            .opacity = 1.0f,
            .image = {.image = bg_image, .tint = optics_gfx_color_rgba(255, 255, 255, 255)},
        };
        optics_gfx_encoder_draw_geometry(
            enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &bg_geom, .brush = &bg_brush});
    }
    for (uint32_t i = 0; i < 24; i++) {
        const uint32_t col = i % 6u;
        const uint32_t row = i / 6u;
        const float x = 40.0f + (float)(col * 305u);
        const float y = 40.0f + (float)(row * 250u);
        const optics_gfx_color c = optics_gfx_color_rgba((uint8_t)(48u + (i * 7u) % 160u),
                                                         (uint8_t)(72u + (i * 11u) % 150u),
                                                         (uint8_t)(120u + (i * 13u) % 120u), 210);
        const optics_gfx_geometry geom = {
            .kind = OPTICS_GFX_GEOM_RRECT,
            .rrect = {.rect = {x, y, 260.0f, 190.0f},
                      .radii = optics_gfx_corner_radii_uniform(12.0f)},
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
    check_gfx_ok(optics_gfx_encoder_finish(enc, &dl), "encoder_finish");
    optics_gfx_encoder_destroy(enc);
    return dl;
}

static double run_one_gpu_frame(optics_gfx_surface *surface, optics_gfx_canvas *canvas,
                                optics_gfx_display_list *dl, bool full_damage,
                                const optics_gfx_rect *rects, uint32_t rect_count,
                                uint64_t *out_repaint_px, double *out_gpu_ms, bool *out_has_gpu) {
    const optics_gfx_color clear = optics_gfx_color_rgba(24, 28, 36, 255);
    optics_gfx_frame_begin_desc begin = OPTICS_GFX_FRAME_BEGIN_DESC_INIT;
    begin.damage_full = full_damage;
    if (!full_damage)
        begin.damage = (optics_gfx_damage){.rects = rects, .count = rect_count};

    const double t0 = bench_clock_ns();
    optics_gfx_frame *frame = nullptr;
    check_gfx_ok(optics_gfx_surface_begin_frame(surface, &begin, &frame), "begin_frame");

    uint32_t ts_count = 1;
    optics_gfx_timestamp_result ts = {};
    if (optics_gfx_frame_collect_timestamps(
            frame,
            &(optics_gfx_frame_collect_timestamps_opts){.out = &ts, .inout_count = &ts_count}) ==
            OPTICS_GFX_OK &&
        ts_count == 1) {
        if (out_gpu_ms)
            *out_gpu_ms = ts.ms;
        if (out_has_gpu)
            *out_has_gpu = true;
    }

    optics_gfx_rect repair[OPTICS_GFX_DAMAGE_CAPACITY] = {};
    uint32_t repair_count = 0;
    bool repair_full = false;
    check_gfx_ok(
        optics_gfx_frame_repaint_scope(
            frame, &(optics_gfx_frame_repaint_scope_opts){.out_rects = repair,
                                                          .capacity = OPTICS_GFX_DAMAGE_CAPACITY,
                                                          .out_count = &repair_count,
                                                          .out_full = &repair_full}),
        "repaint_scope");
    if (out_repaint_px) {
        *out_repaint_px = repair_full
                              ? ((uint64_t)GPU_WIDTH * (uint64_t)GPU_HEIGHT)
                              : rect_area_clamped(repair, repair_count, GPU_WIDTH, GPU_HEIGHT);
    }

    optics_gfx_frame_timestamp_begin(frame, "bench_canvas");
    optics_gfx_canvas_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
        .frame = frame,
        .clear_color = &clear,
    };
    if (!repair_full && repair_count > 0)
        pass.damage = (optics_gfx_damage){.rects = repair, .count = repair_count};
    check_gfx_ok(optics_gfx_canvas_begin(canvas, &pass), "canvas_begin");
    check_gfx_ok(optics_gfx_canvas_submit_display_list(
                     canvas, &(optics_gfx_canvas_submit_display_list_opts){.list = dl}),
                 "submit_display_list");
    check_gfx_ok(optics_gfx_canvas_end(canvas), "canvas_end");
    optics_gfx_frame_timestamp_end(frame);
    check_gfx_ok(optics_gfx_frame_submit(frame), "frame_submit");
    check_gfx_ok(optics_gfx_frame_present(frame), "frame_present");
    const double t1 = bench_clock_ns();
    return (t1 - t0) / 1e6;
}

static void run_gpu_benchmarks(suite_report *rep) {
    optics_gfx_device *device = bench_headless_device();
    if (!device) {
        rep->gpu_available = false;
        rep->gpu_count = 0;
        return;
    }
    rep->gpu_available = true;

    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = GPU_WIDTH;
    sd.height = GPU_HEIGHT;
    optics_gfx_surface *surface = nullptr;
    check_gfx_ok(optics_gfx_surface_create(device, &sd, &surface), "surface_create");

    optics_gfx_canvas *canvas = nullptr;
    check_gfx_ok(
        optics_gfx_canvas_create(
            &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
            &canvas),
        "canvas_create");

    uint8_t *bg_pixels = calloc((size_t)GPU_WIDTH * (size_t)GPU_HEIGHT, 4u);
    if (!bg_pixels) {
        fprintf(stderr, "bench_suite: OOM\n");
        exit(EXIT_FAILURE);
    }
    for (uint32_t y = 0; y < GPU_HEIGHT; y++) {
        for (uint32_t x = 0; x < GPU_WIDTH; x++) {
            const size_t off = ((size_t)y * GPU_WIDTH + x) * 4u;
            bg_pixels[off + 0] = (uint8_t)(20u + (x * 60u) / GPU_WIDTH);
            bg_pixels[off + 1] = (uint8_t)(28u + (y * 60u) / GPU_HEIGHT);
            bg_pixels[off + 2] = 52u;
            bg_pixels[off + 3] = 255u;
        }
    }
    optics_gfx_image *bg_image = nullptr;
    check_gfx_ok(
        optics_gfx_image_create(device,
                                &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                                         .width = GPU_WIDTH,
                                                         .height = GPU_HEIGHT,
                                                         .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                                         .initial_data = bg_pixels},
                                &bg_image),
        "image_create");
    free(bg_pixels);

    optics_gfx_display_list *dl = build_gpu_scene(bg_image);

    gpu_scenario_spec specs[4] = {};
    specs[0] = (gpu_scenario_spec){
        .name = "S1_small_patch",
        .rects = {{256.0f, 256.0f, 128.0f, 128.0f}},
        .rect_count = 1,
    };
    specs[1] = (gpu_scenario_spec){
        .name = "S2_sidebar_dirty",
        .rects = {{0.0f, 0.0f, 320.0f, 1080.0f}},
        .rect_count = 1,
    };
    specs[2] = (gpu_scenario_spec){
        .name = "S3_quad_disjoint",
        .rects = {{32.0f, 32.0f, 256.0f, 256.0f},
                  {1632.0f, 32.0f, 256.0f, 256.0f},
                  {32.0f, 792.0f, 256.0f, 256.0f},
                  {1632.0f, 792.0f, 256.0f, 256.0f}},
        .rect_count = 4,
    };
    specs[3].name = "S4_multi_rect_16";
    specs[3].rect_count = 16;
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t col = i % 4u;
        const uint32_t row = i / 4u;
        specs[3].rects[i] =
            (optics_gfx_rect){(float)(col * 460u + 40u), (float)(row * 260u + 40u), 128.0f, 128.0f};
    }

    const uint32_t n = rep->samples;
    double *full_buf = calloc(n, sizeof(double));
    double *part_buf = calloc(n, sizeof(double));
    if (!full_buf || !part_buf) {
        fprintf(stderr, "bench_suite: OOM\n");
        exit(EXIT_FAILURE);
    }

    rep->gpu_count = 4;
    for (uint32_t si = 0; si < 4; si++) {
        const gpu_scenario_spec *sp = &specs[si];
        gpu_scenario_result *out = &rep->gpu[si];
        snprintf(out->name, sizeof out->name, "%s", sp->name);
        out->full_px = (uint64_t)GPU_WIDTH * (uint64_t)GPU_HEIGHT;

        /* Warmup: stabilize damage history ring and GPU clocks */
        for (uint32_t w = 0; w < GPU_WARMUP; w++) {
            (void)run_one_gpu_frame(surface, canvas, dl, false, sp->rects, sp->rect_count, nullptr,
                                    nullptr, nullptr);
        }

        double gpu_full_sum = 0.0;
        double gpu_part_sum = 0.0;
        uint32_t gpu_full_n = 0;
        uint32_t gpu_part_n = 0;
        uint64_t measured_repaint_px = out->full_px;

        /* ABBA interleaving (full, partial, partial, full) cancels thermal drift.
         * With frames_in_flight == 1, begin_frame() waits on and collects GPU
         * timestamps from the immediately preceding frame. Prime 1 frame on each
         * mode transition (pre-loop -> A0, A0 -> B2, B3 -> A4) so every measured
         * sample and GPU timestamp strictly belongs to its own mode. */
        (void)run_one_gpu_frame(surface, canvas, dl, true, sp->rects, sp->rect_count, nullptr,
                                nullptr, nullptr);
        const uint32_t pairs = n / 2u;
        uint32_t fi = 0;
        uint32_t pi = 0;
        for (uint32_t p = 0; p < pairs; p++) {
            double g = 0.0;
            bool has_g = false;
            /* A: full (preceded by pre-loop full prime on p==0, or A4 full on p>0) */
            full_buf[fi++] = run_one_gpu_frame(surface, canvas, dl, true, sp->rects, sp->rect_count,
                                               nullptr, &g, &has_g);
            if (has_g) {
                gpu_full_sum += g;
                gpu_full_n++;
            }
            /* B: partial (prime 1 frame after full so history ring and GPU timestamp reflect
             * steady partial) */
            (void)run_one_gpu_frame(surface, canvas, dl, false, sp->rects, sp->rect_count, nullptr,
                                    nullptr, nullptr);
            has_g = false;
            part_buf[pi++] = run_one_gpu_frame(surface, canvas, dl, false, sp->rects,
                                               sp->rect_count, &measured_repaint_px, &g, &has_g);
            if (has_g) {
                gpu_part_sum += g;
                gpu_part_n++;
            }
            /* B: partial */
            has_g = false;
            part_buf[pi++] = run_one_gpu_frame(surface, canvas, dl, false, sp->rects,
                                               sp->rect_count, &measured_repaint_px, &g, &has_g);
            if (has_g) {
                gpu_part_sum += g;
                gpu_part_n++;
            }
            /* A: full (prime 1 frame after partial so fence wait and GPU timestamp reflect
             * full-frame work rather than the preceding partial frame) */
            (void)run_one_gpu_frame(surface, canvas, dl, true, sp->rects, sp->rect_count, nullptr,
                                    nullptr, nullptr);
            has_g = false;
            full_buf[fi++] = run_one_gpu_frame(surface, canvas, dl, true, sp->rects, sp->rect_count,
                                               nullptr, &g, &has_g);
            if (has_g) {
                gpu_full_sum += g;
                gpu_full_n++;
            }
        }

        out->expected_repaint_px =
            rect_area_clamped(sp->rects, sp->rect_count, GPU_WIDTH, GPU_HEIGHT);
        out->repaint_px = measured_repaint_px;
        out->repaint_ratio = (double)out->repaint_px / (double)out->full_px;
        out->full_ms = summarize_samples(full_buf, fi);
        out->partial_ms = summarize_samples(part_buf, pi);
        out->gpu_timestamps = (gpu_full_n > 0 && gpu_part_n > 0);
        out->gpu_full_ms = gpu_full_n > 0 ? gpu_full_sum / (double)gpu_full_n : 0.0;
        out->gpu_partial_ms = gpu_part_n > 0 ? gpu_part_sum / (double)gpu_part_n : 0.0;
        out->speedup_ratio =
            (out->partial_ms.p50 > 1e-9) ? (out->full_ms.p50 / out->partial_ms.p50) : 0.0;
        out->jitter_ratio =
            (out->partial_ms.p50 > 1e-9) ? (out->partial_ms.p99 / out->partial_ms.p50) : 0.0;
        out->budget_60hz_p99_pct = (out->partial_ms.p99 / (1000.0 / 60.0)) * 100.0;
        out->budget_120hz_p99_pct = (out->partial_ms.p99 / (1000.0 / 120.0)) * 100.0;
        out->budget_240hz_p99_pct = (out->partial_ms.p99 / (1000.0 / 240.0)) * 100.0;
        snprintf(out->achieved_tier, sizeof out->achieved_tier, "%s",
                 classify_tier(out->partial_ms.p99));
    }

    free(part_buf);
    free(full_buf);
    (void)optics_gfx_device_wait_idle(device);
    optics_gfx_display_list_release(dl);
    optics_gfx_image_release(bg_image);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
}

/* -------------------------------------------------------------------------- */
/*  UI & Text Cross-Machine Microbenchmarks                                   */
/* -------------------------------------------------------------------------- */

static void ui_build_n(optics_ui *ui, const optics_ui_input *in, uint32_t count,
                       uint32_t mutated_idx, uint32_t rev) {
    optics_ui_begin(ui, in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 2.0f});
    for (uint32_t i = 0; i < count; i++) {
        char id[24];
        char label[48];
        snprintf(id, sizeof id, "w_%u", i);
        if (i == mutated_idx)
            snprintf(label, sizeof label, "Widget %u #%u", i, rev);
        else
            snprintf(label, sizeof label, "Widget %u", i);
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = id}, .text = label});
    }
    optics_ui_column_end(ui);
    optics_ui_end(ui);
}

static stats_summary bench_ui_case(uint32_t count, bool mutate_one, uint32_t samples,
                                   uint32_t *out_last_damage) {
    optics_ui *ui = nullptr;
    check_gfx_ok(optics_ui_create(&(optics_ui_desc){}, &ui), "ui_create");

    optics_ui_input in = {};
    in.size = sizeof in;
    in.display_size = (optics_gfx_point){800.0f, 1200.0f};
    in.dt_seconds = 1.0f / 60.0f;

    /* Warmup */
    for (uint32_t w = 0; w < 6; w++) {
        ui_build_n(ui, &in, count, UINT32_MAX, 0);
        optics_ui_scene_snapshot *s = nullptr;
        check_gfx_ok(optics_ui_snapshot_create(ui, &s), "ui_snapshot_create");
        check_gfx_ok(optics_ui_snapshot_activate(ui, s), "ui_snapshot_activate");
        optics_ui_snapshot_release(s);
    }

    double *buf = calloc(samples, sizeof(double));
    if (!buf) {
        fprintf(stderr, "bench_suite: OOM\n");
        exit(EXIT_FAILURE);
    }
    uint32_t last_dmg = 0;
    for (uint32_t i = 0; i < samples; i++) {
        const double t0 = bench_clock_ns();
        ui_build_n(ui, &in, count, mutate_one ? (count / 2u) : UINT32_MAX, i + 1u);
        last_dmg = optics_ui_damage_rects(ui, &(optics_ui_damage_opts){});
        optics_ui_scene_snapshot *s = nullptr;
        check_gfx_ok(optics_ui_snapshot_create(ui, &s), "ui_snapshot_create");
        check_gfx_ok(optics_ui_snapshot_activate(ui, s), "ui_snapshot_activate");
        optics_ui_snapshot_release(s);
        const double t1 = bench_clock_ns();
        buf[i] = (t1 - t0) / 1e3; /* microseconds */
    }
    if (out_last_damage)
        *out_last_damage = last_dmg;
    stats_summary summary = summarize_samples(buf, samples);
    free(buf);
    optics_ui_release(ui);
    return summary;
}

static void run_ui_benchmarks(suite_report *rep) {
    rep->ui.steady_16_us = bench_ui_case(16, false, rep->samples, &rep->ui.steady_16_damage);
    rep->ui.steady_256_us = bench_ui_case(256, false, rep->samples, &rep->ui.steady_256_damage);
    rep->ui.mutated_256_us = bench_ui_case(256, true, rep->samples, &rep->ui.mutated_256_damage);
    rep->ui.scaling_256_over_16 = (rep->ui.steady_16_us.p50 > 1e-9)
                                      ? (rep->ui.steady_256_us.p50 / rep->ui.steady_16_us.p50)
                                      : 0.0;
}

static void run_text_benchmarks(suite_report *rep) {
    static const char *const k_para =
        "Optics text shaping uses HarfBuzz, SheenBidi, and UAX#14 line breaking with a "
        "steady-state paragraph cache so repeated UI frames pay zero shaping or allocation cost.";
    const optics_text_style style = {
        .size_px = 14.0f,
        .weight = 400.0f,
        .color = optics_gfx_color_rgba(240, 240, 245, 255),
        .family = OPTICS_TEXT_FAMILY_SANS,
    };

    const uint32_t n = rep->samples;
    double *cold_buf = calloc(n, sizeof(double));
    double *warm_buf = calloc(n, sizeof(double));
    if (!cold_buf || !warm_buf) {
        fprintf(stderr, "bench_suite: OOM\n");
        exit(EXIT_FAILURE);
    }

    optics_text_line lines[32] = {};
    const optics_text_paragraph_layout_opts lopts = {
        .paragraph =
            {
                .utf8 = k_para,
                .len = strlen(k_para),
                .style = &style,
                .max_width = 240.0f,
            },
        .lines = lines,
        .line_capacity = 32,
    };

    /* Cold: single context with distinct paragraphs per iteration so each sample
     * measures true cold HarfBuzz/BiDi/UAX#14 shaping without reloading fonts. */
    optics_text_ctx *cold_ctx = nullptr;
    check_gfx_ok(
        optics_text_create(&(optics_text_desc){.device = nullptr, .scale = 1.0f}, &cold_ctx),
        "text_create_cold");
    for (uint32_t i = 0; i < n; i++) {
        char cold_text[320];
        const int len = snprintf(cold_text, sizeof cold_text, "%s [%u]", k_para, i);
        const optics_text_paragraph_layout_opts cold_opts = {
            .paragraph =
                {
                    .utf8 = cold_text,
                    .len = len > 0 ? (size_t)len : 0u,
                    .style = &style,
                    .max_width = 240.0f,
                },
            .lines = lines,
            .line_capacity = 32,
        };
        optics_text_paragraph out = {};
        const double t0 = bench_clock_ns();
        check_gfx_ok(optics_text_paragraph_layout(cold_ctx, &cold_opts, &out), "text_layout_cold");
        const double t1 = bench_clock_ns();
        cold_buf[i] = (t1 - t0) / 1e3;
    }
    optics_text_release(cold_ctx);

    /* Warm: single context, primed once, then measured repeatedly */
    optics_text_ctx *warm_ctx = nullptr;
    check_gfx_ok(
        optics_text_create(&(optics_text_desc){.device = nullptr, .scale = 1.0f}, &warm_ctx),
        "text_create_warm");
    optics_text_paragraph prime = {};
    check_gfx_ok(optics_text_paragraph_layout(warm_ctx, &lopts, &prime), "text_layout_prime");
    optics_text_stats before = {};
    optics_text_get_stats(warm_ctx, &before);

    for (uint32_t i = 0; i < n; i++) {
        optics_text_paragraph out = {};
        const double t0 = bench_clock_ns();
        check_gfx_ok(optics_text_paragraph_layout(warm_ctx, &lopts, &out), "text_layout_warm");
        const double t1 = bench_clock_ns();
        warm_buf[i] = (t1 - t0) / 1e3;
    }
    optics_text_stats after = {};
    optics_text_get_stats(warm_ctx, &after);
    optics_text_release(warm_ctx);

    rep->text.cold_us = summarize_samples(cold_buf, n);
    rep->text.warm_us = summarize_samples(warm_buf, n);
    rep->text.cache_speedup_ratio =
        (rep->text.warm_us.p50 > 1e-9) ? (rep->text.cold_us.p50 / rep->text.warm_us.p50) : 0.0;
    rep->text.warm_cache_misses = after.paragraph_misses - before.paragraph_misses;

    free(warm_buf);
    free(cold_buf);
}

/* -------------------------------------------------------------------------- */
/*  JSON Writer (Schema v1)                                                   */
/* -------------------------------------------------------------------------- */

static void ensure_parent_dirs(const char *path) {
#if defined(__unix__) || defined(__APPLE__)
    char tmp[1024];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof tmp)
        return;
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
#else
    (void)path;
#endif
}

static void write_json_escaped(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            fputc('\\', f);
            fputc((int)c, f);
        } else if (c >= 0x20) {
            fputc((int)c, f);
        }
    }
    fputc('"', f);
}

static bool write_report_json(const suite_report *rep, const char *path) {
    ensure_parent_dirs(path);
    const size_t path_len = strlen(path);
    const size_t tmp_cap = path_len + 48u;
    char *tmp_path = malloc(tmp_cap);
    if (!tmp_path) {
        fprintf(stderr, "bench_suite: out of memory preparing atomic output path\n");
        return false;
    }
#if defined(__unix__) || defined(__APPLE__)
    snprintf(tmp_path, tmp_cap, "%s.tmp.%ld", path, (long)getpid());
#else
    snprintf(tmp_path, tmp_cap, "%s.tmp", path);
#endif
    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        fprintf(stderr, "bench_suite: failed to open %s for writing: %s\n", tmp_path,
                strerror(errno));
        free(tmp_path);
        return false;
    }

    fprintf(f, "{\n");
    fprintf(f, "  \"schema_version\": %u,\n", rep->schema_version);
    fprintf(f, "  \"hardware\": {\n");
    fprintf(f, "    \"platform\": ");
    write_json_escaped(f, rep->platform);
    fprintf(f, ",\n    \"arch\": ");
    write_json_escaped(f, rep->arch);
    fprintf(f, ",\n    \"cpu_model\": ");
    write_json_escaped(f, rep->cpu_model);
    fprintf(f, ",\n    \"samples\": %u,\n", rep->samples);
    fprintf(f, "    \"gpu_available\": %s\n", rep->gpu_available ? "true" : "false");
    fprintf(f, "  },\n");

    fprintf(f, "  \"gpu_scenarios\": [\n");
    for (uint32_t i = 0; i < rep->gpu_count; i++) {
        const gpu_scenario_result *g = &rep->gpu[i];
        fprintf(f, "    {\n");
        fprintf(f, "      \"name\": ");
        write_json_escaped(f, g->name);
        fprintf(f, ",\n");
        fprintf(f, "      \"repaint_px\": %llu,\n", (unsigned long long)g->repaint_px);
        fprintf(f, "      \"full_px\": %llu,\n", (unsigned long long)g->full_px);
        fprintf(f, "      \"repaint_ratio\": %.6f,\n", g->repaint_ratio);
        fprintf(f,
                "      \"full_ms\": {\"p50\": %.4f, \"p95\": %.4f, \"p99\": %.4f, \"max\": %.4f, "
                "\"mean\": %.4f},\n",
                g->full_ms.p50, g->full_ms.p95, g->full_ms.p99, g->full_ms.max, g->full_ms.mean);
        fprintf(f,
                "      \"partial_ms\": {\"p50\": %.4f, \"p95\": %.4f, \"p99\": %.4f, \"max\": "
                "%.4f, \"mean\": %.4f},\n",
                g->partial_ms.p50, g->partial_ms.p95, g->partial_ms.p99, g->partial_ms.max,
                g->partial_ms.mean);
        fprintf(f, "      \"gpu_timestamps\": %s,\n", g->gpu_timestamps ? "true" : "false");
        if (g->gpu_timestamps) {
            fprintf(f, "      \"gpu_full_ms\": %.4f,\n", g->gpu_full_ms);
            fprintf(f, "      \"gpu_partial_ms\": %.4f,\n", g->gpu_partial_ms);
        }
        fprintf(f, "      \"speedup_ratio\": %.4f,\n", g->speedup_ratio);
        fprintf(f, "      \"jitter_ratio\": %.4f,\n", g->jitter_ratio);
        fprintf(f, "      \"budget_60hz_p99_pct\": %.2f,\n", g->budget_60hz_p99_pct);
        fprintf(f, "      \"budget_120hz_p99_pct\": %.2f,\n", g->budget_120hz_p99_pct);
        fprintf(f, "      \"budget_240hz_p99_pct\": %.2f,\n", g->budget_240hz_p99_pct);
        fprintf(f, "      \"achieved_tier\": ");
        write_json_escaped(f, g->achieved_tier);
        fprintf(f, "\n    }%s\n", (i + 1 < rep->gpu_count) ? "," : "");
    }
    fprintf(f, "  ],\n");

    fprintf(f, "  \"ui\": {\n");
    fprintf(f, "    \"steady_16_p50_us\": %.3f,\n", rep->ui.steady_16_us.p50);
    fprintf(f, "    \"steady_256_p50_us\": %.3f,\n", rep->ui.steady_256_us.p50);
    fprintf(f, "    \"mutated_256_p50_us\": %.3f,\n", rep->ui.mutated_256_us.p50);
    fprintf(f, "    \"steady_16_damage\": %u,\n", rep->ui.steady_16_damage);
    fprintf(f, "    \"steady_256_damage\": %u,\n", rep->ui.steady_256_damage);
    fprintf(f, "    \"mutated_256_damage\": %u,\n", rep->ui.mutated_256_damage);
    fprintf(f, "    \"scaling_256_over_16\": %.4f\n", rep->ui.scaling_256_over_16);
    fprintf(f, "  },\n");

    fprintf(f, "  \"text\": {\n");
    fprintf(f, "    \"cold_p50_us\": %.3f,\n", rep->text.cold_us.p50);
    fprintf(f, "    \"warm_p50_us\": %.3f,\n", rep->text.warm_us.p50);
    fprintf(f, "    \"cache_speedup_ratio\": %.4f,\n", rep->text.cache_speedup_ratio);
    fprintf(f, "    \"warm_cache_misses\": %llu\n",
            (unsigned long long)rep->text.warm_cache_misses);
    fprintf(f, "  }\n");
    fprintf(f, "}\n");

    bool ok = (ferror(f) == 0) && (fflush(f) == 0);
#if defined(__unix__) || defined(__APPLE__)
    if (ok) {
        const int fd = fileno(f);
        if (fd >= 0 && fsync(fd) != 0 && errno != EINVAL && errno != EROFS)
            ok = false;
    }
#endif
    if (fclose(f) != 0)
        ok = false;
    if (!ok) {
        (void)remove(tmp_path);
        free(tmp_path);
        return false;
    }
#if defined(_WIN32)
    (void)remove(path);
#endif
    if (rename(tmp_path, path) != 0) {
        fprintf(stderr, "bench_suite: failed to atomically replace %s: %s\n", path,
                strerror(errno));
        (void)remove(tmp_path);
        free(tmp_path);
        return false;
    }
    free(tmp_path);
    return true;
}

/* -------------------------------------------------------------------------- */
/*  Strict Pure-C Schema v1 Baseline Parser & Fail-Closed Comparator          */
/* -------------------------------------------------------------------------- */

typedef struct baseline_gpu_entry {
    char name[64];
    uint64_t repaint_px;
    double partial_p50;
    double speedup_ratio;
} baseline_gpu_entry;

typedef struct baseline_report {
    uint32_t schema_version;
    uint32_t gpu_count;
    baseline_gpu_entry gpu[MAX_SCENARIOS];
    bool has_ui;
    uint32_t ui_steady_256_damage;
    double ui_steady_256_p50_us;
    bool has_text;
    uint64_t text_warm_cache_misses;
    double text_warm_p50_us;
} baseline_report;

static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p))
        p++;
    return p;
}

static bool parse_json_string(const char **pp, char *out, size_t cap) {
    const char *p = skip_ws(*pp);
    if (*p != '"')
        return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            if (!*p)
                return false;
        }
        if (out && n + 1 < cap)
            out[n++] = *p;
        p++;
    }
    if (*p != '"')
        return false;
    if (out && cap > 0)
        out[n] = '\0';
    *pp = p + 1;
    return true;
}

static bool parse_json_number(const char **pp, double *out) {
    const char *p = skip_ws(*pp);
    char *end = nullptr;
    const double val = strtod(p, &end);
    if (!end || end == p || !isfinite(val))
        return false;
    if (out)
        *out = val;
    *pp = end;
    return true;
}

static bool parse_json_u64(const char **pp, uint64_t *out) {
    const char *p = skip_ws(*pp);
    if (!isdigit((unsigned char)*p))
        return false;
    char *end = nullptr;
    errno = 0;
    const unsigned long long val = strtoull(p, &end, 10);
    if (errno != 0 || !end || end == p)
        return false;
    if (out)
        *out = (uint64_t)val;
    *pp = end;
    return true;
}

static bool skip_json_value(const char **pp);

static bool skip_json_object(const char **pp) {
    const char *p = skip_ws(*pp);
    if (*p != '{')
        return false;
    p = skip_ws(p + 1);
    if (*p == '}') {
        *pp = p + 1;
        return true;
    }
    for (;;) {
        if (!parse_json_string(&p, nullptr, 0))
            return false;
        p = skip_ws(p);
        if (*p != ':')
            return false;
        p++;
        if (!skip_json_value(&p))
            return false;
        p = skip_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') {
            *pp = p + 1;
            return true;
        }
        return false;
    }
}

static bool skip_json_array(const char **pp) {
    const char *p = skip_ws(*pp);
    if (*p != '[')
        return false;
    p = skip_ws(p + 1);
    if (*p == ']') {
        *pp = p + 1;
        return true;
    }
    for (;;) {
        if (!skip_json_value(&p))
            return false;
        p = skip_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == ']') {
            *pp = p + 1;
            return true;
        }
        return false;
    }
}

static bool skip_json_value(const char **pp) {
    const char *p = skip_ws(*pp);
    if (*p == '{')
        return skip_json_object(pp);
    if (*p == '[')
        return skip_json_array(pp);
    if (*p == '"')
        return parse_json_string(pp, nullptr, 0);
    if (strncmp(p, "true", 4) == 0) {
        *pp = p + 4;
        return true;
    }
    if (strncmp(p, "false", 5) == 0) {
        *pp = p + 5;
        return true;
    }
    if (strncmp(p, "null", 4) == 0) {
        *pp = p + 4;
        return true;
    }
    return parse_json_number(pp, nullptr);
}

static bool parse_partial_ms_p50(const char **pp, double *out_p50) {
    const char *p = skip_ws(*pp);
    if (*p != '{')
        return false;
    p = skip_ws(p + 1);
    bool got = false;
    if (*p == '}') {
        *pp = p + 1;
        return false;
    }
    for (;;) {
        char key[32];
        if (!parse_json_string(&p, key, sizeof key))
            return false;
        p = skip_ws(p);
        if (*p != ':')
            return false;
        p++;
        if (strcmp(key, "p50") == 0) {
            if (!parse_json_number(&p, out_p50))
                return false;
            got = true;
        } else {
            if (!skip_json_value(&p))
                return false;
        }
        p = skip_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') {
            *pp = p + 1;
            return got;
        }
        return false;
    }
}

static bool parse_gpu_entry(const char **pp, baseline_gpu_entry *entry) {
    *entry = (baseline_gpu_entry){};
    const char *p = skip_ws(*pp);
    if (*p != '{')
        return false;
    p = skip_ws(p + 1);
    bool has_name = false;
    bool has_repaint = false;
    bool has_p50 = false;
    for (;;) {
        char key[64];
        if (!parse_json_string(&p, key, sizeof key))
            return false;
        p = skip_ws(p);
        if (*p != ':')
            return false;
        p++;
        if (strcmp(key, "name") == 0) {
            if (!parse_json_string(&p, entry->name, sizeof entry->name))
                return false;
            has_name = true;
        } else if (strcmp(key, "repaint_px") == 0) {
            if (!parse_json_u64(&p, &entry->repaint_px))
                return false;
            has_repaint = true;
        } else if (strcmp(key, "partial_ms") == 0) {
            if (!parse_partial_ms_p50(&p, &entry->partial_p50))
                return false;
            has_p50 = true;
        } else if (strcmp(key, "speedup_ratio") == 0) {
            if (!parse_json_number(&p, &entry->speedup_ratio))
                return false;
        } else {
            if (!skip_json_value(&p))
                return false;
        }
        p = skip_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') {
            *pp = p + 1;
            return has_name && has_repaint && has_p50;
        }
        return false;
    }
}

static bool parse_baseline_json(const char *json, baseline_report *out) {
    *out = (baseline_report){};
    const char *p = skip_ws(json);
    if (*p != '{')
        return false;
    p = skip_ws(p + 1);
    bool has_schema = false;
    if (*p == '}')
        return false;

    for (;;) {
        char key[64];
        if (!parse_json_string(&p, key, sizeof key))
            return false;
        p = skip_ws(p);
        if (*p != ':')
            return false;
        p++;
        if (strcmp(key, "schema_version") == 0) {
            uint64_t v = 0;
            if (!parse_json_u64(&p, &v))
                return false;
            out->schema_version = (uint32_t)v;
            has_schema = true;
        } else if (strcmp(key, "gpu_scenarios") == 0) {
            p = skip_ws(p);
            if (*p != '[')
                return false;
            p = skip_ws(p + 1);
            if (*p == ']') {
                p++;
            } else {
                for (;;) {
                    if (out->gpu_count >= MAX_SCENARIOS)
                        return false;
                    if (!parse_gpu_entry(&p, &out->gpu[out->gpu_count]))
                        return false;
                    out->gpu_count++;
                    p = skip_ws(p);
                    if (*p == ',') {
                        p++;
                        continue;
                    }
                    if (*p == ']') {
                        p++;
                        break;
                    }
                    return false;
                }
            }
        } else if (strcmp(key, "ui") == 0) {
            p = skip_ws(p);
            if (*p != '{')
                return false;
            p = skip_ws(p + 1);
            bool got_dmg = false;
            bool got_p50 = false;
            for (;;) {
                char uk[64];
                if (!parse_json_string(&p, uk, sizeof uk))
                    return false;
                p = skip_ws(p);
                if (*p != ':')
                    return false;
                p++;
                if (strcmp(uk, "steady_256_damage") == 0) {
                    uint64_t d = 0;
                    if (!parse_json_u64(&p, &d))
                        return false;
                    out->ui_steady_256_damage = (uint32_t)d;
                    got_dmg = true;
                } else if (strcmp(uk, "steady_256_p50_us") == 0) {
                    if (!parse_json_number(&p, &out->ui_steady_256_p50_us))
                        return false;
                    got_p50 = true;
                } else {
                    if (!skip_json_value(&p))
                        return false;
                }
                p = skip_ws(p);
                if (*p == ',') {
                    p++;
                    continue;
                }
                if (*p == '}') {
                    p++;
                    break;
                }
                return false;
            }
            out->has_ui = got_dmg && got_p50;
        } else if (strcmp(key, "text") == 0) {
            p = skip_ws(p);
            if (*p != '{')
                return false;
            p = skip_ws(p + 1);
            bool got_misses = false;
            bool got_p50 = false;
            for (;;) {
                char tk[64];
                if (!parse_json_string(&p, tk, sizeof tk))
                    return false;
                p = skip_ws(p);
                if (*p != ':')
                    return false;
                p++;
                if (strcmp(tk, "warm_cache_misses") == 0) {
                    if (!parse_json_u64(&p, &out->text_warm_cache_misses))
                        return false;
                    got_misses = true;
                } else if (strcmp(tk, "warm_p50_us") == 0) {
                    if (!parse_json_number(&p, &out->text_warm_p50_us))
                        return false;
                    got_p50 = true;
                } else {
                    if (!skip_json_value(&p))
                        return false;
                }
                p = skip_ws(p);
                if (*p == ',') {
                    p++;
                    continue;
                }
                if (*p == '}') {
                    p++;
                    break;
                }
                return false;
            }
            out->has_text = got_misses && got_p50;
        } else {
            if (!skip_json_value(&p))
                return false;
        }
        p = skip_ws(p);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') {
            p = skip_ws(p + 1);
            return has_schema && *p == '\0';
        }
        return false;
    }
}

static bool compare_against_baseline(const suite_report *cur, const baseline_report *base,
                                     bool verbose) {
    if (base->schema_version != SUITE_SCHEMA_VERSION) {
        if (verbose)
            fprintf(stderr, "bench_suite: baseline schema_version=%u (expected %u)\n",
                    base->schema_version, SUITE_SCHEMA_VERSION);
        return false;
    }
    if (base->gpu_count > 0 && cur->gpu_count == 0) {
        if (verbose)
            fprintf(stderr,
                    "bench_suite: baseline contains %u GPU scenarios but current run has no GPU\n",
                    base->gpu_count);
        return false;
    }

    uint32_t overlaps = 0;
    bool work_regressed = false;

    if (verbose)
        printf("\nBaseline Diff (Schema v%u):\n", SUITE_SCHEMA_VERSION);

    for (uint32_t i = 0; i < cur->gpu_count; i++) {
        const gpu_scenario_result *g = &cur->gpu[i];
        for (uint32_t j = 0; j < base->gpu_count; j++) {
            if (strcmp(g->name, base->gpu[j].name) != 0)
                continue;
            overlaps++;
            const bool px_reg = g->repaint_px > base->gpu[j].repaint_px;
            if (px_reg)
                work_regressed = true;
            const double pct =
                (base->gpu[j].partial_p50 > 1e-9)
                    ? ((g->partial_ms.p50 - base->gpu[j].partial_p50) / base->gpu[j].partial_p50) *
                          100.0
                    : 0.0;
            if (verbose) {
                printf("  %-18s repaint_px=%llu (base %llu)  partial_p50=%.3fms (%+.1f%%)  [%s]\n",
                       g->name, (unsigned long long)g->repaint_px,
                       (unsigned long long)base->gpu[j].repaint_px, g->partial_ms.p50, pct,
                       px_reg ? "WORK_REGRESSION" : "OK");
            }
            break;
        }
    }

    if (base->has_ui) {
        overlaps++;
        const bool ui_reg = cur->ui.steady_256_damage > base->ui_steady_256_damage;
        if (ui_reg)
            work_regressed = true;
        const double pct = (base->ui_steady_256_p50_us > 1e-9)
                               ? ((cur->ui.steady_256_us.p50 - base->ui_steady_256_p50_us) /
                                  base->ui_steady_256_p50_us) *
                                     100.0
                               : 0.0;
        if (verbose) {
            printf("  %-18s steady_dmg=%u (base %u)  p50=%.2fus (%+.1f%%)  [%s]\n", "ui_steady_256",
                   cur->ui.steady_256_damage, base->ui_steady_256_damage, cur->ui.steady_256_us.p50,
                   pct, ui_reg ? "WORK_REGRESSION" : "OK");
        }
    }

    if (base->has_text) {
        overlaps++;
        const bool text_reg = cur->text.warm_cache_misses > base->text_warm_cache_misses;
        if (text_reg)
            work_regressed = true;
        const double pct =
            (base->text_warm_p50_us > 1e-9)
                ? ((cur->text.warm_us.p50 - base->text_warm_p50_us) / base->text_warm_p50_us) *
                      100.0
                : 0.0;
        if (verbose) {
            printf("  %-18s warm_misses=%llu (base %llu)  p50=%.2fus (%+.1f%%)  [%s]\n",
                   "text_warm_cache", (unsigned long long)cur->text.warm_cache_misses,
                   (unsigned long long)base->text_warm_cache_misses, cur->text.warm_us.p50, pct,
                   text_reg ? "WORK_REGRESSION" : "OK");
        }
    }

    if (overlaps == 0) {
        if (verbose)
            fprintf(stderr, "bench_suite: baseline has zero overlapping scenarios\n");
        return false;
    }
    if (work_regressed) {
        if (verbose)
            fprintf(stderr, "bench_suite: Layer 1 deterministic work regression detected!\n");
        return false;
    }
    return true;
}

static bool load_and_compare_baseline(const suite_report *cur, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "bench_suite: cannot open OPTICS_PERF_BASELINE=%s: %s\n", path,
                strerror(errno));
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    const long sz = ftell(f);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(f);
        fprintf(stderr, "bench_suite: baseline file size invalid (%ld bytes)\n", sz);
        return false;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    char *buf = malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(f);
        return false;
    }
    const size_t nread = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (nread != (size_t)sz) {
        free(buf);
        return false;
    }
    buf[sz] = '\0';

    baseline_report base = {};
    const bool parsed = parse_baseline_json(buf, &base);
    free(buf);
    if (!parsed) {
        fprintf(stderr, "bench_suite: failed to parse baseline JSON %s\n", path);
        return false;
    }
    return compare_against_baseline(cur, &base, true);
}

/* -------------------------------------------------------------------------- */
/*  Human-Readable Table Printer                                              */
/* -------------------------------------------------------------------------- */

static void print_report(const suite_report *rep) {
    printf("=== Optics Cross-Machine Performance Suite (Schema v%u) ===\n", rep->schema_version);
    printf("Hardware: %s/%s | CPU: %s | Samples: %u | GPU: %s\n\n", rep->platform, rep->arch,
           rep->cpu_model, rep->samples, rep->gpu_available ? "available" : "unavailable");

    if (rep->gpu_available && rep->gpu_count > 0) {
        printf("GPU Partial-vs-Full Damage (1920x1080, ABBA interleaved):\n");
        printf("  %-18s %8s %9s %9s %8s %7s %8s %8s %10s\n", "Scenario", "Repaint%", "Full p50",
               "Part p50", "Part p99", "Speedup", "Jitter", "60Hz%", "Tier");
        for (uint32_t i = 0; i < rep->gpu_count; i++) {
            const gpu_scenario_result *g = &rep->gpu[i];
            printf("  %-18s %7.2f%% %7.3fms %7.3fms %7.3fms %6.2fx %6.2fx %7.1f%% %10s", g->name,
                   g->repaint_ratio * 100.0, g->full_ms.p50, g->partial_ms.p50, g->partial_ms.p99,
                   g->speedup_ratio, g->jitter_ratio, g->budget_60hz_p99_pct, g->achieved_tier);
            if (g->gpu_timestamps)
                printf("  (gpu %.3f/%.3fms)", g->gpu_full_ms, g->gpu_partial_ms);
            printf("\n");
        }
        printf("\n");
    }

    printf("UI Retained-Tree Reconciliation (CPU):\n");
    printf("  steady_16   p50=%7.2fus  p99=%7.2fus  damage_rects=%u\n", rep->ui.steady_16_us.p50,
           rep->ui.steady_16_us.p99, rep->ui.steady_16_damage);
    printf("  steady_256  p50=%7.2fus  p99=%7.2fus  damage_rects=%u\n", rep->ui.steady_256_us.p50,
           rep->ui.steady_256_us.p99, rep->ui.steady_256_damage);
    printf("  mutated_256 p50=%7.2fus  p99=%7.2fus  damage_rects=%u\n", rep->ui.mutated_256_us.p50,
           rep->ui.mutated_256_us.p99, rep->ui.mutated_256_damage);
    printf("  scaling_256_over_16 = %.2fx (ideal linear <= 16.0x)\n\n",
           rep->ui.scaling_256_over_16);

    printf("Text Paragraph Shaping Cache (CPU):\n");
    printf("  cold  p50=%7.2fus  p99=%7.2fus\n", rep->text.cold_us.p50, rep->text.cold_us.p99);
    printf("  warm  p50=%7.2fus  p99=%7.2fus  cache_misses=%llu  speedup=%.2fx\n",
           rep->text.warm_us.p50, rep->text.warm_us.p99,
           (unsigned long long)rep->text.warm_cache_misses, rep->text.cache_speedup_ratio);
}

/* -------------------------------------------------------------------------- */
/*  Self-Test (Verifies Fail-Closed Baseline Gate)                            */
/* -------------------------------------------------------------------------- */

static int run_self_test(void) {
    suite_report cur = {
        .schema_version = SUITE_SCHEMA_VERSION,
        .gpu_available = true,
        .gpu_count = 1,
        .ui = {.steady_256_us = {.p50 = 120.0}, .steady_256_damage = 0},
        .text = {.warm_us = {.p50 = 2.0}, .warm_cache_misses = 0},
    };
    snprintf(cur.gpu[0].name, sizeof cur.gpu[0].name, "S1_small_patch");
    cur.gpu[0].repaint_px = 16384;
    cur.gpu[0].partial_ms.p50 = 0.8;

    /* 1. Valid matching baseline -> PASS */
    const char *good_json =
        "{\"schema_version\":1,\"gpu_scenarios\":[{\"name\":\"S1_small_patch\","
        "\"repaint_px\":16384,\"partial_ms\":{\"p50\":0.75},\"speedup_ratio\":3.1}],"
        "\"ui\":{\"steady_256_damage\":0,\"steady_256_p50_us\":115.0},"
        "\"text\":{\"warm_cache_misses\":0,\"warm_p50_us\":1.9}}";
    baseline_report base = {};
    if (!parse_baseline_json(good_json, &base) || !compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: valid baseline rejected\n");
        return EXIT_FAILURE;
    }

    /* 2. Corrupt JSON -> FAIL */
    if (parse_baseline_json("{corrupt", &base)) {
        fprintf(stderr, "self-test failed: corrupt JSON accepted\n");
        return EXIT_FAILURE;
    }

    /* 3. Wrong schema_version -> FAIL */
    const char *wrong_schema = "{\"schema_version\":99,\"gpu_scenarios\":[]}";
    if (!parse_baseline_json(wrong_schema, &base) || compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: wrong schema_version accepted\n");
        return EXIT_FAILURE;
    }

    /* 4. Zero overlapping scenarios -> FAIL */
    const char *no_overlap = "{\"schema_version\":1,\"gpu_scenarios\":[{\"name\":\"S99_other\","
                             "\"repaint_px\":16384,\"partial_ms\":{\"p50\":0.75}}]}";
    if (!parse_baseline_json(no_overlap, &base) || compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: zero-overlap baseline accepted\n");
        return EXIT_FAILURE;
    }

    /* 5. Layer 1 repaint_px regression (cur 16384 > base 8192) -> FAIL */
    const char *px_regressed =
        "{\"schema_version\":1,\"gpu_scenarios\":[{\"name\":\"S1_small_patch\","
        "\"repaint_px\":8192,\"partial_ms\":{\"p50\":0.75}}]}";
    if (!parse_baseline_json(px_regressed, &base) || compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: Layer 1 repaint_px regression not caught\n");
        return EXIT_FAILURE;
    }

    /* 6. Layer 1 text cache miss regression -> FAIL */
    cur.text.warm_cache_misses = 1;
    if (!parse_baseline_json(good_json, &base) || compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: Layer 1 text cache miss regression not caught\n");
        return EXIT_FAILURE;
    }

    /* 7. Baseline has GPU scenarios while current run silently lost GPU -> FAIL */
    cur.text.warm_cache_misses = 0;
    cur.gpu_available = false;
    cur.gpu_count = 0;
    if (!parse_baseline_json(good_json, &base) || compare_against_baseline(&cur, &base, false)) {
        fprintf(stderr, "self-test failed: missing GPU against GPU baseline not caught\n");
        return EXIT_FAILURE;
    }

    printf("bench_suite --self-test: PASS (7/7)\n");
    return EXIT_SUCCESS;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
        return run_self_test();
    if (argc > 1) {
        fprintf(stderr, "usage: %s [--self-test]\n", argv[0]);
        return EXIT_FAILURE;
    }

    suite_report rep = {
        .schema_version = SUITE_SCHEMA_VERSION,
        .samples = parse_sample_count(),
    };
    detect_hardware(&rep);

    run_gpu_benchmarks(&rep);
    run_ui_benchmarks(&rep);
    run_text_benchmarks(&rep);

    /* Enforce core Layer 1 invariants inside the benchmark binary itself */
    for (uint32_t i = 0; i < rep.gpu_count; i++) {
        if (rep.gpu[i].repaint_px != rep.gpu[i].expected_repaint_px) {
            fprintf(stderr, "bench_suite: %s repainted %llu px (expected %llu px)\n",
                    rep.gpu[i].name, (unsigned long long)rep.gpu[i].repaint_px,
                    (unsigned long long)rep.gpu[i].expected_repaint_px);
            return EXIT_FAILURE;
        }
    }
    if (rep.ui.steady_16_damage != 0 || rep.ui.steady_256_damage != 0) {
        fprintf(stderr, "bench_suite: steady-state UI emitted spurious damage (%u, %u)\n",
                rep.ui.steady_16_damage, rep.ui.steady_256_damage);
        return EXIT_FAILURE;
    }
    if (rep.ui.mutated_256_damage == 0) {
        fprintf(stderr, "bench_suite: mutated UI emitted 0 damage rects\n");
        return EXIT_FAILURE;
    }
    if (rep.text.warm_cache_misses != 0) {
        fprintf(stderr, "bench_suite: warm text cache suffered %llu misses\n",
                (unsigned long long)rep.text.warm_cache_misses);
        return EXIT_FAILURE;
    }

    print_report(&rep);

    /* Compare against OPTICS_PERF_BASELINE before writing OPTICS_PERF_REPORT_JSON
     * so pointing both env vars at the same path compares against the previous
     * file instead of clobbering it first. */
    const char *baseline_path = getenv("OPTICS_PERF_BASELINE");
    bool baseline_ok = true;
    if (baseline_path && baseline_path[0] != '\0')
        baseline_ok = load_and_compare_baseline(&rep, baseline_path);

    const char *report_path = getenv("OPTICS_PERF_REPORT_JSON");
    if (report_path && report_path[0] != '\0') {
        if (!write_report_json(&rep, report_path))
            return EXIT_FAILURE;
        printf("\nWrote Schema v%u JSON report: %s\n", rep.schema_version, report_path);
    }

    return baseline_ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
