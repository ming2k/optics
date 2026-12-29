/* NativeActivity's glue owns the OS callbacks. android_main runs the window
 * loop on the glue looper and must keep pumping it until APP_CMD_DESTROY,
 * even if device initialization failed or the host requested a close. */
#include "a11y/a11y_prefs_internal.h"
#include "android/a11y_prefs.h"
#include "android/accessibility.h"
#include "android/clipboard.h"
#include "android/ime.h"
#include "android/keyboard.h"
#include "android/presenter.h"
#include "android/recovery.h"
#include "android/services.h"
#include "android/touch.h"
#include "frame/display_pacer.h"
#include "input/event_internal.h"
#include "input/platform_input.h"
#include "platform_internal.h"
#include "platform_wakeup.h"
#include "ui_host.h"
#include <optics/window/a11y.h>
#include <stdlib.h>
#include <string.h>

#include <optics/window/android.h>
#include <optics/window/state.h>

#include <android/choreographer.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <limits.h>
#include <math.h>

typedef struct android_window {
    struct android_app *app;
    optics_window_android_opts binding;
    android_recovery recovery;
    android_presenter presenter;
    AChoreographer *clock;
    optics_window_pacer pacer;
    optics_window_accum input;
    optics_gfx_point size;
    float scale;
    android_contacts contacts;
    android_keyboard keyboard;
    android_clipboard clipboard;
    ARect content;
    bool ui_started, started, closing, failed;
    bool resumed, focused, drawable, resize, repaint, input_changed;
    bool animate, skip, unchanged, pulse_pending;
    int64_t pulse_ns, last_ns, wake_ns;
} android_window;

static thread_local optics_window_android_opts bound;
static atomic_flag running = ATOMIC_FLAG_INIT;
static thread_local android_window *active;

/* The wakeup queue invokes kicks outside its lock. A delayed kick must
 * never dereference a looper after its android_main has returned. */
static pthread_mutex_t wake_lock = PTHREAD_MUTEX_INITIALIZER;
static ALooper *wake_looper;

static void kick(void *user) {
    pthread_mutex_lock(&wake_lock);
    if (wake_looper)
        ALooper_wake(wake_looper);
    pthread_mutex_unlock(&wake_lock);
}

bool android_services_wake(void) {
    android_window *w = active;
    if (!w || !w->ui_started || !w->focused || !w->resumed || !w->drawable || w->closing)
        return false;
    w->input_changed = w->repaint = true;
    return true;
}

void optics_window_android_bind(const optics_window_android_opts *opts) {
    bound = opts ? *opts : (optics_window_android_opts){};
}

bool optics_window_android_content_rect(optics_gfx_rect *out) {
    if (!out || !active || !active->drawable || !active->presenter.surface || active->scale <= 0)
        return false;
    const ARect rect = active->content;
    const float x = fmaxf(0.0f, (float)rect.left / active->scale);
    const float y = fmaxf(0.0f, (float)rect.top / active->scale);
    const float right = fminf(active->size.x, (float)rect.right / active->scale);
    const float bottom = fminf(active->size.y, (float)rect.bottom / active->scale);
    if (right <= x || bottom <= y)
        return false;
    *out = (optics_gfx_rect){x, y, right - x, bottom - y};
    return true;
}

void optics_window_request_animation_frame_android(void) {
    if (active)
        active->animate = true;
}

void optics_window_schedule_wake_ms_android(uint32_t delay_ms) {
    if (active)
        active->wake_ns =
            optics_window_wake_merge(active->wake_ns, optics_window_now_ns(), delay_ms);
}

void optics_window_record_mark_static_android(void) {
    if (active)
        active->unchanged = true;
}

void optics_window_request_frame_skip_render_android(void) {
    if (active)
        active->animate = active->skip = true;
}

void optics_window_close(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__close();
    } else if (active && !active->closing) {
        active->closing = true;
        ANativeActivity_finish(active->app->activity);
    }
}

bool optics_window_get_geometry(int32_t *width, int32_t *height) {
    if (optics_window_headless__active())
        return optics_window_headless__get_geometry(width, height);
    if (!active || !active->presenter.surface)
        return false;
    if (width)
        *width = (int32_t)ceilf(active->size.x);
    if (height)
        *height = (int32_t)ceilf(active->size.y);
    return true;
}

optics_window_state optics_window_get_state(void) {
    return (optics_window_state){.activated = active && active->focused};
}

