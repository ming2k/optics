/*
 * window/state.h — host-driven window state for the active app.
 *
 * window owns the window; hosts request state changes through this API.
 * The window operated on is the one opened by the most recent
 * optics_window_run call on the calling thread ("the active window").
 *
 * All calls are thread-affine to optics_window_run and a no-op outside an
 * active app. Compositor policy is honoured: a tiling WM may ignore
 * minimize / maximize requests, and fullscreen may be deferred until
 * the user confirms. The window state observable to the host is
 * whatever the compositor actually configures.
 *
 * On backends without the underlying capability the calls degrade to
 * no-ops (no error is reported) — see ADR-0036 for the seam rationale.
 */
#ifndef OPTICS_WINDOW_STATE_H
#define OPTICS_WINDOW_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include <optics/window/loop.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================== */
/*  Window state                                                       */
/* ================================================================== */

/* Ownership of the window frame. NONE also covers headless and inactive
 * hosts. A client draws controls only for CLIENT outside fullscreen. */
typedef enum optics_window_decoration : uint32_t {
    OPTICS_WINDOW_DECORATION_NONE,
    OPTICS_WINDOW_DECORATION_NATIVE,
    OPTICS_WINDOW_DECORATION_CLIENT,
} optics_window_decoration;

/* One coherent snapshot of the last applied configuration. Requests do
 * not change it. Older xdg-shell versions without wm_capabilities allow
 * attempts at both operations. The compositor can still decline them. */
typedef struct optics_window_state {
    optics_window_decoration decoration;
    bool maximized;
    bool fullscreen;
    bool activated;
    bool resizing;
    bool can_minimize;
    bool can_maximize;
} optics_window_state;

/* Return the applied frame owner, state and available controls for the
 * active window. Outside a native run every field is zero. */
OPTICS_WINDOW_API optics_window_state optics_window_get_state(void);

typedef enum optics_window_resize_edge : uint32_t {
    OPTICS_WINDOW_RESIZE_TOP = 1,
    OPTICS_WINDOW_RESIZE_BOTTOM = 2,
    OPTICS_WINDOW_RESIZE_LEFT = 4,
    OPTICS_WINDOW_RESIZE_TOP_LEFT = 5,
    OPTICS_WINDOW_RESIZE_BOTTOM_LEFT = 6,
    OPTICS_WINDOW_RESIZE_RIGHT = 8,
    OPTICS_WINDOW_RESIZE_TOP_RIGHT = 9,
    OPTICS_WINDOW_RESIZE_BOTTOM_RIGHT = 10,
} optics_window_resize_edge;

/* Applied at the same configure boundary as optics_window_state. Edge
 * masks use the four cardinal optics_window_resize_edge bits. Tiling
 * describes adjacency, only constrained edges prohibit a resize. */
typedef struct optics_window_frame_hints {
    uint8_t tiled;
    uint8_t constrained;
    bool suspended;
    bool can_fullscreen;
    bool can_show_window_menu;
} optics_window_frame_hints;

/* Return the active window's applied edge, suspension and control hints. */
OPTICS_WINDOW_API optics_window_frame_hints optics_window_get_frame_hints(void);

/* Only during a secondary pointer press, in surface-local logical pixels.
 * Returns true if a request was sent. */
OPTICS_WINDOW_API bool optics_window_show_window_menu(int32_t x, int32_t y);

/* Start a client-frame resize on a primary pointer press. Native frames
 * handle their own edges. No effect outside an eligible pointer grab. */
OPTICS_WINDOW_API void optics_window_start_resize(optics_window_resize_edge edge);

/* Minimize (iconify) the active window. */
OPTICS_WINDOW_API void optics_window_minimize(void);

/* Ask the compositor to maximise the active window. */
OPTICS_WINDOW_API void optics_window_maximize(void);

/* Ask the compositor to un-maximise the active window. */
OPTICS_WINDOW_API void optics_window_unmaximize(void);

