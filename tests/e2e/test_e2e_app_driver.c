/*
 * test_e2e_app_driver.c — public-API semantic automation E2E over optics_app_headless.
 *
 * Drives a real optics_app_opts application purely through public headers
 * (<optics/optics.h>) and the Playwright-style semantic UI driver:
 *   - zero OS window, zero sway, zero hardcoded widget coordinates;
 *   - verifies start/build/record/on_event/stop lifecycle;
 *   - verifies semantic click, checkbox toggle, text commit, a11y_activate,
 *     keyboard shortcut interception, resize + HiDPI scale 2.0, pixel-level
 *     diffs inside widget bounds, and optics_app_quit().
 */

#include "optics_test.h"
#include "ui_driver.h"

#include <optics/optics.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#endif

typedef struct demo_app {
    bool started;
    bool stopped;
    int apply_count;
    bool dark_accents;
    char project_name[64];
    int32_t observed_w;
    int32_t observed_h;
    uint32_t events_seen;
    bool event_saw_dark;
    bool shortcut_fired;
} demo_app;

static bool on_start(optics_ui *ui, optics_gfx_device *device, void *user) {
    (void)ui;
    (void)device;
    demo_app *st = user;
    st->started = true;
    return true;
}

static void on_stop(optics_ui *ui, optics_gfx_device *device, void *user) {
    (void)ui;
    (void)device;
    demo_app *st = user;
    st->stopped = true;
}

static optics_window_event_disposition on_event(optics_window_event *ev, void *user) {
    demo_app *st = user;
    st->events_seen++;
    if (optics_app_prefers_dark())
        st->event_saw_dark = true;
    if (ev->type == OPTICS_WINDOW_EVENT_KEY && ev->keyboard.pressed && ev->keyboard.key == 's' &&
        (ev->keyboard.mods & OPTICS_WINDOW_MOD_CTRL) != 0) {
        st->shortcut_fired = true;
        return OPTICS_WINDOW_EVENT_DROP;
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

static void on_record(optics_gfx_encoder *enc, float scale, void *user) {
    (void)user;
    optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){.sx = scale, .sy = scale});
    optics_gfx_geometry bar = optics_gfx_geom_rect((optics_gfx_rect){0.0f, 0.0f, 480.0f, 8.0f});
    optics_gfx_brush brush = optics_gfx_brush_solid(optics_gfx_color_rgba(40, 120, 220, 255));
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &bar, .brush = &brush});
}

static void on_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    demo_app *st = user;
    (void)optics_app_get_geometry(&st->observed_w, &st->observed_h);

    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Optics Semantic E2E"});
    optics_ui_row_begin(ui, nullptr);
    if (optics_ui_button(ui, &(optics_ui_button_opts){.box = {.id = "apply"}, .label = "Apply"})
            .clicked) {
        st->apply_count++;
    }
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "dark_accents"},
                                                      .label = "Dark accents",
                                                      .value = &st->dark_accents});
    if (optics_ui_button(ui, &(optics_ui_button_opts){.box = {.id = "quit"}, .label = "Quit"})
            .clicked) {
        optics_app_quit();
    }
    optics_ui_row_end(ui);

    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "project"},
                                                      .buf = st->project_name,
                                                      .cap = sizeof st->project_name,
                                                      .placeholder = "Project name"});
}

static void on_posted_job(void *user) {
    int *counter = user;
    (*counter) += 10;
}

typedef struct seam_counter {
    uint32_t seen;
    uint64_t last_seq;
} seam_counter;

static optics_window_event_disposition count_event_seam(optics_window_event *ev, void *user) {
    seam_counter *sc = user;
    sc->seen++;
    sc->last_seq = ev->sequence;
    return OPTICS_WINDOW_EVENT_PASS;
}

static void noop_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    (void)user;
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Isolated"});
}

