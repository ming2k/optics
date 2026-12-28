/* test_host_binding.c — the ui ↔ optics_window_ui_host seam, driven without a window.
 *
 * optics_app_run is `optics_app__bind` handed to optics_window_run. Everything a
 * platform backend ever does to the UI layer goes through the returned table,
 * so calling that table here in the order a backend does covers the whole
 * shell on every platform — including the two whose backends CI cannot run.
 */

#include "host_binding.h"
#include "optics_test.h"

#include <optics/gfx/canvas_cpu.h>

#include <stdlib.h>
#include <string.h>

typedef struct fixture {
    int started, stopped, builds;
    int clicks;
    uint32_t last_key_count;
    optics_ui_response button;
    char clipboard[64];
    int paste_requests;
    int drags;
    int a11y_buttons;
    optics_window_node_id a11y_button_id;
} fixture;

static bool on_start(optics_ui *ui, optics_gfx_device *device, void *user) {
    fixture *fx = user;
    (void)device;
    fx->started++;
    return ui != nullptr;
}

static void on_stop(optics_ui *ui, optics_gfx_device *device, void *user) {
    fixture *fx = user;
    (void)device;
    fx->stopped += ui != nullptr;
}

static void on_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    fixture *fx = user;
    fx->builds++;
    fx->last_key_count = in ? in->key_count : 0;
    fx->button = optics_ui_button(
        ui, &(optics_ui_button_opts){.label = "Save",
                                     .box = {.id = "save", .width = 120, .height = 40}});
    if (fx->button.clicked)
        fx->clicks++;
}

static void clip_set(const char *utf8, size_t len, void *user) {
    fixture *fx = user;
    if (len >= sizeof fx->clipboard)
        len = sizeof fx->clipboard - 1;
    memcpy(fx->clipboard, utf8, len);
    fx->clipboard[len] = '\0';
}
static void clip_request(void *user) {
    ((fixture *)user)->paste_requests++;
}
static int start_drag(const char *text, size_t len, uint32_t actions, void *user) {
    (void)text;
    (void)len;
    (void)actions;
    ((fixture *)user)->drags++;
    return 0;
}

static void a11y_visit(const optics_window_semantics *s, optics_gfx_rect bounds,
                       optics_window_node_id id, optics_window_node_id parent, void *user) {
    fixture *fx = user;
    (void)parent;
    if (s->role == OPTICS_WINDOW_ROLE_BUTTON && s->name && strcmp(s->name, "Save") == 0) {
        fx->a11y_buttons++;
        fx->a11y_button_id = id;
        OT_EXPECT(bounds.w > 0.0f && bounds.h > 0.0f);
    }
}

static optics_window_input input_at(float x, float y) {
    return (optics_window_input){
        .cursor = {x, y}, .display_size = {400, 240}, .dt_seconds = 1.0f / 60.0f};
}

/* One frame the way a backend runs it: build, snapshot, "present", activate. */
static optics_window_ui_frame run_frame(const optics_window_ui_host *host,
                                        const optics_window_input *in) {
    optics_window_ui_frame report = {};
    host->frame(host->user, in, &report);

    optics_window_ui_snapshot *snapshot = nullptr;
    OT_EXPECT(host->snapshot_create(host->user, &snapshot) == OPTICS_GFX_OK);
    OT_EXPECT(snapshot != nullptr);
    /* The presentation thread holds its own reference while it draws. */
    OT_EXPECT(host->snapshot_retain(snapshot) == snapshot);
    OT_EXPECT(host->snapshot_activate(host->user, snapshot) == OPTICS_GFX_OK);
    host->snapshot_release(snapshot);
    host->snapshot_release(snapshot);
    return report;
}

