/* app_headless.c — portable, deterministic headless window session.
 *
 * Implements <optics/window/headless.h> without any OS windowing header or
 * display server dependency. Routes every injected event through the shared
 * pre-fold seam (ADR-0107), drives optics_window_ui_host identically to a
 * native backend, records GPU damage through optics_window_frame_begin
 * (ADR-0205), and exposes direct RGBA8 pixel readback and a11y inspection.
 */

#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/gfx/core.h>
#include <optics/window/headless.h>

#include "frame/frame_mailbox.h"
#include "input/event_internal.h"
#include "input/platform_input.h"
#include "input/platform_text.h"
#include "platform_internal.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define HL_DEFAULT_W 800
#define HL_DEFAULT_H 600
#define HL_DEFAULT_DT (1.0f / 60.0f)

typedef struct hl_post_job {
    optics_window_main_thread_fn fn;
    void *user;
    struct hl_post_job *next;
} hl_post_job;

struct optics_window_headless {
    int32_t width;
    int32_t height;
    float scale;
    uint32_t px_width;
    uint32_t px_height;
    bool dark;
    bool gpu;
    bool no_clear;
    bool closed;
    bool started;
    bool need_full_damage;
    bool last_presented;
    bool anim_requested;
    bool mark_static;
    bool skip_render;
    uint32_t wake_delay_ms;
    uint64_t frame_count;
    uint64_t event_sequence;

    const optics_window_ui_host *ui;
    optics_window_event_fn on_event;
    optics_window_start_fn start_fn;
    optics_window_stop_fn stop_fn;
    optics_window_record_fn record_fn;
    optics_window_prepare_fn prepare_fn;
    void *user;

    optics_gfx_device *device;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;

    /* Pending input folded from pushed events since the previous step. */
    optics_window_input input;
    bool has_input_delta;
    bool has_size_delta;
    bool has_scale_delta;

    /* Local clipboard storage so headless copy/paste works self-contained. */
    char *clipboard_text;
    size_t clipboard_len;

    /* Intrusive live-session list + per-session main-thread FIFO post queue
     * protected by g_hl_lock so worker threads can call optics_app_post(). */
    optics_window_headless *live_next;
    hl_post_job *post_head;
    hl_post_job *post_tail;
};

static _Thread_local optics_window_headless *g_active_hl = nullptr;
static _Thread_local optics_window_headless *g_thread_last_hl = nullptr;
static atomic_flag g_hl_lock = ATOMIC_FLAG_INIT;
static optics_window_headless *g_hl_live_head = nullptr;

static void hl_lock(void) {
    while (atomic_flag_test_and_set_explicit(&g_hl_lock, memory_order_acquire)) {
    }
}

static void hl_unlock(void) {
    atomic_flag_clear_explicit(&g_hl_lock, memory_order_release);
}

static void hl_register_live(optics_window_headless *s) {
    hl_lock();
    s->live_next = g_hl_live_head;
    g_hl_live_head = s;
    hl_unlock();
}

static hl_post_job *hl_unregister_live_and_take_posts(optics_window_headless *s) {
    hl_lock();
    optics_window_headless **pp = &g_hl_live_head;
    while (*pp) {
        if (*pp == s) {
            *pp = s->live_next;
            break;
        }
        pp = &(*pp)->live_next;
    }
    s->live_next = nullptr;
    hl_post_job *jobs = s->post_head;
    s->post_head = nullptr;
    s->post_tail = nullptr;
    hl_unlock();
    return jobs;
}

static hl_post_job *hl_take_posts(optics_window_headless *s) {
    hl_lock();
    hl_post_job *jobs = s->post_head;
    s->post_head = nullptr;
    s->post_tail = nullptr;
    hl_unlock();
    return jobs;
}

static void hl_free_posts(hl_post_job *jobs) {
    while (jobs) {
        hl_post_job *next = jobs->next;
        free(jobs);
        jobs = next;
    }
}