static void test_concurrent_seams_and_post_queue(void) {
    seam_counter sc_a = {};
    seam_counter sc_b = {};
    optics_driver drv_a = {};
    optics_driver drv_b = {};

    optics_app_headless_opts opts_a = {
        .app =
            {
                .title = "Session A",
                .width = 200,
                .height = 120,
                .on_event = count_event_seam,
                .build = noop_build,
                .user = &sc_a,
            },
    };
    optics_app_headless_opts opts_b = {
        .app =
            {
                .title = "Session B",
                .width = 200,
                .height = 120,
                .on_event = count_event_seam,
                .build = noop_build,
                .user = &sc_b,
            },
    };

    OT_REQUIRE(optics_driver_open(&drv_a, &opts_a) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_driver_open(&drv_b, &opts_b) == OPTICS_GFX_OK);

    /* Events pushed to A must only hit A's seam, never B's, with independent sequences. */
    OT_REQUIRE(optics_driver_press_key(&drv_a, 'a', 0u) == OPTICS_GFX_OK);
    OT_EXPECT(sc_a.seen == 2u && sc_a.last_seq == 2u);
    OT_EXPECT(sc_b.seen == 0u);

    OT_REQUIRE(optics_driver_press_key(&drv_b, 'b', 0u) == OPTICS_GFX_OK);
    OT_EXPECT(sc_b.seen == 2u && sc_b.last_seq == 2u);
    OT_EXPECT(sc_a.seen == 2u);

    /* Destroying B must NOT clear A's event seam. */
    optics_driver_close(&drv_b);
    OT_REQUIRE(optics_driver_press_key(&drv_a, 'c', 0u) == OPTICS_GFX_OK);
    OT_EXPECT(sc_a.seen == 4u && sc_a.last_seq == 4u);

    /* Main-thread post queue drains on next step and fails cleanly after close. */
    int posted_val = 0;
    OT_EXPECT(optics_app_post(on_posted_job, &posted_val) == 0);
    OT_EXPECT(posted_val == 0);
    OT_REQUIRE(optics_driver_step(&drv_a, 0.0f) == OPTICS_GFX_OK);
    OT_EXPECT(posted_val == 10);

    optics_driver_close(&drv_a);
    OT_EXPECT(optics_app_post(on_posted_job, &posted_val) == -1);
}

static bool failing_start(optics_ui *ui, optics_gfx_device *device, void *user) {
    (void)ui;
    (void)device;
    (void)user;
    return false;
}

static void test_create_failure_and_nonfinite_resilience(void) {
    /* 1. Start callback failure must unwind cleanly without leaking or poisoning TLS. */
    optics_app_headless *failed = nullptr;
    optics_app_headless_opts bad_start = {
        .app =
            {
                .title = "Fail Start",
                .width = 160,
                .height = 120,
                .start = failing_start,
                .build = noop_build,
            },
    };
    OT_EXPECT(optics_app_headless_create(&bad_start, &failed) != OPTICS_GFX_OK);
    OT_EXPECT(failed == nullptr);
    int posted = 0;
    OT_EXPECT(optics_app_post(on_posted_job, &posted) == -1);

    /* 2. Non-finite scale / dt must fall back safely without UB. */
    optics_app_headless *app = nullptr;
    optics_app_headless_opts inf_opts = {
        .app =
            {
                .title = "Non-Finite Guard",
                .width = 200,
                .height = 100,
                .build = noop_build,
            },
        .scale = INFINITY,
    };
    OT_REQUIRE(optics_app_headless_create(&inf_opts, &app) == OPTICS_GFX_OK);
    optics_window_headless *win = optics_app_headless_window(app);
    uint32_t pw = 0u, ph = 0u;
    OT_REQUIRE(optics_window_headless_pixel_size(win, &pw, &ph));
    OT_EXPECT(pw == 200u && ph == 100u);

    optics_window_event bad_scale = {
        .type = OPTICS_WINDOW_EVENT_SCALE,
        .scale = {.scale = NAN},
    };
    OT_EXPECT(optics_window_headless_push_event(win, &bad_scale));
    OT_REQUIRE(optics_app_headless_step(app, INFINITY) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_app_headless_step(app, NAN) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_window_headless_pixel_size(win, &pw, &ph));
    OT_EXPECT(pw == 200u && ph == 100u);
    optics_app_headless_destroy(app);
}

#if defined(__unix__) || defined(__APPLE__)
typedef struct mt_worker_ctx {
    bool dark;
    bool dark_mismatch;
    bool failed;
    int posted_sum;
} mt_worker_ctx;

static void mt_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    mt_worker_ctx *ctx = user;
    if (optics_app_prefers_dark() != ctx->dark)
        ctx->dark_mismatch = true;
    optics_ui_label(ui, &(optics_ui_label_opts){.text = ctx->dark ? "Dark" : "Light"});
}

static void *mt_headless_worker(void *arg) {
    mt_worker_ctx *ctx = arg;
    for (int iter = 0; iter < 8; ++iter) {
        optics_app_headless *app = nullptr;
        optics_app_headless_opts opts = {
            .app =
                {
                    .title = "MT Headless",
                    .width = 160,
                    .height = 100,
                    .dark = ctx->dark,
                    .build = mt_build,
                    .user = ctx,
                },
        };
        if (optics_app_headless_create(&opts, &app) != OPTICS_GFX_OK) {
            ctx->failed = true;
            return nullptr;
        }
        if (optics_app_post(on_posted_job, &ctx->posted_sum) != 0)
            ctx->failed = true;
        if (optics_app_headless_step(app, 1.0f / 60.0f) != OPTICS_GFX_OK)
            ctx->failed = true;
        optics_app_headless_destroy(app);
    }
    return nullptr;
}

