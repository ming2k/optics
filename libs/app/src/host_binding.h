/* host_binding.h — the ui ↔ optics_window_ui_host binding, without the window.
 *
 * optics_app_run is this binding handed to optics_window_run. Keeping the binding
 * separate from the run call is what lets tests drive the whole seam
 * headlessly: start, frames, snapshots, deliveries and teardown, with no
 * compositor. */
#ifndef OPTICS_APP_HOST_BINDING_H
#define OPTICS_APP_HOST_BINDING_H

#include <optics/app.h>
#include <optics/ui/devtools.h>
#include <optics/window/host.h>

typedef struct ap_app {
    const optics_app_opts *opts;
    optics_ui *ui;
    optics_gfx_device *device;
    optics_window_ui_services services;
    bool dark;          /* the scheme the theme currently follows       */
    bool high_contrast; /* the raised-contrast variant is applied       */
    bool app_started;   /* opts->start ran (or was absent) successfully */

#if OPTICS_DEVTOOLS_ENABLED
    /* Runtime DevTools (ADR-0195). Host-owned state, fed by the damage query
     * the window already asks for and the shell's own build timing, and
     * rendered after the application's build. */
    bool devtools_active;
    optics_ui_devtools_state devtools;
    optics_gfx_rect devtools_damage[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    uint32_t devtools_damage_count;
    bool devtools_damage_known;
    /* Wall time of the previous ui build (begin through end), measured on
     * optics_window_now_ns; 0 until one frame has run. */
    float devtools_cpu_frame_ms;
#endif
} ap_app;

/* Initialise `app` for `opts` and return the host table bound to it. Both
 * must outlive every call made through the table. */
[[nodiscard]] optics_window_ui_host optics_app__bind(ap_app *app, const optics_app_opts *opts);

#endif /* OPTICS_APP_HOST_BINDING_H */