optics_window_color_scheme optics_window_query_system_color_scheme(void) {
    if (!active)
        return OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
    switch (AConfiguration_getUiModeNight(active->app->config)) {
    case ACONFIGURATION_UI_MODE_NIGHT_YES:
        return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
    case ACONFIGURATION_UI_MODE_NIGHT_NO:
        return OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
    default:
        return OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
    }
}

bool optics_window_system_prefers_dark(void) {
    return optics_window_query_system_color_scheme() != OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
}

size_t optics_window_query_system_locale(char *out, size_t capacity) {
    if (!active || !out || capacity < 3)
        return 0;
    AConfiguration_getLanguage(active->app->config, out);
    out[2] = '\0';
    if (!out[0])
        return 0;
    if (capacity >= 6) {
        AConfiguration_getCountry(active->app->config, out + 3);
        if (out[3]) {
            out[2] = '-';
            out[5] = '\0';
            return 5;
        }
    }
    return 2;
}

static void log_message(optics_gfx_log_level level, const char *file, int line, const char *fmt,
                        const char *msg, void *user) {
    const int priority = level == OPTICS_GFX_LOG_ERROR  ? ANDROID_LOG_ERROR
                         : level == OPTICS_GFX_LOG_WARN ? ANDROID_LOG_WARN
                         : level == OPTICS_GFX_LOG_INFO ? ANDROID_LOG_INFO
                                                        : ANDROID_LOG_DEBUG;
    __android_log_print(priority, "Optics", "%s:%d %s", file ? file : "gfx", line, msg ? msg : "");
}

void android_log_failure(const char *stage, optics_gfx_result r) {
    if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
        __android_log_print(ANDROID_LOG_DEBUG, "Optics", "%s requested swapchain resize", stage);
        return;
    }
    optics_gfx_error_info error = {};
    optics_gfx_get_last_error(&error);
    const bool retry = r == OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST || r == OPTICS_GFX_ERROR_TIMEOUT;
    __android_log_print(retry ? ANDROID_LOG_WARN : ANDROID_LOG_ERROR, "Optics",
                        "%s failed (%s) %s %s backend=%d", stage, optics_gfx_result_string(r),
                        error.function ? error.function : "", error.message ? error.message : "",
                        error.backend_code);
}

static float density(const android_window *w) {
    const int dpi = AConfiguration_getDensity(w->app->config);
    return dpi > 0 && dpi < ACONFIGURATION_DENSITY_ANY ? (float)dpi / ACONFIGURATION_DENSITY_MEDIUM
                                                       : 1.0f;
}

static void detach(android_window *w) {
    android_presenter *p = &w->presenter;
    if (!p->surface)
        return;
    android_presenter_stop(p);
    const optics_gfx_result idle = optics_gfx_device_wait_idle(p->device);
    optics_gfx_canvas_release(p->canvas);
    p->canvas = nullptr;
    optics_gfx_surface_release(p->surface);
    p->surface = nullptr;
    if (idle == OPTICS_GFX_ERROR_DEVICE_LOST ||
        atomic_load(&p->error) == OPTICS_GFX_ERROR_DEVICE_LOST)
        atomic_store(&p->error, OPTICS_GFX_ERROR_DEVICE_LOST);
    else
        atomic_store(&p->error, OPTICS_GFX_OK);
    __android_log_print(ANDROID_LOG_INFO, "Optics", "surface detached generation=%u",
                        p->generation);
}

static void shutdown_device(android_window *w) {
    android_presenter *p = &w->presenter;
    const optics_window_opts *cfg = p->opts;
    detach(w);
    if (w->started && cfg->stop)
        cfg->stop(p->device, cfg->user);
    if (w->ui_started) {
        optics_window__ui_stop(cfg->ui);
        (void)optics_gfx_device_wait_idle(p->device);
        optics_window__ui_destroy(cfg->ui);
    }
    w->started = w->ui_started = false;
    if (p->device)
        optics_gfx_device_release(p->device);
    p->device = nullptr;
    atomic_store(&p->error, OPTICS_GFX_OK);
}

