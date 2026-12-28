/* app.c — optics_window_run dispatcher.
 *
 * Exactly one platform backend is compiled into liboptics_window, selected at meson
 * configure time (ADR-0044). optics_window_run forwards to that backend.
 *
 * If OPTICS_WINDOW_BUILD_NO_BACKEND is defined at compile time, optics_window_run
 * returns a non-zero code immediately. This lets platform-less CI builds
 * link against liboptics_window for header / bindgen purposes.
 */

#include <optics/window/loop.h>
#include <optics/window/state.h>

#include "input/event_internal.h"
#include "platform_internal.h"
#include "platform_wakeup.h"

#if (defined(OPTICS_WINDOW_BACKEND_WAYLAND) + defined(OPTICS_WINDOW_BACKEND_WIN32) +               \
     defined(OPTICS_WINDOW_BACKEND_COCOA) + defined(OPTICS_WINDOW_BACKEND_ANDROID) +               \
     defined(OPTICS_WINDOW_BUILD_NO_BACKEND)) != 1
#error "Select exactly one window backend or the headless shell"
#endif

#if !defined(OPTICS_WINDOW_BACKEND_WAYLAND)
OPTICS_WINDOW_API optics_window_frame_hints optics_window_get_frame_hints(void) {
    return (optics_window_frame_hints){
        .can_fullscreen = optics_window_get_state().decoration == OPTICS_WINDOW_DECORATION_NATIVE,
    };
}

OPTICS_WINDOW_API bool optics_window_show_window_menu(int32_t x, int32_t y) {
    (void)x;
    (void)y;
    return false;
}

OPTICS_WINDOW_API void optics_window_start_resize(optics_window_resize_edge edge) {
    (void)edge;
}

OPTICS_WINDOW_API int
optics_window_create_activation_token(const optics_window_create_activation_token_opts *opts) {
    (void)opts;
    return -1;
}

OPTICS_WINDOW_API bool optics_window_activate_with_token(const char *token) {
    (void)token;
    return false;
}
#endif

OPTICS_WINDOW_API void optics_window_request_animation_frame(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__request_animation_frame();
        return;
    }
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    optics_window_request_animation_frame_wayland();
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    optics_window_request_animation_frame_win32();
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
    optics_window_request_animation_frame_cocoa();
#elif defined(OPTICS_WINDOW_BACKEND_ANDROID)
    optics_window_request_animation_frame_android();
#endif
}

OPTICS_WINDOW_API void optics_window_schedule_wake_ms(uint32_t delay_ms) {
    if (optics_window_headless__active()) {
        optics_window_headless__schedule_wake_ms(delay_ms);
        return;
    }
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    optics_window_schedule_wake_ms_wayland(delay_ms);
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    optics_window_schedule_wake_ms_win32(delay_ms);
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
    optics_window_schedule_wake_ms_cocoa(delay_ms);
#elif defined(OPTICS_WINDOW_BACKEND_ANDROID)
    optics_window_schedule_wake_ms_android(delay_ms);
#else
    (void)delay_ms;
#endif
}

OPTICS_WINDOW_API void optics_window_record_mark_static(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__record_mark_static();
        return;
    }
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    optics_window_record_mark_static_wayland();
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    optics_window_record_mark_static_win32();
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
    optics_window_record_mark_static_cocoa();
#elif defined(OPTICS_WINDOW_BACKEND_ANDROID)
    optics_window_record_mark_static_android();
#endif
}

optics_gfx_display_list *optics_window_record_host_canvas(const optics_window_opts *cfg,
                                                          float scale) {
    if (!cfg || !cfg->record)
        return nullptr;
    optics_gfx_encoder *enc = nullptr;
    if (optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) != OPTICS_GFX_OK)
        return nullptr;
    cfg->record(enc, scale, cfg->user);
    optics_gfx_display_list *list = nullptr;
    (void)optics_gfx_encoder_finish(enc, &list);
    optics_gfx_encoder_destroy(enc);
    return list;
}

OPTICS_WINDOW_API void optics_window_request_frame_skip_render(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__request_frame_skip_render();
        return;
    }
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    optics_window_request_frame_skip_render_wayland();
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    optics_window_request_frame_skip_render_win32();
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
    optics_window_request_frame_skip_render_cocoa();
