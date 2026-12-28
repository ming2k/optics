#ifndef OPTICS_WINDOW_ANDROID_H
#define OPTICS_WINDOW_ANDROID_H

#include <optics/window/loop.h>

#ifdef __cplusplus
extern "C" {
#endif

struct android_app;

typedef struct optics_window_android_opts {
    struct android_app *app;
    /* Optional, runs on the glue looper during APP_CMD_SAVE_STATE. Return
     * borrowed bytes valid until the next callback. Keep state small, versioned
     * and non-sensitive. Read app->savedState before entering the loop. */
    const void *(*save_state)(size_t *size, void *user);
    void *user;
    /* Opt in only if all host resources can be recreated by a fresh start
     * after stop. One device restart is allowed per run. */
    bool recover_device;
} optics_window_android_opts;

/* Call from the NDK native_app_glue android_main before optics_window_run
 * or optics_app_run. The next run on this thread borrows app until destruction
 * of the NativeActivity. It owns app's command and input callbacks during the
 * run. Pass nullptr to clear a binding before starting. */
OPTICS_WINDOW_API void optics_window_android_bind(const optics_window_android_opts *opts);

/* NativeActivity's visible content rectangle in upright logical pixels.
 * Call on the window thread. Returns false and leaves *out untouched until
 * the OS reports a nonempty rectangle, or outside a live window. */
[[nodiscard]] OPTICS_WINDOW_API bool optics_window_android_content_rect(optics_gfx_rect *out);

#ifdef __cplusplus
}
#endif

#endif