static void test_multithreaded_headless_isolation(void) {
    enum : uint32_t { THREADS = 4 };
    pthread_t threads[THREADS];
    mt_worker_ctx ctx[THREADS] = {};
    for (uint32_t i = 0; i < THREADS; ++i) {
        ctx[i].dark = (i & 1u) != 0u;
        OT_REQUIRE(pthread_create(&threads[i], nullptr, mt_headless_worker, &ctx[i]) == 0);
    }
    for (uint32_t i = 0; i < THREADS; ++i) {
        OT_REQUIRE(pthread_join(threads[i], nullptr) == 0);
        OT_EXPECT(!ctx[i].failed);
        OT_EXPECT(!ctx[i].dark_mismatch);
        OT_EXPECT(ctx[i].posted_sum == 80);
    }
}
#endif

static void capture_keys(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)ui;
    *(optics_ui_input *)user = *in;
}

static void test_keyboard_levels(void) {
    optics_ui_input seen = {};
    optics_app_headless *app = nullptr;
    optics_app_headless_opts opts = {
        .app = {.width = 160, .height = 120, .build = capture_keys, .user = &seen}};
    OT_REQUIRE(optics_app_headless_create(&opts, &app) == OPTICS_GFX_OK);
    optics_window_headless *win = optics_app_headless_window(app);
    for (int pass = 0; pass < 2; ++pass) {
        for (int key = 'a'; key <= 'z'; ++key) {
            optics_window_event ev = {
                .type = OPTICS_WINDOW_EVENT_KEY,
                .keyboard = {.key = key, .pressed = pass == 0, .mods = OPTICS_WINDOW_MOD_SUPER}};
            OT_REQUIRE(optics_window_headless_push_event(win, &ev));
        }
        OT_REQUIRE(optics_app_headless_step(app, 0.016f) == OPTICS_GFX_OK);
        OT_EXPECT(seen.key_count == OPTICS_UI_INPUT_MAX_KEYS && seen.key_state.overflowed);
        for (int key = 'a'; key <= 'z'; ++key)
            OT_EXPECT(optics_ui_input_key_down(&seen, key) == (pass == 0));
        OT_REQUIRE(optics_app_headless_step(app, 0.016f) == OPTICS_GFX_OK);
        OT_EXPECT(!seen.key_state.overflowed && seen.key_count == 0);
        OT_EXPECT(optics_ui_input_key_down(&seen, 'z') == (pass == 0));
    }
    optics_window_event down = {
        .type = OPTICS_WINDOW_EVENT_KEY,
        .keyboard = {.key = 'x', .pressed = true, .mods = OPTICS_WINDOW_MOD_CTRL}};
    OT_REQUIRE(optics_window_headless_push_event(win, &down));
    OT_REQUIRE(optics_window_headless_push_event(
        win,
        &(optics_window_event){.type = OPTICS_WINDOW_EVENT_FOCUS, .focus = {.focused = false}}));
    OT_REQUIRE(optics_app_headless_step(app, 0.016f) == OPTICS_GFX_OK);
    OT_EXPECT(!optics_ui_input_key_down(&seen, 'x') && seen.mods == 0);
    optics_app_headless_destroy(app);
}