/* Enter fullscreen on the output the active window is currently on. */
OPTICS_WINDOW_API void optics_window_fullscreen(void);

/* Leave fullscreen. Restores the prior floating geometry. */
OPTICS_WINDOW_API void optics_window_unfullscreen(void);

/* Restore the window from minimised / maximised state (when allowed).
 * Equivalent to calling unmaximize + unfullscreen; provided as a
 * convenience for window menu items. */
OPTICS_WINDOW_API void optics_window_restore(void);

/* Request keyboard focus (raise / activate). Subject to compositor
 * policy; most compositors restrict focus stealing without a user
 * activation token. */
OPTICS_WINDOW_API void optics_window_focus(void);

/* Request the compositor to close the active window. optics_window_run
 * returns as if the user had clicked the close button. */
OPTICS_WINDOW_API void optics_window_close(void);

/* Request the compositor / window manager to start an interactive move
 * of the active window (e.g. initiated by a pointer drag on a custom
 * title bar or tab bar in client-side decoration mode).
 *
 * On Wayland, this issues an xdg_toplevel.move request using the seat and
 * serial of the current pointer interaction. On backends without
 * interactive move support, this call is a safe no-op. */
OPTICS_WINDOW_API void optics_window_start_move(void);

/* Update the active window's title (UTF-8). No-op when no window is active or
 * when `title` is nullptr. */
OPTICS_WINDOW_API void optics_window_set_title(const char *title);

/* ================================================================== */
/*  Size hints                                                         */
/* ================================================================== */

/* Configure the minimum and maximum logical window size the compositor
 * should respect. Pass 0 to clear the respective bound. Compositors
 * combine these with their own constraints (display size, layout, …). */
typedef struct optics_window_set_min_size_opts {
    int32_t width;
    int32_t height;
} optics_window_set_min_size_opts;

typedef struct optics_window_set_max_size_opts {
    int32_t width;
    int32_t height;
} optics_window_set_max_size_opts;

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts);
OPTICS_WINDOW_API void optics_window_set_max_size(const optics_window_set_max_size_opts *opts);

/* ================================================================== */
/*  Queries                                                            */
/* ================================================================== */

/* Snapshot of the active window's logical geometry. Out params are
 * optional (pass nullptr to skip). Returns false when no app is active. */
OPTICS_WINDOW_API bool optics_window_get_geometry(int32_t *out_width, int32_t *out_height);

/* Query the user's preferred system locale as a NUL-terminated BCP-47 tag
 * (e.g. "zh-CN", "en-US").
 *
 * Returns the number of bytes written (excluding the NUL terminator), or 0
 * when no locale is discoverable or `out_buf` is nullptr / `out_cap` < 2.
 * Linux reads LC_ALL / LC_MESSAGES / LANGUAGE / LANG; Win32 queries
 * GetUserDefaultLocaleName; macOS queries NSLocale.preferredLanguages. */
OPTICS_WINDOW_API size_t optics_window_query_system_locale(char *out_buf, size_t out_cap);

/* Submit a launcher-provided token to the active window on the event thread.
 * True means submitted, not that the compositor granted focus. Returns false
 * without a window, a non-empty token, or protocol support. */
OPTICS_WINDOW_API bool optics_window_activate_with_token(const char *token);

/* Request a window activation token (xdg-activation-v1 on Wayland) to pass
 * to an external or child process for seamless focus handoff.
 * Returns 0 on success with NUL-terminated token written into out_buf,
 * or -1 if unsupported, inactive, or creation fails. */
typedef struct optics_window_create_activation_token_opts {
    const char *app_id;
    char *out_buf;
    size_t out_cap;
} optics_window_create_activation_token_opts;

[[nodiscard]] OPTICS_WINDOW_API int
optics_window_create_activation_token(const optics_window_create_activation_token_opts *opts);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_WINDOW_STATE_H */