static uint32_t hl_scaled_dim(int32_t logical, float scale) {
    const double s = (isfinite(scale) && scale > 0.0f) ? (double)scale : 1.0;
    double v = round((double)(logical > 0 ? logical : 1) * s);
    if (!isfinite(v) || v < 1.0)
        v = 1.0;
    if (v > (double)INT32_MAX)
        v = (double)INT32_MAX;
    return (uint32_t)v;
}

/* ------------------------------------------------------------------ */
/*  Active-session hooks shared with app.c and native backends         */
/* ------------------------------------------------------------------ */

bool optics_window_headless__active(void) {
    return g_active_hl != nullptr;
}

void optics_window_headless__close(void) {
    if (g_active_hl)
        g_active_hl->closed = true;
}

bool optics_window_headless__get_geometry(int32_t *out_width, int32_t *out_height) {
    if (!g_active_hl)
        return false;
    if (out_width)
        *out_width = g_active_hl->width;
    if (out_height)
        *out_height = g_active_hl->height;
    return true;
}

void optics_window_headless__request_animation_frame(void) {
    if (g_active_hl)
        g_active_hl->anim_requested = true;
}

void optics_window_headless__schedule_wake_ms(uint32_t delay_ms) {
    if (!g_active_hl)
        return;
    uint32_t clamped = delay_ms == 0 ? 1u : delay_ms;
    if (g_active_hl->wake_delay_ms == 0 || clamped < g_active_hl->wake_delay_ms)
        g_active_hl->wake_delay_ms = clamped;
}

void optics_window_headless__record_mark_static(void) {
    if (g_active_hl)
        g_active_hl->mark_static = true;
}

void optics_window_headless__request_frame_skip_render(void) {
    if (g_active_hl) {
        g_active_hl->skip_render = true;
        g_active_hl->anim_requested = true;
    }
}

static optics_window_headless *hl_find_live_locked(optics_window_headless *candidate) {
    if (!candidate)
        return nullptr;
    for (optics_window_headless *it = g_hl_live_head; it; it = it->live_next) {
        if (it == candidate)
            return it;
    }
    return nullptr;
}

int optics_window_headless__post_to_main_thread(optics_window_main_thread_fn fn, void *user) {
    if (!fn)
        return -1;
    hl_post_job *job = malloc(sizeof *job);
    if (!job)
        return -1;
    job->fn = fn;
    job->user = user;
    job->next = nullptr;

    hl_lock();
    /* Routing priority:
     *   1. Currently executing headless callback on this thread (`g_active_hl`).
     *   2. Most recent live headless session created/stepped on this thread
     *      (`g_thread_last_hl`) — keeps parallel test threads isolated.
     *   3. Newest live headless session in the process (`g_hl_live_head`) —
     *      supports true worker threads that own no session themselves. */
    optics_window_headless *target = hl_find_live_locked(g_active_hl);
    if (!target)
        target = hl_find_live_locked(g_thread_last_hl);
    if (!target)
        target = g_hl_live_head;
    if (!target) {
        hl_unlock();
        free(job);
        return -1;
    }
    if (target->post_tail)
        target->post_tail->next = job;
    else
        target->post_head = job;
    target->post_tail = job;
    hl_unlock();
    return 0;
}

/* ------------------------------------------------------------------ */
/*  Self-contained clipboard service for the UI host                   */
/* ------------------------------------------------------------------ */

static void hl_clip_set_text(const char *utf8, size_t len, void *user) {
    optics_window_headless *s = user;
    if (!s)
        return;
    free(s->clipboard_text);
    s->clipboard_text = nullptr;
    s->clipboard_len = 0;
    if (!utf8 || len == 0)
        return;
    char *copy = malloc(len + 1u);
    if (!copy)
        return;
    memcpy(copy, utf8, len);
    copy[len] = '\0';
    s->clipboard_text = copy;
    s->clipboard_len = len;
}

static void hl_clip_request_text(void *user) {
    optics_window_headless *s = user;
    if (!s || !s->ui || !s->ui->paste || !s->clipboard_text)
        return;
    s->ui->paste(s->ui->user, s->clipboard_text, s->clipboard_len);
}