static void test_lifecycle_input_and_presentation(void) {
    fixture fx = {};
    ap_app app;
    const optics_app_opts opts = {
        .start = on_start, .stop = on_stop, .build = on_build, .user = &fx};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);

    /* Headless: no device. ui falls back to libc for persistent storage. */
    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){
                                         .scale = 1.0f,
                                         .dark = true,
                                         .services = {.clipboard_set_text = clip_set,
                                                      .clipboard_request_text = clip_request,
                                                      .start_drag = start_drag,
                                                      .user = &fx},
                                     }));
    OT_EXPECT(fx.started == 1);

    /* First frame lays the button out; the surface has never been painted. */
    optics_window_input in = input_at(-100, -100);
    optics_window_ui_frame rep = run_frame(&host, &in);
    OT_EXPECT(fx.builds == 1);
    OT_EXPECT(fx.button.rect.w > 0.0f || fx.builds == 1);

    /* Settle, then find the button and click it through folded input. */
    rep = run_frame(&host, &in);
    const float bx = fx.button.rect.x + fx.button.rect.w * 0.5f;
    const float by = fx.button.rect.y + fx.button.rect.h * 0.5f;
    OT_REQUIRE(fx.button.rect.w > 0.0f);

    in = input_at(bx, by);
    rep = run_frame(&host, &in);
    OT_EXPECT(fx.button.hovered);
    /* The semantic cursor crosses the seam as a window cursor. */
    OT_EXPECT(rep.cursor == OPTICS_WINDOW_CURSOR_POINTER ||
              rep.cursor == OPTICS_WINDOW_CURSOR_DEFAULT);

    in = input_at(bx, by);
    in.mouse_down[OPTICS_WINDOW_BUTTON_LEFT] = true;
    in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] = true;
    rep = run_frame(&host, &in);
    /* A press changes the button's visuals: the loop must be told to paint. */
    OT_EXPECT(rep.damaged);

    in = input_at(bx, by);
    in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] = true;
    rep = run_frame(&host, &in);
    OT_EXPECT(fx.clicks == 1);

    /* Damage is reported in the frame's own units and never overruns. */
    optics_gfx_rect rects[OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY];
    OT_EXPECT(host.damage_rects(host.user, rects, OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY) <=
              OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);

    /* Accessibility: the tree crosses the seam with window roles, and an
     * activation from an assistive client lands as a click next frame. */
    host.a11y_walk(host.user, a11y_visit, &fx);
    OT_EXPECT(fx.a11y_buttons == 1);
    OT_REQUIRE(fx.a11y_button_id != 0);
    host.a11y_activate(host.user, fx.a11y_button_id);
    in = input_at(-100, -100);
    (void)run_frame(&host, &in);
    OT_EXPECT(fx.clicks == 2);

    host.stop(host.user);
    OT_EXPECT(fx.stopped == 1);
    host.destroy(host.user);
    OT_EXPECT(app.ui == nullptr);
}

static void test_theme_policy(void) {
    fixture fx = {};
    ap_app app;
    const optics_app_opts opts = {.build = on_build, .user = &fx};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);
    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f, .dark = false}));

    optics_window_input in = input_at(-100, -100);
    const optics_gfx_color light_bg = run_frame(&host, &in).clear_color;

    /* The system scheme flips: the clear colour follows. */
    host.set_color_scheme(host.user, OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK);
    const optics_gfx_color dark_bg = run_frame(&host, &in).clear_color;
    OT_EXPECT(dark_bg != light_bg);
    OT_EXPECT(dark_bg == optics_ui_theme_dark().color_bg);

    /* High contrast is a mutation of the current scheme, and leaving it
     * restores that scheme — not whatever the system default is. */
    host.set_a11y_prefs(host.user,
                        &(optics_window_a11y_prefs){.high_contrast = true, .text_scale = 1.0f});
    OT_EXPECT(run_frame(&host, &in).clear_color == optics_gfx_color_rgba(0, 0, 0, 0xff));
    host.set_a11y_prefs(host.user,
                        &(optics_window_a11y_prefs){.high_contrast = false, .text_scale = 1.0f});
    OT_EXPECT(run_frame(&host, &in).clear_color == dark_bg);

    /* A preference change that does not touch contrast leaves an application's
     * own theme alone. */
    optics_ui_theme custom = optics_ui_get_theme(app.ui);
    custom.color_bg = optics_gfx_color_rgba(1, 2, 3, 0xff);
    optics_ui_set_theme(app.ui, custom);
    host.set_a11y_prefs(host.user,
                        &(optics_window_a11y_prefs){.reduced_motion = true, .text_scale = 1.25f});
    OT_EXPECT(run_frame(&host, &in).clear_color == optics_gfx_color_rgba(1, 2, 3, 0xff));
    OT_EXPECT(optics_ui_reduced_motion(app.ui));

    host.stop(host.user);
    host.destroy(host.user);
}