int main(void) {
    test_keyboard_levels();
    demo_app st = {};
    optics_app_headless_opts opts = {
        .app =
            {
                .title = "Optics Semantic E2E",
                .width = 480,
                .height = 320,
                .dark = true,
                .on_event = on_event,
                .start = on_start,
                .stop = on_stop,
                .build = on_build,
                .record = on_record,
                .user = &st,
            },
    };

    optics_driver drv = {};
    OT_REQUIRE(optics_driver_open(&drv, &opts) == OPTICS_GFX_OK);
    OT_EXPECT(st.started);
    OT_EXPECT(!st.stopped);
    OT_EXPECT(st.observed_w == 480 && st.observed_h == 320);
    OT_EXPECT(optics_driver_a11y_count(&drv) >= 4u);

    optics_driver_node checkbox_node = {};
    optics_driver_node field_node = {};
    OT_REQUIRE(
        optics_driver_find(&drv, OPTICS_WINDOW_ROLE_CHECKBOX, "Dark accents", &checkbox_node));
    OT_REQUIRE(optics_driver_find(&drv, OPTICS_WINDOW_ROLE_TEXTFIELD, nullptr, &field_node));
    OT_EXPECT((checkbox_node.flags & OPTICS_WINDOW_A11Y_CHECKED) == 0u);

    uint8_t *before_px = nullptr;
    uint32_t w = 0u, h = 0u;
    OT_REQUIRE(optics_driver_capture_alloc(&drv, &before_px, &w, &h) == OPTICS_GFX_OK);
    OT_EXPECT(w == 480u && h == 320u);

    /* 1. Semantic button click */
    OT_REQUIRE(optics_driver_click(&drv, OPTICS_WINDOW_ROLE_BUTTON, "Apply") == OPTICS_GFX_OK);
    OT_EXPECT(st.apply_count == 1);

    /* 2. Semantic checkbox toggle */
    OT_REQUIRE(optics_driver_click(&drv, OPTICS_WINDOW_ROLE_CHECKBOX, "Dark accents") ==
               OPTICS_GFX_OK);
    OT_EXPECT(st.dark_accents);
    OT_REQUIRE(
        optics_driver_find(&drv, OPTICS_WINDOW_ROLE_CHECKBOX, "Dark accents", &checkbox_node));
    OT_EXPECT((checkbox_node.flags & OPTICS_WINDOW_A11Y_CHECKED) != 0u);

    /* 3. Semantic text entry */
    OT_REQUIRE(optics_driver_type_into(&drv, OPTICS_WINDOW_ROLE_TEXTFIELD, nullptr, "optics-e2e") ==
               OPTICS_GFX_OK);
    OT_EXPECT_STR_EQ(st.project_name, "optics-e2e");
    OT_REQUIRE(optics_driver_find(&drv, OPTICS_WINDOW_ROLE_TEXTFIELD, nullptr, &field_node));
    OT_EXPECT_STR_EQ(field_node.value, "optics-e2e");

    /* 4. Pixel-level verification inside checkbox and textedit bounds */
    uint8_t *after_px = nullptr;
    OT_REQUIRE(optics_driver_capture_alloc(&drv, &after_px, &w, &h) == OPTICS_GFX_OK);
    OT_EXPECT(optics_driver_diff_rect(&drv, before_px, after_px, checkbox_node.bounds, 16) > 10u);
    OT_EXPECT(optics_driver_diff_rect(&drv, before_px, after_px, field_node.bounds, 16) > 10u);
    free(before_px);
    free(after_px);

    /* 5. Accessibility activation verb (coordinate-free) */
    OT_REQUIRE(optics_driver_activate(&drv, OPTICS_WINDOW_ROLE_BUTTON, "Apply") == OPTICS_GFX_OK);
    OT_EXPECT(st.apply_count == 2);

    /* 6. Pre-fold shortcut interception via on_event (with active app context bound) */
    OT_REQUIRE(optics_driver_press_key(&drv, 's', OPTICS_WINDOW_MOD_CTRL) == OPTICS_GFX_OK);
    OT_EXPECT(st.shortcut_fired);
    OT_EXPECT(st.events_seen > 0u);
    OT_EXPECT(st.event_saw_dark);

    /* 7. Resize + HiDPI scale 2.0 */
    OT_REQUIRE(optics_driver_resize(&drv, 640u, 400u) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_driver_set_scale(&drv, 2.0f) == OPTICS_GFX_OK);
    OT_EXPECT(st.observed_w == 640 && st.observed_h == 400);
    OT_EXPECT(optics_window_headless_pixel_size(drv.win, &w, &h));
    OT_EXPECT(w == 1280u && h == 800u);

    /* 8. Quit button invokes optics_app_quit() */
    OT_EXPECT(!optics_window_headless_is_closed(drv.win));
    OT_REQUIRE(optics_driver_click(&drv, OPTICS_WINDOW_ROLE_BUTTON, "Quit") == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_is_closed(drv.win));

    optics_driver_close(&drv);
    OT_EXPECT(st.stopped);

    /* 9. Concurrent headless sessions + post_to_main_thread isolation */
    test_concurrent_seams_and_post_queue();

    /* 10. Create failure cleanup & non-finite scale/dt resilience */
    test_create_failure_and_nonfinite_resilience();

#if defined(__unix__) || defined(__APPLE__)
    /* 11. Multi-threaded headless TLS isolation (verified under TSan) */
    test_multithreaded_headless_isolation();
#endif
    return OT_REPORT();
}
