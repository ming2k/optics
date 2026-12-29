/*
 * app/app.h — the application shell: ui running in a native window.
 *
 * window owns the window, the event pump and the frame cadence and depends on
 * gfx only. ui is a headless UI engine and depends on no windowing system.
 * app is the one place the two meet: it implements window's UI-host seam
 * (<optics/window/host.h>) over a ui context, once, for every platform backend.
 *
 *     optics_app_run(&(optics_app_opts){
 *         .title = "Hello",
 *         .build = build,          // immediate-mode ui widgets, every frame
 *     });
 *
 * What app does on the application's behalf:
 *   - creates the ui context on window's device and releases it in order;
 *   - folds optics_window_input into optics_ui_input and runs optics_ui_begin / build /
 * optics_ui_end;
 *   - publishes ui snapshots to window's presentation pipeline;
 *   - maps the OS colour scheme and accessibility preferences onto the theme;
 *   - wires the ui clipboard and drag source to the window's;
 *   - exposes the ui semantic tree to the platform accessibility bridge.
 *
 * Window, cursor, file-dialog and capability APIs are window's and are used
 * directly (<optics/window.h>).
 */
#ifndef OPTICS_APP_H
#define OPTICS_APP_H

#include <stdbool.h>
#include <stdint.h>

#include <optics/gfx/core.h>
#include <optics/ui.h>
#include <optics/window.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && !defined(OPTICS_APP_STATIC)
#ifdef OPTICS_APP_BUILDING
#define OPTICS_APP_API __declspec(dllexport)
#else
#define OPTICS_APP_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define OPTICS_APP_API __attribute__((visibility("default")))
#else
#define OPTICS_APP_API
#endif

#define OPTICS_APP_VERSION_MAJOR 0
#define OPTICS_APP_VERSION_MINOR 0
#define OPTICS_APP_VERSION_PATCH 136

/* Packed integer version, monotonic — identical layout to
 * OPTICS_GFX_VERSION_NUMBER (major in bits 16..23, minor 8..15, patch 0..7). */
#define OPTICS_APP_VERSION_NUMBER                                                                  \
    (((uint32_t)OPTICS_APP_VERSION_MAJOR << 16) | ((uint32_t)OPTICS_APP_VERSION_MINOR << 8) |      \
     (uint32_t)OPTICS_APP_VERSION_PATCH)

OPTICS_APP_API void optics_app_version(int *major, int *minor, int *patch);
OPTICS_APP_API uint32_t optics_app_version_number(void);
OPTICS_APP_API bool optics_app_version_check(int major, int minor, int patch);
OPTICS_APP_API const char *optics_app_version_string(void);

/* Per-frame build callback. `ui` is live inside an open optics_ui_begin/optics_ui_end
 * pair; `in` is the input ui is consuming this frame (read-only — filter
 * events in `on_event`, before they are folded). */
typedef void (*optics_app_build_fn)(optics_ui *ui, const optics_ui_input *in, void *user);

/* Application-resource lifecycle. `start` runs once the device and the ui
 * context exist and before the first frame; returning false aborts the run.
 * `stop` runs after the frame loop while both are still alive, and only when
 * `start` was absent or returned true. The ui context is released after
 * `stop`, and that is when per-node state destructors (ADR-0198) run for
 * nodes still alive: anything a destructor reaches must outlive `stop`, so
 * keep it in `user` storage that outlives optics_app_run. */
typedef bool (*optics_app_start_fn)(optics_ui *ui, optics_gfx_device *device, void *user);
typedef void (*optics_app_stop_fn)(optics_ui *ui, optics_gfx_device *device, void *user);

/* Live-region announcement sink (ADR-0191). `text` is borrowed for the call. */
typedef void (*optics_app_announce_fn)(const char *text, optics_ui_announcement_priority priority,
                                       void *user);

/* Semantic interaction feedback sink (ADR-0213). `event` is borrowed for the
 * call; map it to audio, haptics, or telemetry in host code. */
typedef void (*optics_app_feedback_fn)(const optics_ui_feedback_event *event, void *user);

/* Runtime DevTools activation policy (ADR-0195). Only takes effect when the
 * library is built with DevTools enabled (-Ddevtools=enabled, or auto in debug
 * builds). Release builds compile DevTools out completely. */
typedef enum optics_app_devtools_mode : uint32_t {
    OPTICS_APP_DEVTOOLS_OFF = 0, /* default: disabled */
    OPTICS_APP_DEVTOOLS_ENV = 1, /* enabled when OPTICS_DEVTOOLS=1 or =open */
    OPTICS_APP_DEVTOOLS_ON = 2,  /* platform shortcut active immediately */
} optics_app_devtools_mode;