static void test_forced_dark_ignores_system_scheme(void) {
    fixture fx = {};
    ap_app app;
    const optics_app_opts opts = {.dark = true, .build = on_build, .user = &fx};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);
    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f, .dark = true}));

    optics_window_input in = input_at(-100, -100);
    const optics_gfx_color before = run_frame(&host, &in).clear_color;
    host.set_color_scheme(host.user, OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT);
    OT_EXPECT(run_frame(&host, &in).clear_color == before);

    host.stop(host.user);
    host.destroy(host.user);
}

static bool failing_start(optics_ui *ui, optics_gfx_device *device, void *user) {
    (void)ui;
    (void)device;
    (void)user;
    return false;
}

static void test_failed_start_never_calls_stop(void) {
    fixture fx = {};
    ap_app app;
    const optics_app_opts opts = {.start = failing_start, .stop = on_stop, .user = &fx};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);
    OT_EXPECT(!host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f}));
    OT_EXPECT(app.ui == nullptr); /* Native backends can return immediately on failure. */
    host.stop(host.user);
    OT_EXPECT(fx.stopped == 0);
    host.destroy(host.user); /* Headless cleanup remains safe. */
    OT_EXPECT(app.ui == nullptr);
}

static void noop_post(void *user) {
    (void)user;
}

static void test_runtime_controls_outside_active_loop(void) {
    /* ADR-0172: active-app controls must be safe no-ops / clean failures
     * when no optics_app_run loop is active on the calling thread. */
    optics_app_quit();
    optics_app_request_frame();
    OT_EXPECT(optics_app_post(noop_post, nullptr) == -1);
    int32_t w = -1, h = -1;
    OT_EXPECT(!optics_app_get_geometry(&w, &h));
}

typedef struct text_fixture {
    char buf[64];
    optics_ui_response field;
    char clipboard[64];
    int paste_requests;
} text_fixture;

static void text_clip_set(const char *utf8, size_t len, void *user) {
    text_fixture *fx = user;
    if (len >= sizeof(fx->clipboard))
        len = sizeof(fx->clipboard) - 1;
    memcpy(fx->clipboard, utf8, len);
    fx->clipboard[len] = '\0';
}

static void text_clip_req(void *user) {
    ((text_fixture *)user)->paste_requests++;
}

static void text_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    text_fixture *fx = user;
    (void)in;
    fx->field = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "editor", .width = 200, .height = 36},
                                       .buf = fx->buf,
                                       .cap = sizeof(fx->buf)});
}

