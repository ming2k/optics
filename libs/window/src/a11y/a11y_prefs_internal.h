/* a11y_prefs_internal.h — shared header for the accessibility-preference
 * watcher sources.
 *
 * Houses the backend-reserved watcher slot, mirroring
 * theme_watch_internal.h: the public optics_window_a11y_prefs_watch slot belongs to
 * the host; the platform backends (wayland/run.c / win32/run.c /
 * cocoa/run.m) register through optics_window_a11y_prefs__watch_backend so they can
 * drive ui directly without consuming the host's registration.
 *
 * Delivery contract: the callback runs on the window main thread, serialized
 * with the event loop (same guarantee as optics_window_color_scheme_changed_fn).
 *
 * Platform notify seams (no fd to poll; the OS pushes):
 *   Win32   optics_window_a11y_prefs_win32__notify_setting_change() — from
 *           WM_SETTINGCHANGE in win32/events.c's WndProc.
 *   Cocoa   an NSWorkspace accessibility-options observer, registered lazily by
 *           cocoa/a11y_prefs.m on the main run loop.
 *   Linux   the shared portal pump in linux/theme_watch_portal.c (no extra seam).
 */
#ifndef OPTICS_WINDOW_A11Y_PREFS_INTERNAL_H
#define OPTICS_WINDOW_A11Y_PREFS_INTERNAL_H

#include <optics/window/a11y_prefs.h>

/* Backend-reserved counterparts of optics_window_a11y_prefs_watch/unwatch. Only the
 * platform backends call these. Same return/delivery semantics as the
 * public API; independent of the host's public registration. */
int optics_window_a11y_prefs__watch_backend(optics_window_a11y_prefs_changed_fn cb, void *user);
void optics_window_a11y_prefs__unwatch_backend(void);

#if defined(_WIN32)
/* Called from win32/events.c's WndProc on WM_SETTINGCHANGE (main thread). */
void optics_window_a11y_prefs_win32__notify_setting_change(void);
#endif

#endif /* OPTICS_WINDOW_A11Y_PREFS_INTERNAL_H */