typedef struct optics_app_opts {
    const char *title;  /* window title (UTF-8, optional)        */
    const char *app_id; /* desktop application id (optional)     */
    int32_t width;      /* initial logical width (0 = default)   */
    int32_t height;     /* initial logical height (0 = default)  */
    bool dark;          /* force dark; false = follow the system */
    bool log_raw;       /* log folded input to stderr            */
    bool no_clear;      /* keep content rendered in `prepare`    */
    bool
        client_side_decorations; /* Wayland host draws its own controls, without negotiating SSD. */
    optics_window_event_fn on_event;  /* pre-fold event interception (optional) */
    optics_app_start_fn start;        /* resource setup (optional)             */
    optics_app_stop_fn stop;          /* resource teardown (optional)          */
    optics_app_build_fn build;        /* per-frame UI build (optional)         */
    optics_window_record_fn record;   /* host canvas content under the UI (optional) */
    optics_window_prepare_fn prepare; /* pre-canvas GPU pass (optional)        */
    void *user;                       /* passed to every callback              */
    /* Runtime in-process DevTools (ADR-0195). Off by default. The toggle is
     * Ctrl+Shift+I under the PC key convention and Cmd+Option+I under MAC. */
    optics_app_devtools_mode devtools;
    /* Live-region sink (ADR-0191). The app drains ui's bounded announcement
     * ring once per frame and hands each message to this callback; the host
     * decides which platform transport (if any) turns it into speech. Null =
     * announcements are drained and discarded, so the ring never grows stale. */
    optics_app_announce_fn announce;
    /* Text-editing and shortcut key bindings for the ui context (ADR-0202);
     * zero = the platform's own. It also selects the devtools toggle above. */
    optics_ui_key_convention key_convention;
    /* Interaction feedback sink (ADR-0213). The app drains ui's bounded
     * feedback ring once per frame after optics_ui_end and hands each event
     * to this callback. Null = events are drained and discarded so stale
     * entries never carry into the next frame. */
    optics_app_feedback_fn feedback;
} optics_app_opts;

/* Run the application until its window closes. Returns 0 on success, non-zero
 * on platform failure (no display, GPU initialisation failure, ...). Blocks
 * the calling thread; every callback runs on it. */
[[nodiscard]] OPTICS_APP_API int optics_app_run(const optics_app_opts *opts);

/* ================================================================== */
/*  Active Application Runtime Controls (ADR-0172)                    */
/* ================================================================== */

/* Callback posted to the application main thread via `optics_app_post`. */
typedef void (*optics_app_main_fn)(void *user);

/* Request the active application window to close cleanly. */
OPTICS_APP_API void optics_app_quit(void);

/* Request one more frame at the display's active animation cadence. */
OPTICS_APP_API void optics_app_request_frame(void);

/* Thread-safe: post `fn(user)` to run on the application main thread.
 * Returns 0 if queued, -1 if no application loop is active. */
[[nodiscard]] OPTICS_APP_API int optics_app_post(optics_app_main_fn fn, void *user);

/* Query the active application window's logical size. Returns false outside
 * an active run. */
OPTICS_APP_API bool optics_app_get_geometry(int32_t *out_width, int32_t *out_height);

/* Toggle runtime DevTools on the active application (ADR-0195). No-op when
 * DevTools are compiled out or disabled for the run. */
OPTICS_APP_API void optics_app_toggle_devtools(void);

/* Whether the active application currently resolves to the dark scheme: true
 * when forced dark, otherwise the live system preference (no preference reads
 * as dark). Hosts that paint their own palette poll this each frame to follow
 * desktop light/dark switches without a second watcher; it is a field read.
 * Returns the system default when no application loop is active. */
OPTICS_APP_API bool optics_app_prefers_dark(void);

/* ================================================================== */
/*  Headless Application Session                                      */
/* ================================================================== */

typedef struct optics_app_headless optics_app_headless;

typedef struct optics_app_headless_opts {
    optics_app_opts app; /* application options (callbacks, size, theme, devtools) */
    float scale;         /* device-pixel ratio (<= 0 = 1.0)                       */
    bool gpu;            /* false = CPU canvas; true = Vulkan offscreen           */
} optics_app_headless_opts;

/* Create and start a headless application session for `opts` without opening
 * an OS window or connecting to a display server. */
[[nodiscard]] OPTICS_APP_API optics_gfx_result
optics_app_headless_create(const optics_app_headless_opts *opts, optics_app_headless **out);

/* Stop and destroy a headless application session. Safe to call with nullptr. */
OPTICS_APP_API void optics_app_headless_destroy(optics_app_headless *session);

/* Advance the headless application by one deterministic frame of `dt_seconds`
 * (<= 0 uses 1/60 s), keeping active-application runtime controls bound. */
[[nodiscard]] OPTICS_APP_API optics_gfx_result
optics_app_headless_step(optics_app_headless *session, float dt_seconds);

/* Borrow the underlying headless window session for event injection, pixel
 * readback, close/frame queries, and semantic accessibility tree walks. */
[[nodiscard]] OPTICS_APP_API optics_window_headless *
optics_app_headless_window(optics_app_headless *session);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_APP_H */