#elif defined(OPTICS_WINDOW_BACKEND_ANDROID)
    optics_window_request_frame_skip_render_android();
#endif
}

OPTICS_WINDOW_API int optics_window_post_to_main_thread(optics_window_main_thread_fn fn,
                                                        void *user) {
    if (optics_window_headless__post_to_main_thread(fn, user) == 0)
        return 0;
#if defined(OPTICS_WINDOW_BUILD_NO_BACKEND)
    return -1;
#else
    /* The backend wakeup seam (platform_wakeup.h) IS the delivery
     * mechanism: each backend registers a thread-safe kick that makes its
     * event-loop wait return, and drains the shared FIFO on the loop
     * thread. See window/loop.h for the public contract. */
    return optics_window_platform_wakeup_post(fn, user);
#endif
}

OPTICS_WINDOW_API int optics_window_run(const optics_window_opts *cfg) {
    /* The host canvas and the UI host are independently optional. */
    if (!cfg) {
        return 1;
    }
#if defined(OPTICS_WINDOW_BACKEND_ANDROID)
    /* The glue looper has to acknowledge lifecycle callbacks even if the
     * process already has a window. Android owns its seam after admission. */
    return optics_window_run_android(cfg);
#elif defined(OPTICS_WINDOW_BACKEND_WAYLAND) || defined(OPTICS_WINDOW_BACKEND_WIN32) ||            \
    defined(OPTICS_WINDOW_BACKEND_COCOA)
    /* Install the pre-fold event seam (ADR-0107) for the whole run; the
     * active backend routes every reified event through it. */
    optics_window__event_seam_configure(cfg->on_event, cfg->user);
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    int rc = optics_window_run_wayland(cfg);
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    int rc = optics_window_run_win32(cfg);
#else
    int rc = optics_window_run_cocoa(cfg);
#endif
    optics_window__event_seam_clear();
    return rc;
#else
    return 2; /* OPTICS_WINDOW_BUILD_NO_BACKEND */
#endif
}

#if !defined(OPTICS_WINDOW_BACKEND_WAYLAND) && !defined(OPTICS_WINDOW_BACKEND_WIN32) &&            \
    !defined(OPTICS_WINDOW_BACKEND_COCOA)
#include <optics/window/dnd.h>

/* The linkable shell and Android keep the same public control surface (ADR-0044). */
OPTICS_WINDOW_API void optics_window_minimize(void) {}
OPTICS_WINDOW_API void optics_window_maximize(void) {}
OPTICS_WINDOW_API void optics_window_unmaximize(void) {}
OPTICS_WINDOW_API void optics_window_fullscreen(void) {}
OPTICS_WINDOW_API void optics_window_unfullscreen(void) {}
OPTICS_WINDOW_API void optics_window_restore(void) {}
OPTICS_WINDOW_API void optics_window_focus(void) {}
OPTICS_WINDOW_API void optics_window_start_move(void) {}

OPTICS_WINDOW_API void optics_window_set_title(const char *title) {
    (void)title;
}

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts) {
    (void)opts;
}

OPTICS_WINDOW_API void optics_window_set_max_size(const optics_window_set_max_size_opts *opts) {
    (void)opts;
}

OPTICS_WINDOW_API int optics_window_dnd_start(const optics_window_dnd_source *source) {
    (void)source;
    return -1;
}

OPTICS_WINDOW_API bool optics_window_dnd_is_active(void) {
    return false;
}

OPTICS_WINDOW_API void optics_window_dnd_cancel(void) {}

#ifndef OPTICS_WINDOW_BACKEND_ANDROID
OPTICS_WINDOW_API void optics_window_close(void) {
    if (optics_window_headless__active())
        optics_window_headless__close();
}

OPTICS_WINDOW_API optics_window_state optics_window_get_state(void) {
    return (optics_window_state){};
}

OPTICS_WINDOW_API bool optics_window_get_geometry(int32_t *out_width, int32_t *out_height) {
    return optics_window_headless__get_geometry(out_width, out_height);
}
#endif
#endif