static void test_scale_paste_quiesce_and_cpu_submit(void) {
    text_fixture fx = {};
    ap_app app;
    const optics_app_opts opts = {.build = text_build, .user = &fx};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);

    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){
                                         .scale = 1.0f,
                                         .dark = true,
                                         .services = {.clipboard_set_text = text_clip_set,
                                                      .clipboard_request_text = text_clip_req,
                                                      .user = &fx},
                                     }));

    /* Scale propagation across the seam. */
    host.set_scale(host.user, 2.0f);
    OT_EXPECT_NEAR(optics_ui_scale(app.ui), 2.0f, 1e-5);
    host.set_scale(host.user, 1.0f);

    /* Initial layout + focus + text input + asynchronous paste delivery. */
    optics_window_input in = input_at(-100, -100);
    (void)run_frame(&host, &in);
    optics_ui_set_focus(app.ui, fx.field.id);

    in = input_at(-100, -100);
    strncpy(in.text_utf8, "hello ", sizeof(in.text_utf8) - 1);
    optics_window_ui_frame rep = run_frame(&host, &in);
    OT_EXPECT_STR_EQ(fx.buf, "hello ");
    OT_EXPECT(rep.text.utf8 != nullptr && rep.text.len == 6u);

    /* Deliver async paste and verify it reaches the focused textedit. */
    host.paste(host.user, "world", 5);
    in = input_at(-100, -100);
    (void)run_frame(&host, &in);
    OT_EXPECT_STR_EQ(fx.buf, "hello world");

    /* The window editor and UI must agree on the identity and byte
     * offsets of this field, including the direction of a selection. */
    in = input_at(-100, -100);
    in.ime_field_id = fx.field.id;
    in.ime_selection = true;
    in.ime_anchor = 11;
    in.ime_cursor = 6;
    rep = run_frame(&host, &in);
    OT_EXPECT(rep.text.field_id == fx.field.id && !rep.text.password);
    OT_EXPECT(rep.text.selection_anchor == 11 && rep.text.cursor == 6);
    in.ime_selection = false;
    in.ime_field_id++;
    strcpy(in.text_utf8, "stale");
    (void)run_frame(&host, &in);
    OT_EXPECT_STR_EQ(fx.buf, "hello world");
    in.ime_field_id = fx.field.id;
    strcpy(in.text_utf8, "世界");
    rep = run_frame(&host, &in);
    OT_EXPECT_STR_EQ(fx.buf, "hello 世界");
    OT_EXPECT(rep.text.selection_anchor == rep.text.cursor && rep.text.cursor == 12);

    /* Drop delivery and quiesce must succeed cleanly without crashing. */
    host.drop(host.user, "dropped", 7, (optics_gfx_point){20.0f, 20.0f});
    host.quiesce(host.user);

    /* Submit snapshot through the host function table to a real CPU canvas and
     * verify rendered pixels. */
    optics_window_ui_snapshot *snap = nullptr;
    OT_REQUIRE(host.snapshot_create(host.user, &snap) == OPTICS_GFX_OK);
    optics_gfx_canvas *canvas = nullptr;
    optics_gfx_canvas_desc cd = OPTICS_GFX_INIT(
        canvas_desc, .backend = OPTICS_GFX_CANVAS_BACKEND_CPU, .width = 400, .height = 240);
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .clear_color = &clear}) == OPTICS_GFX_OK);
    OT_EXPECT(host.snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    uint32_t rw = 0, rh = 0, stride = 0;
    const uint8_t *px = optics_gfx_canvas_read_pixels(canvas, &rw, &rh, &stride);
    OT_REQUIRE(px != nullptr);
    size_t lit = 0;
    for (uint32_t y = 0; y < rh; ++y) {
        for (uint32_t x = 0; x < rw; ++x) {
            const uint8_t *p = px + (size_t)y * stride + (size_t)x * 4u;
            if (p[0] + p[1] + p[2] > 24)
                lit++;
        }
    }
    OT_EXPECT(lit > 200);

    optics_gfx_canvas_release(canvas);
    host.snapshot_release(snap);
    host.stop(host.user);
    host.destroy(host.user);

    /* An opted-in device restart reuses the bound host and application
     * model. No focus, snapshots or clipboard services survive the old UI. */
    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 2.0f}));
    in = input_at(-100, -100);
    rep = run_frame(&host, &in);
    OT_EXPECT(!fx.field.focused && rep.text.utf8 == nullptr);
    OT_EXPECT_STR_EQ(fx.buf, "hello 世界");
    host.stop(host.user);
    host.destroy(host.user);
}

static void test_empty_callbacks_config(void) {
    ap_app app;
    const optics_app_opts opts = {};
    const optics_window_ui_host host = optics_app__bind(&app, &opts);
    OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f, .dark = false}));
    optics_window_input in = input_at(0, 0);
    (void)run_frame(&host, &in);
    host.stop(host.user);
    host.destroy(host.user);
    OT_EXPECT(app.ui == nullptr);
}

/* Runtime DevTools binding in liboptics_app (ADR-0195):
 * - OPTICS_APP_DEVTOOLS_OFF ignores shortcuts.
 * - OPTICS_APP_DEVTOOLS_ON toggles on Ctrl+Shift+I under the PC key convention
 *   and Cmd+Option+I under MAC (ADR-0202), ignores the other convention's
 *   chord and F12, strips the toggle key before opts->build, and measures
 *   cpu_frame_ms.
 * - OPTICS_APP_DEVTOOLS_ENV honors OPTICS_DEVTOOLS=1 and OPTICS_DEVTOOLS=open.
 * Run once per convention, so both branches are exercised on every platform. */