static void update_geometry(android_window *w) {
    const android_presenter *p = &w->presenter;
    const optics_window_opts *cfg = p->opts;
    const bool swapped = p->info.rotation == OPTICS_GFX_SURFACE_ROTATION_90 ||
                         p->info.rotation == OPTICS_GFX_SURFACE_ROTATION_270;
    const float scale = density(w);
    w->size.x = (float)(swapped ? p->info.height : p->info.width) / scale;
    w->size.y = (float)(swapped ? p->info.width : p->info.height) / scale;
    if (w->scale != scale) {
        w->scale = scale;
        optics_window_emit_scale(scale);
        if (w->ui_started)
            optics_window__ui_set_scale(cfg->ui, scale);
    }
    optics_window_emit_resize((uint32_t)ceilf(w->size.x), (uint32_t)ceilf(w->size.y));
}

static optics_gfx_result configure(android_window *w, uint32_t width, uint32_t height) {
    android_presenter *p = &w->presenter;
    const optics_window_opts *cfg = p->opts;
    if (!p->device) {
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.presentation = OPTICS_GFX_NATIVE_SURFACE_ANDROID;
        desc.log = log_message;
        desc.validation = OPTICS_GFX_VALIDATION_AUTO;
        const optics_gfx_result r = optics_gfx_device_create(&desc, &p->device);
        if (r != OPTICS_GFX_OK)
            return r;
    }
    if (!p->surface) {
        optics_gfx_surface_native_desc native = OPTICS_GFX_SURFACE_NATIVE_DESC_INIT;
        native.kind = OPTICS_GFX_NATIVE_SURFACE_ANDROID;
        native.handle_a = w->app->window;
        optics_gfx_surface_desc surface = OPTICS_GFX_SURFACE_DESC_INIT;
        surface.next = &native;
        surface.width = width;
        surface.height = height;
        surface.vsync = true;
        const optics_gfx_result r = optics_gfx_surface_create(p->device, &surface, &p->surface);
        if (r != OPTICS_GFX_OK)
            return r;
        optics_gfx_canvas_desc canvas = OPTICS_GFX_CANVAS_DESC_INIT;
        canvas.surface = p->surface;
        const optics_gfx_result cr = optics_gfx_canvas_create(&canvas, &p->canvas);
        if (cr != OPTICS_GFX_OK) {
            detach(w);
            return cr;
        }
    } else {
        android_presenter_stop(p);
        const optics_gfx_result r = optics_gfx_surface_resize(p->surface, width, height);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    ++p->generation;
    optics_gfx_surface_get_info(p->surface, &p->info);
    update_geometry(w);
    __android_log_print(ANDROID_LOG_INFO, "Optics",
                        "surface attached generation=%u extent=%ux%u rotation=%u scale=%.3f",
                        p->generation, p->info.width, p->info.height, 90u * p->info.rotation,
                        w->scale);
    if (!w->started) {
        const optics_window_ui_start_info info = {
            .device = p->device,
            .scale = w->scale,
            .dark = cfg->dark || optics_window_system_prefers_dark(),
            .services = android_clipboard_services(&w->clipboard, w->app->activity),
        };
        w->ui_started = optics_window__ui_start(cfg->ui, &info);
        if (!w->ui_started || (cfg->start && !cfg->start(p->device, cfg->user)))
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        const optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
        optics_window__ui_set_a11y_prefs(cfg->ui, &prefs);
        w->started = true;
    }
    android_presenter_start(p);
    w->resize = false;
    w->repaint = true;
    return OPTICS_GFX_OK;
}

static void cancel_touch(android_window *w) {
    if (w->contacts.count) {
        android_cancel_contacts(&w->contacts, &w->input);
        w->input_changed = true;
    }
}

static void cancel_input(android_window *w) {
    cancel_touch(w);
    android_ime_cancel();
    optics_window_android_keyboard_reset(&w->keyboard);
    android_discard_input(&w->input);
    w->clipboard.allow = w->clipboard.pending = false;
}

static optics_window_pointer_kind android_motion_pointer_kind(const AInputEvent *event,
                                                              size_t index) {
    switch (AMotionEvent_getToolType(event, index)) {
    case AMOTION_EVENT_TOOL_TYPE_STYLUS:
    case AMOTION_EVENT_TOOL_TYPE_ERASER:
        return OPTICS_WINDOW_POINTER_PEN;
    case AMOTION_EVENT_TOOL_TYPE_MOUSE:
        return OPTICS_WINDOW_POINTER_MOUSE;
    default:
        return OPTICS_WINDOW_POINTER_TOUCH;
    }
}

static int32_t input(struct android_app *app, AInputEvent *event) {
    android_window *w = active;
    if (!w->focused || !w->resumed || !w->drawable || w->closing)
        return 0;
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY) {
        const bool handled =
            optics_window_android_key(&w->keyboard, &w->input, app->activity, event);
        w->input_changed |= handled;
        return handled;
    }
    if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION)
        return 0;
    const int action = AMotionEvent_getAction(event);
    const int kind = action & AMOTION_EVENT_ACTION_MASK;
    const float scale = w->scale > 0.0f ? w->scale : density(w);
    if (kind == AMOTION_EVENT_ACTION_HOVER_MOVE || kind == AMOTION_EVENT_ACTION_HOVER_ENTER) {
        if (AMotionEvent_getPointerCount(event) > 0) {
            const optics_window_pointer_kind pkind = android_motion_pointer_kind(event, 0);
            optics_window_emit_pointer_with_kind(
                &w->input,
                kind == AMOTION_EVENT_ACTION_HOVER_ENTER ? OPTICS_WINDOW_EVENT_POINTER_ENTER
                                                         : OPTICS_WINDOW_EVENT_POINTER_MOVE,
                AMotionEvent_getX(event, 0) / scale, AMotionEvent_getY(event, 0) / scale, pkind);
            w->input_changed = true;
            return 1;
        }
        return 0;
    }
    if (kind == AMOTION_EVENT_ACTION_HOVER_EXIT) {
        if (AMotionEvent_getPointerCount(event) > 0) {
            const optics_window_pointer_kind pkind = android_motion_pointer_kind(event, 0);
            optics_window_emit_pointer_with_kind(&w->input, OPTICS_WINDOW_EVENT_POINTER_LEAVE, -1e9,
                                                 -1e9, pkind);
            w->input_changed = true;
            return 1;
        }
        return 0;
    }
    optics_window_touch_phase phase;
    switch (kind) {
    case AMOTION_EVENT_ACTION_DOWN:
        cancel_touch(w);
        android_ime_request_show();
        [[fallthrough]];
    case AMOTION_EVENT_ACTION_POINTER_DOWN:
        phase = OPTICS_WINDOW_TOUCH_DOWN;
        break;
    case AMOTION_EVENT_ACTION_UP:
    case AMOTION_EVENT_ACTION_POINTER_UP:
        phase = OPTICS_WINDOW_TOUCH_UP;
        break;
    case AMOTION_EVENT_ACTION_MOVE:
        phase = OPTICS_WINDOW_TOUCH_MOVE;
        break;
    case AMOTION_EVENT_ACTION_CANCEL:
        cancel_touch(w);
        return 1;
    default:
        return 0;
    }
    const size_t count = AMotionEvent_getPointerCount(event);
    const size_t changed = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                           AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    for (size_t i = 0; i < count; ++i) {
        if (phase != OPTICS_WINDOW_TOUCH_MOVE && i != changed)
            continue;
        const optics_window_pointer_kind pkind = android_motion_pointer_kind(event, i);
        android_touch_with_kind(&w->contacts, &w->input,
                                (optics_window_event_touch){
                                    .id = (uint32_t)AMotionEvent_getPointerId(event, i),
                                    .phase = phase,
                                    .primary = kind == AMOTION_EVENT_ACTION_DOWN,
                                    .x = AMotionEvent_getX(event, i) / scale,
                                    .y = AMotionEvent_getY(event, i) / scale,
                                    .pressure = AMotionEvent_getPressure(event, i),
                                },
                                pkind);
    }
    w->input_changed = true;
    return 1;
}