/* ------------------------------------------------------------------ */
/*  Backing surface / canvas lifecycle                                 */
/* ------------------------------------------------------------------ */

static optics_gfx_result hl_create_targets(optics_window_headless *s) {
    s->px_width = hl_scaled_dim(s->width, s->scale);
    s->px_height = hl_scaled_dim(s->height, s->scale);

    /* Native window backends replay into a pixel-space canvas. Both the
     * UI snapshot and the host recorder already encode the display scale. */
    if (s->gpu) {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = s->px_width;
        sd.height = s->px_height;
        optics_gfx_result res = optics_gfx_surface_create(s->device, &sd, &s->surface);
        if (res != OPTICS_GFX_OK)
            return res;

        optics_gfx_canvas_desc cd = {
            .type = OPTICS_GFX_TYPE_CANVAS_DESC,
            .surface = s->surface,
        };
        res = optics_gfx_canvas_create(&cd, &s->canvas);
        if (res != OPTICS_GFX_OK) {
            optics_gfx_surface_release(s->surface);
            s->surface = nullptr;
            return res;
        }
    } else {
        optics_gfx_canvas_desc cd = {
            .type = OPTICS_GFX_TYPE_CANVAS_DESC,
            .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
            .width = s->px_width,
            .height = s->px_height,
        };
        optics_gfx_result res = optics_gfx_canvas_create(&cd, &s->canvas);
        if (res != OPTICS_GFX_OK)
            return res;
    }

    s->need_full_damage = true;
    return OPTICS_GFX_OK;
}