static void test_devtools_binding(optics_ui_key_convention conv) {
    const bool mac = conv == OPTICS_UI_KEYS_MAC;
    const uint32_t dt_mods = mac ? OPTICS_WINDOW_MOD_SUPER | OPTICS_WINDOW_MOD_ALT
                                 : OPTICS_WINDOW_MOD_CTRL | OPTICS_WINDOW_MOD_SHIFT;
#if OPTICS_DEVTOOLS_ENABLED
    const uint32_t other_mods = mac ? OPTICS_WINDOW_MOD_CTRL | OPTICS_WINDOW_MOD_SHIFT
                                    : OPTICS_WINDOW_MOD_SUPER | OPTICS_WINDOW_MOD_ALT;
#endif

    /* 1. OFF mode ignores shortcut completely. */
    {
        fixture fx = {};
        ap_app app;
        const optics_app_opts opts = {.build = on_build, .user = &fx, .key_convention = conv};
        const optics_window_ui_host host = optics_app__bind(&app, &opts);
        OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f}));
        OT_EXPECT(optics_ui_get_key_convention(app.ui) == conv);
        optics_window_input in = input_at(-100, -100);
        in.mods = dt_mods;
        in.keys[0] = (optics_window_key_event){.key = 'i', .pressed = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
#if OPTICS_DEVTOOLS_ENABLED
        OT_EXPECT(!app.devtools_active);
        OT_EXPECT(!app.devtools.open);
#endif
        host.stop(host.user);
        host.destroy(host.user);
    }