static void command(struct android_app *app, int32_t cmd) {
    android_window *w = active;
    switch (cmd) {
    case APP_CMD_SAVE_STATE:
        if (w->binding.save_state) {
            size_t size = 0;
            const void *bytes = w->binding.save_state(&size, w->binding.user);
            /* Glue frees the old state before this command, and owns the
             * copy until handing it to NativeActivity. */
            if (bytes && size && size <= INT32_MAX && (app->savedState = malloc(size))) {
                memcpy(app->savedState, bytes, size);
                app->savedStateSize = size;
            }
        }
        break;
    case APP_CMD_INIT_WINDOW:
        android_reset_wsi_budget(&w->recovery);
        w->drawable = app->window != nullptr;
        w->resize = true;
        break;
    case APP_CMD_TERM_WINDOW:
        /* native_app_glue acknowledges destruction as soon as we return. */
        w->drawable = false;
        cancel_input(w);
        detach(w);
        break;
    case APP_CMD_RESUME:
        w->resumed = true;
        android_a11y_prefs_sync(app->activity, true);
        w->repaint = true;
        break;
    case APP_CMD_PAUSE:
    case APP_CMD_STOP:
        w->resumed = false;
        w->last_ns = 0;
        cancel_input(w);
        break;
    case APP_CMD_GAINED_FOCUS:
    case APP_CMD_LOST_FOCUS:
        w->focused = cmd == APP_CMD_GAINED_FOCUS;
        if (!w->focused)
            cancel_input(w);
        optics_window_emit_focus(w->focused);
        w->repaint = true;
        break;
    case APP_CMD_CONFIG_CHANGED:
        android_a11y_prefs_sync(app->activity, true);
        if (w->ui_started) {
            optics_window__ui_set_color_scheme(w->presenter.opts->ui,
                                               optics_window_query_system_color_scheme());
        }
        [[fallthrough]];
    case APP_CMD_WINDOW_RESIZED:
        cancel_touch(w);
        /* The producer's buffer size may lag the display by a frame. Ask
         * the presenter to check WSI by painting, even for a static host. */
        if (w->presenter.surface && density(w) != w->scale)
            update_geometry(w);
        w->repaint = true;
        break;
    case APP_CMD_CONTENT_RECT_CHANGED:
        /* native_app_glue updates the rectangle on the Activity thread. */
        pthread_mutex_lock(&app->mutex);
        w->content = app->contentRect;
        pthread_mutex_unlock(&app->mutex);
        [[fallthrough]];
    case APP_CMD_WINDOW_REDRAW_NEEDED:
        w->repaint = true;
        break;
    case APP_CMD_LOW_MEMORY:
        if (!w->resumed) {
            detach(w);
            w->resize = true;
        }
        if (w->ui_started)
            optics_window__ui_quiesce(w->presenter.opts->ui);
        break;
    case APP_CMD_DESTROY:
        w->closing = true;
        optics_window_emit_close();
        break;
    }
}