static void hl_release_targets(optics_window_headless *s) {
    if (s->device)
        (void)optics_gfx_device_wait_idle(s->device);
    if (s->canvas) {
        optics_gfx_canvas_release(s->canvas);
        s->canvas = nullptr;
    }
    if (s->surface) {
        optics_gfx_surface_release(s->surface);
        s->surface = nullptr;
    }
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

OPTICS_WINDOW_API optics_gfx_result optics_window_headless_create(
    const optics_window_headless_desc *desc, optics_window_headless **out) {
    if (!desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    optics_window_headless *s = calloc(1u, sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    s->width = desc->width > 0 ? desc->width : HL_DEFAULT_W;
    s->height = desc->height > 0 ? desc->height : HL_DEFAULT_H;
    s->scale = (isfinite(desc->scale) && desc->scale > 0.0f) ? desc->scale : 1.0f;
    s->dark = desc->dark;
    s->gpu = desc->gpu;
    s->no_clear = desc->no_clear;
    s->ui = desc->ui;
    s->on_event = desc->on_event;
    s->start_fn = desc->start;
    s->stop_fn = desc->stop;
    s->record_fn = desc->record;
    s->prepare_fn = desc->prepare;
    s->user = desc->user;
    s->need_full_damage = true;

    optics_gfx_result res = OPTICS_GFX_OK;
    if (s->gpu) {
        optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
        dd.headless = true;
        dd.frames_in_flight = 2u;
        res = optics_gfx_device_create(&dd, &s->device);
        if (res != OPTICS_GFX_OK) {
            free(s);
            return res;
        }
    }

    res = hl_create_targets(s);
    if (res != OPTICS_GFX_OK) {
        if (s->device)
            optics_gfx_device_release(s->device);
        free(s);
        return res;
    }

    optics_window_headless *prev = g_active_hl;
    g_active_hl = s;
    g_thread_last_hl = s;
    hl_register_live(s);

    if (s->ui && s->ui->start) {
        optics_window_ui_start_info info = {
            .device = s->device,
            .scale = s->scale,
            .dark = s->dark,
            .services =
                {
                    .clipboard_set_text = hl_clip_set_text,
                    .clipboard_request_text = hl_clip_request_text,
                    .user = s,
                },
        };
        if (!s->ui->start(s->ui->user, &info)) {
            if (g_thread_last_hl == s)
                g_thread_last_hl = nullptr;
            hl_free_posts(hl_unregister_live_and_take_posts(s));
            g_active_hl = prev;
            hl_release_targets(s);
            if (s->device)
                optics_gfx_device_release(s->device);
            free(s->clipboard_text);
            free(s);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
    }

    if (s->start_fn && !s->start_fn(s->device, s->user)) {
        if (s->ui && s->ui->stop)
            s->ui->stop(s->ui->user);
        if (g_thread_last_hl == s)
            g_thread_last_hl = nullptr;
        hl_free_posts(hl_unregister_live_and_take_posts(s));
        g_active_hl = prev;
        if (s->device)
            (void)optics_gfx_device_wait_idle(s->device);
        if (s->ui && s->ui->destroy)
            s->ui->destroy(s->ui->user);
        hl_release_targets(s);
        if (s->device)
            optics_gfx_device_release(s->device);
        free(s->clipboard_text);
        free(s);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    s->started = true;
    g_thread_last_hl = s;
    g_active_hl = prev;
    *out = s;
    return OPTICS_GFX_OK;
}

OPTICS_WINDOW_API void optics_window_headless_destroy(optics_window_headless *s) {
    if (!s)
        return;

    /* Unregister from the live post list before teardown so worker threads
     * posting late get -1 cleanly instead of enqueuing into a dying session. */
    if (g_thread_last_hl == s)
        g_thread_last_hl = nullptr;
    hl_free_posts(hl_unregister_live_and_take_posts(s));

    optics_window_headless *prev = g_active_hl;
    g_active_hl = s;

    if (s->started && s->stop_fn)
        s->stop_fn(s->device, s->user);
    if (s->ui && s->ui->stop)
        s->ui->stop(s->ui->user);

    g_active_hl = prev;
    if (g_thread_last_hl == s)
        g_thread_last_hl = nullptr;

    if (s->device)
        (void)optics_gfx_device_wait_idle(s->device);
    if (s->ui && s->ui->destroy)
        s->ui->destroy(s->ui->user);

    hl_release_targets(s);
    if (s->device)
        optics_gfx_device_release(s->device);
    free(s->clipboard_text);
    free(s);
}

OPTICS_WINDOW_API bool optics_window_headless_push_event(optics_window_headless *s,
                                                         const optics_window_event *in_ev) {
    if (!s || !in_ev || in_ev->type == OPTICS_WINDOW_EVENT_NONE)
        return false;

    optics_window_event ev = *in_ev;
    if (ev.type == OPTICS_WINDOW_EVENT_CLOSE || ev.type == OPTICS_WINDOW_EVENT_RESIZE ||
        ev.type == OPTICS_WINDOW_EVENT_SCALE || ev.type == OPTICS_WINDOW_EVENT_FOCUS) {
        ev.flags |= OPTICS_WINDOW_EVENT_F_UNDROPPABLE;
    }

    optics_window_headless *prev = g_active_hl;
    g_active_hl = s;
    g_thread_last_hl = s;
    bool survived =
        optics_window__event_seam_emit_with(s->on_event, s->user, &s->event_sequence, &ev);
    g_active_hl = prev;
    if (!survived)
        return false;

    s->has_input_delta = true;

    switch (ev.type) {
    case OPTICS_WINDOW_EVENT_POINTER_ENTER:
    case OPTICS_WINDOW_EVENT_POINTER_MOVE:
        s->input.cursor = (optics_gfx_point){ev.pointer.x, ev.pointer.y};
        s->input.pointer_kind = OPTICS_WINDOW_POINTER_MOUSE;
        break;
    case OPTICS_WINDOW_EVENT_POINTER_LEAVE:
        s->input.cursor = (optics_gfx_point){-1.0e9f, -1.0e9f};
        s->input.pointer_kind = OPTICS_WINDOW_POINTER_MOUSE;
        break;
    case OPTICS_WINDOW_EVENT_POINTER_BUTTON:
        s->input.cursor = (optics_gfx_point){ev.button.x, ev.button.y};
        s->input.pointer_kind = OPTICS_WINDOW_POINTER_MOUSE;
        if (ev.button.button >= 0 && ev.button.button < OPTICS_WINDOW_BUTTON_COUNT) {
            s->input.mouse_down[ev.button.button] = ev.button.pressed;
            if (ev.button.pressed)
                s->input.mouse_pressed[ev.button.button] = true;
            else
                s->input.mouse_released[ev.button.button] = true;
        }
        break;
    case OPTICS_WINDOW_EVENT_TOUCH:
        if (ev.touch.primary) {
            s->input.pointer_kind = OPTICS_WINDOW_POINTER_TOUCH;
            const int L = OPTICS_WINDOW_BUTTON_LEFT;
            if (ev.touch.phase == OPTICS_WINDOW_TOUCH_CANCEL) {
                s->input.cursor = (optics_gfx_point){-1.0e9f, -1.0e9f};
                if (s->input.mouse_down[L])
                    s->input.mouse_released[L] = true;
                s->input.mouse_down[L] = false;
                s->input.mouse_pressed[L] = false;
            } else {
                s->input.cursor = (optics_gfx_point){ev.touch.x, ev.touch.y};
                if (ev.touch.phase == OPTICS_WINDOW_TOUCH_DOWN) {
                    if (!s->input.mouse_down[L])
                        s->input.mouse_pressed[L] = true;
                    s->input.mouse_down[L] = true;
                } else if (ev.touch.phase == OPTICS_WINDOW_TOUCH_UP) {
                    if (s->input.mouse_down[L])
                        s->input.mouse_released[L] = true;
                    s->input.mouse_down[L] = false;
                }
            }
        }
        break;
    case OPTICS_WINDOW_EVENT_SCROLL:
        if (ev.scroll.continuous) {
            s->input.scroll_pixels_x += ev.scroll.dx;
            s->input.scroll_pixels_y += ev.scroll.dy;
        } else {
            s->input.scroll_x += ev.scroll.dx;
            s->input.scroll_y += ev.scroll.dy;
        }
        break;
    case OPTICS_WINDOW_EVENT_KEY:
        s->input.mods = ev.keyboard.mods;
        optics_window_fold_key(s->input.keys, &s->input.key_count, &s->input.key_state,
                               ev.keyboard);
        break;
    case OPTICS_WINDOW_EVENT_MODIFIERS:
        s->input.mods = ev.modifiers.mods;
        break;
    case OPTICS_WINDOW_EVENT_TEXT_COMMIT:
        if (ev.text.utf8 && ev.text.len > 0) {
            optics_window_utf8_append(s->input.text_utf8, sizeof s->input.text_utf8, ev.text.utf8,
                                      ev.text.len);
        }
        break;
    case OPTICS_WINDOW_EVENT_PREEDIT:
        if (ev.preedit.utf8 && ev.preedit.len > 0) {
            s->input.preedit_utf8[0] = '\0';
            optics_window_utf8_append(s->input.preedit_utf8, sizeof s->input.preedit_utf8,
                                      ev.preedit.utf8, ev.preedit.len);
        } else {
            s->input.preedit_utf8[0] = '\0';
        }
        s->input.preedit_cursor = ev.preedit.cursor;
        s->input.preedit_sel_lo = ev.preedit.sel_lo;
        s->input.preedit_sel_hi = ev.preedit.sel_hi;
        break;
    case OPTICS_WINDOW_EVENT_IME_DELETE:
        s->input.ime_delete_before += ev.ime_delete.before;
        s->input.ime_delete_after += ev.ime_delete.after;
        break;
    case OPTICS_WINDOW_EVENT_TABLET:
        s->input.cursor = (optics_gfx_point){ev.tablet.x, ev.tablet.y};
        s->input.pointer_kind =
            ev.tablet.proximity ? OPTICS_WINDOW_POINTER_PEN : OPTICS_WINDOW_POINTER_MOUSE;
        s->input.pen_active = ev.tablet.proximity && ev.tablet.pressure > 0.0f;
        s->input.pen_pressure = ev.tablet.pressure;
        s->input.pen_eraser = ev.tablet.eraser;
        break;
    case OPTICS_WINDOW_EVENT_DND:
        if (s->ui && s->ui->drop && ev.dnd.text && ev.dnd.len > 0) {
            s->ui->drop(s->ui->user, ev.dnd.text, ev.dnd.len,
                        (optics_gfx_point){ev.dnd.x, ev.dnd.y});
        }
        break;
    case OPTICS_WINDOW_EVENT_RESIZE:
        if (ev.resize.width > 0 && ev.resize.height > 0) {
            const uint32_t w =
                ev.resize.width <= (uint32_t)INT32_MAX ? ev.resize.width : (uint32_t)INT32_MAX;
            const uint32_t h =
                ev.resize.height <= (uint32_t)INT32_MAX ? ev.resize.height : (uint32_t)INT32_MAX;
            s->width = (int32_t)w;
            s->height = (int32_t)h;
            s->has_size_delta = true;
        }
        break;
    case OPTICS_WINDOW_EVENT_SCALE:
        if (isfinite(ev.scale.scale) && ev.scale.scale > 0.0f) {
            s->scale = ev.scale.scale;
            s->has_scale_delta = true;
        }
        break;
    case OPTICS_WINDOW_EVENT_FOCUS:
        if (!ev.focus.focused)
            optics_window_clear_held_keys(&s->input.key_state, &s->input.mods);
        break;
    case OPTICS_WINDOW_EVENT_CLOSE:
        s->closed = true;
        break;
    case OPTICS_WINDOW_EVENT_NONE:
    default:
        break;
    }

    return true;
}

static void hl_clear_edge_input(optics_window_headless *s) {
    memset(s->input.mouse_pressed, 0, sizeof s->input.mouse_pressed);
    memset(s->input.mouse_released, 0, sizeof s->input.mouse_released);
    if (s->input.pointer_kind == OPTICS_WINDOW_POINTER_TOUCH &&
        !s->input.mouse_down[OPTICS_WINDOW_BUTTON_LEFT]) {
        s->input.cursor = (optics_gfx_point){-1.0e9f, -1.0e9f};
    }
    s->input.scroll_x = 0.0f;
    s->input.scroll_y = 0.0f;
    s->input.scroll_pixels_x = 0.0f;
    s->input.scroll_pixels_y = 0.0f;
    s->input.text_utf8[0] = '\0';
    s->input.key_count = 0u;
    s->input.key_state.overflowed = false;
    s->input.ime_delete_before = 0u;
    s->input.ime_delete_after = 0u;
    s->has_input_delta = false;
}

OPTICS_WINDOW_API optics_gfx_result optics_window_headless_step(optics_window_headless *s,
                                                                float dt_seconds) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    optics_window_headless *prev = g_active_hl;
    g_active_hl = s;
    g_thread_last_hl = s;

    /* Drain any cross-thread callbacks posted via optics_app_post /
     * optics_window_post_to_main_thread before building this frame. */
    bool had_posted = false;
    hl_post_job *jobs = hl_take_posts(s);
    while (jobs) {
        hl_post_job *next = jobs->next;
        had_posted = true;
        jobs->fn(jobs->user);
        free(jobs);
        jobs = next;
    }

    if (s->has_size_delta || s->has_scale_delta) {
        if (s->has_scale_delta && s->ui && s->ui->set_scale)
            s->ui->set_scale(s->ui->user, s->scale);
        hl_release_targets(s);
        optics_gfx_result target_res = hl_create_targets(s);
        if (target_res != OPTICS_GFX_OK) {
            s->px_width = 0u;
            s->px_height = 0u;
            s->has_size_delta = true;
            g_active_hl = prev;
            return target_res;
        }
        s->has_size_delta = false;
        s->has_scale_delta = false;
    }

    if (!s->canvas || (s->gpu && !s->surface)) {
        g_active_hl = prev;
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    s->anim_requested = false;
    s->mark_static = false;
    s->skip_render = false;
    s->wake_delay_ms = 0u;

    s->input.display_size = (optics_gfx_point){(float)s->width, (float)s->height};
    s->input.dt_seconds = (isfinite(dt_seconds) && dt_seconds > 0.0f) ? dt_seconds : HL_DEFAULT_DT;

    optics_window_ui_frame report = {
        .clear_color = optics_gfx_color_rgba(0, 0, 0, 255),
    };
    if (s->ui && s->ui->frame)
        s->ui->frame(s->ui->user, &s->input, &report);

    const bool had_input = s->has_input_delta;
    hl_clear_edge_input(s);

    const bool allow_static = s->mark_static && !s->anim_requested;
    const bool can_skip = (allow_static || s->skip_render) && !s->need_full_damage && !had_input &&
                          !had_posted && !report.damaged && s->record_fn != nullptr;
    if (can_skip) {
        s->last_presented = false;
        s->frame_count++;
        g_active_hl = prev;
        return OPTICS_GFX_OK;
    }

    optics_gfx_display_list *host_list = nullptr;
    if (s->record_fn) {
        optics_window_opts tmp = {
            .record = s->record_fn,
            .user = s->user,
        };
        host_list = optics_window_record_host_canvas(&tmp, s->scale);
    }

    optics_window_ui_snapshot *snap = nullptr;
    optics_gfx_result res = OPTICS_GFX_OK;
    if (s->ui && s->ui->snapshot_create) {
        res = s->ui->snapshot_create(s->ui->user, &snap);
        if (res != OPTICS_GFX_OK) {
            if (host_list)
                optics_gfx_display_list_release(host_list);
            g_active_hl = prev;
            return res;
        }
    }

    const optics_gfx_color clear_color = report.clear_color;
    const optics_gfx_color *clear_ptr = s->no_clear ? nullptr : &clear_color;
    const bool force_full = s->need_full_damage || host_list != nullptr || s->prepare_fn != nullptr;
    optics_window_frame_damage dmg = optics_window_frame_ui_damage(
        s->ui, s->scale, (int32_t)s->px_width, (int32_t)s->px_height, force_full);

    if (s->gpu) {
        optics_gfx_frame *frame = nullptr;
        res = optics_window_frame_begin(s->surface, &dmg, &frame);
        if (res == OPTICS_GFX_OK) {
            if (s->prepare_fn)
                s->prepare_fn(frame, s->canvas, s->device, s->scale, s->user);
            optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
            optics_gfx_canvas_pass_desc pd = {
                .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                .frame = frame,
                .clear_color = clear_ptr,
                .damage = scope.full
                              ? (optics_gfx_damage){}
                              : (optics_gfx_damage){.rects = scope.rects, .count = scope.count},
            };
            res = optics_gfx_canvas_begin(s->canvas, &pd);
            if (res == OPTICS_GFX_OK) {
                if (host_list)
                    res = optics_gfx_canvas_submit_display_list(
                        s->canvas,
                        &(optics_gfx_canvas_submit_display_list_opts){.list = host_list});
                if (res == OPTICS_GFX_OK && snap && s->ui && s->ui->snapshot_submit)
                    res = s->ui->snapshot_submit(snap, s->canvas);
                optics_gfx_result end_res = optics_gfx_canvas_end(s->canvas);
                if (res == OPTICS_GFX_OK)
                    res = end_res;
            }
            optics_gfx_result submit_res = optics_gfx_frame_submit(frame);
            if (res == OPTICS_GFX_OK) {
                if (submit_res == OPTICS_GFX_OK)
                    res = optics_gfx_frame_present(frame);
                else
                    res = submit_res;
            } else if (submit_res == OPTICS_GFX_OK) {
                optics_gfx_frame_abandon(frame);
            }
        }
    } else {
        optics_gfx_canvas_pass_desc pd = {
            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
            .clear_color = clear_ptr,
            .damage = dmg.full ? (optics_gfx_damage){}
                               : (optics_gfx_damage){.rects = dmg.rects, .count = dmg.count},
        };
        res = optics_gfx_canvas_begin(s->canvas, &pd);
        if (res == OPTICS_GFX_OK) {
            if (host_list)
                res = optics_gfx_canvas_submit_display_list(
                    s->canvas, &(optics_gfx_canvas_submit_display_list_opts){.list = host_list});
            if (res == OPTICS_GFX_OK && snap && s->ui && s->ui->snapshot_submit)
                res = s->ui->snapshot_submit(snap, s->canvas);
            optics_gfx_result end_res = optics_gfx_canvas_end(s->canvas);
            if (res == OPTICS_GFX_OK)
                res = end_res;
        }
    }

    if (res == OPTICS_GFX_OK && snap && s->ui && s->ui->snapshot_activate)
        res = s->ui->snapshot_activate(s->ui->user, snap);

    if (snap && s->ui && s->ui->snapshot_release)
        s->ui->snapshot_release(snap);
    if (host_list)
        optics_gfx_display_list_release(host_list);

    if (res == OPTICS_GFX_OK) {
        s->need_full_damage = false;
        s->last_presented = true;
        s->frame_count++;
    }
    g_active_hl = prev;
    return res;
}

OPTICS_WINDOW_API bool optics_window_headless_pixel_size(const optics_window_headless *s,
                                                         uint32_t *out_width,
                                                         uint32_t *out_height) {
    if (!s)
        return false;
    if (out_width)
        *out_width = s->px_width;
    if (out_height)
        *out_height = s->px_height;
    return true;
}

OPTICS_WINDOW_API optics_gfx_result optics_window_headless_read_pixels(
    const optics_window_headless *s, uint8_t *out_rgba, size_t byte_cap) {
    if (!s || !out_rgba)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const size_t need = (size_t)s->px_width * (size_t)s->px_height * 4u;
    if (byte_cap < need)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    if (s->gpu) {
        if (!s->surface)
            return OPTICS_GFX_ERROR_INVALID_STATE;
        return optics_gfx_surface_read_pixels(s->surface, out_rgba, need);
    }

    if (!s->canvas)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    uint32_t w = 0u, h = 0u, stride = 0u;
    const uint8_t *px = optics_gfx_canvas_read_pixels(s->canvas, &w, &h, &stride);
    if (!px || w != s->px_width || h != s->px_height)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    for (uint32_t y = 0u; y < h; ++y)
        memcpy(out_rgba + (size_t)y * w * 4u, px + (size_t)y * stride, (size_t)w * 4u);
    return OPTICS_GFX_OK;
}

OPTICS_WINDOW_API bool optics_window_headless_is_closed(const optics_window_headless *s) {
    return !s || s->closed;
}

OPTICS_WINDOW_API uint64_t optics_window_headless_frame_count(const optics_window_headless *s) {
    return s ? s->frame_count : 0u;
}

OPTICS_WINDOW_API bool optics_window_headless_last_presented(const optics_window_headless *s) {
    return s && s->last_presented;
}

OPTICS_WINDOW_API void optics_window_headless_a11y_walk(const optics_window_headless *s,
                                                        optics_window_a11y_visit_fn visit,
                                                        void *visit_user) {
    if (!s || !s->ui || !s->ui->a11y_walk || !visit)
        return;
    s->ui->a11y_walk(s->ui->user, visit, visit_user);
}

OPTICS_WINDOW_API void optics_window_headless_a11y_activate(optics_window_headless *s,
                                                            optics_window_node_id id) {
    if (!s || !s->ui || !s->ui->a11y_activate)
        return;
    s->ui->a11y_activate(s->ui->user, id);
}

OPTICS_WINDOW_API void optics_window_headless_a11y_focus(optics_window_headless *s,
                                                         optics_window_node_id id) {
    if (!s || !s->ui || !s->ui->a11y_focus)
        return;
    s->ui->a11y_focus(s->ui->user, id);
}