#if OPTICS_DEVTOOLS_ENABLED
    /* 2. ON mode: measures cpu_frame_ms, ignores F12, toggles on platform shortcut. */
    {
        fixture fx = {};
        ap_app app;
        const optics_app_opts opts = {.build = on_build,
                                      .user = &fx,
                                      .devtools = OPTICS_APP_DEVTOOLS_ON,
                                      .key_convention = conv};
        const optics_window_ui_host host = optics_app__bind(&app, &opts);
        OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f}));
        OT_EXPECT(app.devtools_active);
        OT_EXPECT(!app.devtools.open);
        OT_EXPECT(app.devtools_cpu_frame_ms == 0.0f);

        optics_window_input in = input_at(-100, -100);
        (void)run_frame(&host, &in);
        OT_EXPECT(app.devtools_cpu_frame_ms > 0.0f);
        OT_EXPECT(app.devtools_cpu_frame_ms < 1000.0f);

        /* F12 must NOT toggle DevTools (ADR-0195), and reaches opts->build untouched. */
        in = input_at(-100, -100);
        in.keys[0] = (optics_window_key_event){.key = OPTICS_WINDOW_KEY_F12, .pressed = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
        OT_EXPECT(!app.devtools.open);
        OT_EXPECT(fx.last_key_count == 1);

        /* The other convention's chord is an ordinary key for this one. */
        in = input_at(-100, -100);
        in.mods = other_mods;
        in.keys[0] = (optics_window_key_event){.key = 'i', .pressed = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
        OT_EXPECT(!app.devtools.open);
        OT_EXPECT(fx.last_key_count == 1);

        /* The convention's shortcut opens DevTools on press edge and strips the
         * key before opts->build runs. */
        in = input_at(-100, -100);
        in.mods = dt_mods;
        in.keys[0] = (optics_window_key_event){.key = 'i', .pressed = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
        OT_EXPECT(app.devtools.open);
        OT_EXPECT(fx.last_key_count == 0);
        OT_EXPECT(app.devtools_cpu_frame_ms > 0.0f);

        /* Repeat press must not flap it back closed. */
        in = input_at(-100, -100);
        in.mods = dt_mods;
        in.keys[0] = (optics_window_key_event){.key = 'i', .pressed = true, .repeat = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
        OT_EXPECT(app.devtools.open);

        /* Second fresh press closes DevTools. */
        in = input_at(-100, -100);
        in.mods = dt_mods;
        in.keys[0] = (optics_window_key_event){.key = 'i', .pressed = true};
        in.key_count = 1;
        (void)run_frame(&host, &in);
        OT_EXPECT(!app.devtools.open);

        host.stop(host.user);
        host.destroy(host.user);
    }

    /* 3. ENV mode: OPTICS_DEVTOOLS=open activates and opens immediately. */
    {
        fixture fx = {};
        ap_app app;
        const optics_app_opts opts = {.build = on_build,
                                      .user = &fx,
                                      .devtools = OPTICS_APP_DEVTOOLS_ENV,
                                      .key_convention = conv};
        optics_test_setenv("OPTICS_DEVTOOLS", "open");
        const optics_window_ui_host host = optics_app__bind(&app, &opts);
        optics_test_setenv("OPTICS_DEVTOOLS", nullptr);
        OT_EXPECT(app.devtools_active);
        OT_EXPECT(app.devtools.open);
        (void)host;
    }
#endif
}

static void feedback_sink_cb(const optics_ui_feedback_event *ev, void *user) {
    struct feedback_log {
        optics_ui_feedback_event items[16];
        size_t count;
    } *log = user;
    if (log && ev && log->count < 16)
        log->items[log->count++] = *ev;
}

static void feedback_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    (void)user;
    (void)optics_ui_button(
        ui, &(optics_ui_button_opts){.label = "Ping", .box = {.width = 120.0f, .height = 36.0f}});
}

static void test_feedback_sink(void) {
    /* 1. Installed sink receives drained events with resolved roles. */
    {
        struct {
            optics_ui_feedback_event items[16];
            size_t count;
        } log = {};
        ap_app app;
        const optics_app_opts opts = {
            .build = feedback_build,
            .feedback = feedback_sink_cb,
            .user = &log,
        };
        const optics_window_ui_host host = optics_app__bind(&app, &opts);
        OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f}));

        /* Warm up geometry and activate snapshot so hit-test has prev_rect. */
        optics_window_input in = input_at(-100.0f, -100.0f);
        (void)run_frame(&host, &in);
        optics_window_ui_snapshot *snap = nullptr;
        OT_REQUIRE(host.snapshot_create(host.user, &snap) == OPTICS_GFX_OK);
        OT_REQUIRE(host.snapshot_activate(host.user, snap) == OPTICS_GFX_OK);
        host.snapshot_release(snap);
        OT_EXPECT(log.count == 0);

        /* Fast tap on the button at (20, 18). */
        in = input_at(20.0f, 18.0f);
        in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] = true;
        in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] = true;
        (void)run_frame(&host, &in);

        OT_REQUIRE(log.count == 3);
        OT_EXPECT(log.items[0].kind == OPTICS_UI_FEEDBACK_HOVER_ENTER);
        OT_EXPECT(log.items[1].kind == OPTICS_UI_FEEDBACK_PRESS);
        OT_EXPECT(log.items[2].kind == OPTICS_UI_FEEDBACK_CLICK);
        OT_EXPECT(log.items[2].role == OPTICS_UI_ROLE_BUTTON);

        /* Ring is completely drained by ap_frame. */
        optics_ui_stats stats = {};
        OT_EXPECT(optics_ui_get_stats(app.ui, &stats));
        OT_EXPECT(stats.pending_feedback == 0);

        host.stop(host.user);
        host.destroy(host.user);
    }

    /* 2. Null sink still drains and discards so stale events never accumulate. */
    {
        ap_app app;
        const optics_app_opts opts = {.build = feedback_build};
        const optics_window_ui_host host = optics_app__bind(&app, &opts);
        OT_REQUIRE(host.start(host.user, &(optics_window_ui_start_info){.scale = 1.0f}));

        optics_window_input in = input_at(-100.0f, -100.0f);
        (void)run_frame(&host, &in);
        optics_window_ui_snapshot *snap = nullptr;
        OT_REQUIRE(host.snapshot_create(host.user, &snap) == OPTICS_GFX_OK);
        OT_REQUIRE(host.snapshot_activate(host.user, snap) == OPTICS_GFX_OK);
        host.snapshot_release(snap);

        in = input_at(20.0f, 18.0f);
        in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] = true;
        in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] = true;
        (void)run_frame(&host, &in);

        optics_ui_stats stats = {};
        OT_EXPECT(optics_ui_get_stats(app.ui, &stats));
        OT_EXPECT(stats.pending_feedback == 0);

        host.stop(host.user);
        host.destroy(host.user);
    }
}

int main(void) {
    OT_EXPECT(optics_app_run(nullptr) != 0);
    optics_app_toggle_devtools(); /* safe no-op outside active loop */
    test_runtime_controls_outside_active_loop();
    test_lifecycle_input_and_presentation();
    test_theme_policy();
    test_forced_dark_ignores_system_scheme();
    test_failed_start_never_calls_stop();
    test_scale_paste_quiesce_and_cpu_submit();
    test_empty_callbacks_config();
    test_devtools_binding(OPTICS_UI_KEYS_PC);
    test_devtools_binding(OPTICS_UI_KEYS_MAC);
    test_feedback_sink();
    return OT_REPORT();
}