static optics_gfx_result publish(android_window *w, optics_gfx_color clear_color) {
    android_presenter *p = &w->presenter;
    const optics_window_opts *cfg = p->opts;
    optics_gfx_display_list *host = optics_window_record_host_canvas(cfg, w->scale);
    if (cfg->record && !host)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;

    optics_window_ui_snapshot *snapshot = nullptr;
    optics_gfx_result r = OPTICS_GFX_OK;
    if (cfg->ui && cfg->ui->snapshot_create)
        r = optics_window__ui_snapshot_create(cfg->ui, &snapshot);
    if (r == OPTICS_GFX_OK) {
        const optics_window_frame_packet_desc packet = {
            .snapshot = snapshot,
            .host_list = host,
            .width = (int32_t)ceilf(w->size.x),
            .height = (int32_t)ceilf(w->size.y),
            .scale = w->scale,
            .clear_color = clear_color,
            .has_clear = !cfg->no_clear,
            .surface_forced = w->repaint,
            .has_host_content = cfg->record || cfg->prepare,
        };
        r = android_presenter_publish(p, &packet);
        if (r == OPTICS_GFX_OK && snapshot && cfg->ui->snapshot_activate)
            r = optics_window__ui_snapshot_activate(cfg->ui, snapshot);
        if (r == OPTICS_GFX_OK && cfg->ui)
            android_accessibility_update(cfg->ui, w->scale);
    }
    optics_window__ui_snapshot_release(cfg->ui, snapshot);
    if (host)
        optics_gfx_display_list_release(host);
    return r;
}

static void on_pulse(int64_t time_ns, void *user) {
    /* No stack pointer escapes. A pending one-shot may outlive a window. */
    if (active) {
        active->pulse_pending = false;
        active->pulse_ns = time_ns;
    }
}

static void request_pulse(android_window *w) {
    if (w->clock && !w->pulse_pending) {
        w->pulse_pending = true;
        AChoreographer_postFrameCallback64(w->clock, on_pulse, nullptr);
    }
}

static optics_gfx_result tick(android_window *w, int64_t *wait_ns) {
    const optics_window_opts *cfg = w->presenter.opts;
    const int64_t now = optics_window_now_ns();
    const int64_t sim = w->pulse_ns ? w->pulse_ns : now;
    float dt = w->last_ns && sim > w->last_ns ? (float)(sim - w->last_ns) * 1e-9f : 0.0f;
    if (dt > 0.25f)
        dt = 0.25f;
    w->last_ns = sim;
    (void)optics_window_wake_take_due(&w->wake_ns, now);
    optics_window_input in;
    optics_window_input_drain(&w->input, &in, w->size, dt);
    /* IME edits can synthesize keys. Only direct input opens clipboard access. */
    const bool gesture = android_input_gesture(&in);
    const bool ime_pending = android_ime_drain(&w->input, &in);
    optics_window_ui_frame report;
    w->clipboard.allow = w->focused && w->resumed && w->drawable && !w->closing && gesture;
    optics_window__ui_frame(cfg->ui, &in, &report);
    if (w->focused && cfg->ui)
        android_ime_update(&report.text, w->scale);
    const bool pasted = android_clipboard_deliver(&w->clipboard, cfg->ui);
    const optics_window_pace_inputs inputs = {
        .now_ns = now,
        .pulse_time_ns = w->pulse_ns,
        .time_source = OPTICS_WINDOW_TIME_COMPOSITOR,
        .pulse_fired = w->pulse_ns != 0,
        .pulse_pending = w->pulse_pending,
        .have_pulse_source = w->clock != nullptr,
        .input_active = w->input_changed,
        .host_animating = w->animate,
        .host_skip_render = w->skip,
        .host_static = w->unchanged,
        .has_host_content = cfg->record || cfg->prepare,
        .ui_animating = report.animating,
        .chrome_damaged = report.damaged,
        .caret_ticking = report.caret_ticking,
        .surface_needs_paint = w->repaint || w->input_changed,
    };
    w->animate = w->skip = w->unchanged = w->input_changed = false;
    const optics_window_pace_decision d = optics_window_pacer_tick(&w->pacer, &inputs);
    if (d.action == OPTICS_WINDOW_PACE_PAINT) {
        const optics_gfx_result r = publish(w, report.clear_color);
        if (r != OPTICS_GFX_OK)
            return r;
        w->repaint = false;
    } else if (d.paint_deferred) {
        w->repaint = true;
    }
    if (d.request_pulse || w->animate)
        request_pulse(w);
    if (d.action == OPTICS_WINDOW_PACE_QUIESCE)
        optics_window__ui_quiesce(cfg->ui);
    else
        *wait_ns = d.wait_timeout_ns;
    *wait_ns = optics_window_wake_clamp(w->wake_ns, now, *wait_ns);
    if (pasted || ime_pending) {
        w->input_changed = true;
        *wait_ns = 0;
    }
    return OPTICS_GFX_OK;
}

static int wait_ms(android_window *w) {
    if (!w->resumed || !w->drawable || w->closing)
        return -1;
    android_presenter *p = &w->presenter;
    optics_gfx_result r = atomic_load(&p->error);
    if (atomic_exchange(&p->presented, false))
        android_reset_wsi_budget(&w->recovery);
    if (atomic_exchange(&p->retry, false))
        w->repaint = true;
    if (w->resize && r == OPTICS_GFX_OK) {
        /* Display rotation can change the native dimensions before WSI
         * publishes its transform. Coalesce notifications until the next
         * display tick, including out-of-date feedback from the worker. */
        if (p->surface && w->clock && !w->pulse_ns) {
            request_pulse(w);
            return -1;
        }
        const int32_t width = ANativeWindow_getWidth(w->app->window);
        const int32_t height = ANativeWindow_getHeight(w->app->window);
        if (width <= 0 || height <= 0)
            return -1;
        r = configure(w, (uint32_t)width, (uint32_t)height);
        if (r == OPTICS_GFX_ERROR_TIMEOUT)
            return -1; /* Zero-size WSI target. Wait for a window event. */
    }
    int64_t wait = -1;
    if (r == OPTICS_GFX_OK)
        r = tick(w, &wait);
    if (r == OPTICS_GFX_OK) {
        const int64_t ms = optics_window_wake_ns_to_ms_ceil(wait);
        return ms > INT_MAX ? INT_MAX : (int)ms;
    }
    if (atomic_load(&p->error) == OPTICS_GFX_OK && r != OPTICS_GFX_ERROR_TIMEOUT)
        android_log_failure("draw", r);
    switch (android_recover(&w->recovery, r)) {
    case ANDROID_RESTART_DEVICE:
        android_accessibility_update(nullptr, 1);
        cancel_input(w);
        shutdown_device(w);
        w->last_ns = 0;
        w->resize = true;
        break;
    case ANDROID_REPLACE_SURFACE:
        detach(w);
        w->resize = true;
        break;
    case ANDROID_REBUILD_SWAPCHAIN:
        atomic_store(&p->error, OPTICS_GFX_OK);
        w->resize = true;
        break;
    case ANDROID_RETRY_FRAME:
        break;
    case ANDROID_FAIL:
        w->failed = true;
        optics_window_close();
        return -1;
    }
    w->repaint = true;
    return (int)optics_window_wake_ns_to_ms_ceil(optics_window_pacer_refresh_ns(&w->pacer));
}

/* The event seam and wakeup FIFO belong to one process-wide host. If a
 * second Activity races teardown, finish it without stealing the first
 * host's callbacks or leaving its framework thread waiting for glue. */
static int reject_activity(struct android_app *app) {
    ANativeActivity_finish(app->activity);
    while (!app->destroyRequested) {
        void *data = nullptr;
        const int id = ALooper_pollOnce(-1, nullptr, nullptr, &data);
        if (id == LOOPER_ID_MAIN || id == LOOPER_ID_INPUT) {
            struct android_poll_source *source = data;
            source->process(app, source);
        }
    }
    return 1;
}

static void android_on_a11y_prefs(const optics_window_a11y_prefs *prefs, void *user) {
    android_window *w = user;
    if (!w || !prefs)
        return;
    if (w->ui_started)
        optics_window__ui_set_a11y_prefs(w->presenter.opts->ui, prefs);
    w->repaint = true;
}

int optics_window_run_android(const optics_window_opts *cfg) {
    struct android_app *app = bound.app;
    if (!app || active || app->looper != ALooper_forThread())
        return 1;
    android_window w = {
        .app = app,
        .binding = bound,
        .recovery.device_restart_available = bound.recover_device,
        .presenter = {.opts = cfg, .looper = app->looper},
        .clock = AChoreographer_getInstance(),
    };
    bound = (optics_window_android_opts){};
    if (atomic_flag_test_and_set(&running))
        return reject_activity(app);
    optics_window__event_seam_configure(cfg->on_event, cfg->user);
    active = &w;
    optics_window_pacer_init(&w.pacer);
    app->onAppCmd = command;
    app->onInputEvent = input;
    pthread_mutex_lock(&wake_lock);
    wake_looper = app->looper;
    pthread_mutex_unlock(&wake_lock);
    optics_window_platform_wakeup_set_kick(kick, nullptr);
    android_a11y_prefs_sync(app->activity, false);
    (void)optics_window_a11y_prefs__watch_backend(android_on_a11y_prefs, &w);
    if (cfg->ui) {
        android_ime_init(app->activity);
        android_accessibility_init(app->activity);
    }
    while (!app->destroyRequested) {
        int delay = wait_ms(&w);
        w.pulse_ns = 0;
        /* Coalesce rotation's configuration, resize and redraw notices
         * before negotiating another swapchain. Bound event work per tick. */
        for (int i = 0; i < 32 && !app->destroyRequested; ++i) {
            void *data = nullptr;
            const int id = ALooper_pollOnce(delay, nullptr, nullptr, &data);
            if (id == ALOOPER_POLL_ERROR) {
                w.failed = true;
                optics_window_close();
                break;
            }
            if (id != LOOPER_ID_MAIN && id != LOOPER_ID_INPUT)
                break;
            struct android_poll_source *source = data;
            source->process(app, source);
            delay = 0;
        }
        optics_window_platform_wakeup_drain();
    }
    cancel_input(&w);
    optics_window_a11y_prefs__unwatch_backend();
    android_a11y_prefs_reset();
    if (cfg->ui) {
        android_ime_shutdown();
        optics_window_a11y_shutdown();
    }
    optics_window_platform_wakeup_set_kick(nullptr, nullptr);
    pthread_mutex_lock(&wake_lock);
    wake_looper = nullptr;
    pthread_mutex_unlock(&wake_lock);
    optics_window_platform_wakeup_drain();
    shutdown_device(&w);
    app->onAppCmd = nullptr;
    app->onInputEvent = nullptr;
    active = nullptr;
    optics_window__event_seam_clear();
    atomic_flag_clear(&running);
    return w.failed ? 1 : 0;
}
