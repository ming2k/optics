/* cocoa/a11y_prefs.m — system accessibility-preference query + watch (Cocoa).
 *
 * Query (AppKit, main-thread-safe reads):
 *   reduced_motion  NSWorkspace.accessibilityDisplayShouldReduceMotion
 *   high_contrast   NSWorkspace.accessibilityDisplayShouldIncreaseContrast
 *   text_scale      no direct global knob on macOS (Dynamic Type is a
 *                   per-app SwiftUI/UITextScaling concept); the closest
 *                   system-global signal is the "Large text" accessibility
 *                   Quick Action, which changes the display resolution —
 *                   already surfaced as a scale change via
 *                   windowDidChangeBackingProperties. Report 1.0: honest
 *                   absence rather than an invented factor.
 *
 * Live watch: NSWorkspace posts NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
 * on the main run loop — the window app loop already drains that run loop in
 * cocoa/run.m, so an NSNotificationCenter observer delivers on the window
 * main thread directly (no wakeup-seam detour needed). Contrast changes
 * also surface as a distributed notification; the workspace one covers it.
 */

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include "a11y/a11y_prefs_internal.h"

#include <optics/window/a11y_prefs.h>

/* Registered watchers, touched on the window main thread only. Two
 * independent slots: the host's public one and the platform backend's. */
static optics_window_a11y_prefs_changed_fn g_cb = nullptr;
static void *g_user = nullptr;
static optics_window_a11y_prefs_changed_fn g_backend_cb = nullptr;
static void *g_backend_user = nullptr;
static optics_window_a11y_prefs g_last;
static id g_observer = nil;

OPTICS_WINDOW_API optics_window_a11y_prefs optics_window_a11y_prefs_query(void) {
    optics_window_a11y_prefs p = {
        .reduced_motion = false, .high_contrast = false, .text_scale = 1.0f};
    NSWorkspace *ws = [NSWorkspace sharedWorkspace];
    p.reduced_motion = ws.accessibilityDisplayShouldReduceMotion;
    p.high_contrast = ws.accessibilityDisplayShouldIncreaseContrast;
    return p;
}

static void deliver_now(void) {
    optics_window_a11y_prefs now = optics_window_a11y_prefs_query();
    if (now.reduced_motion != g_last.reduced_motion || now.high_contrast != g_last.high_contrast ||
        now.text_scale != g_last.text_scale) {
        g_last = now;
        if (g_cb)
            g_cb(&now, g_user);
        if (g_backend_cb)
            g_backend_cb(&now, g_backend_user);
    }
}

static int ensure_observer(void) {
    if (g_observer != nil)
        return 0;
    /* NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification is
     * delivered on the workspace's notification centre, which forwards to the
     * main run loop — exactly where the window app loop drains events
     * (cocoa/run.m nextEventMatchingMask). */
    g_observer = [[[NSWorkspace sharedWorkspace] notificationCenter]
        addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                  (void)note;
                  deliver_now();
                }];
    return g_observer != nil ? 0 : -1;
}

static void drop_observer(void) {
    if (g_observer != nil) {
        [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:g_observer];
        g_observer = nil;
    }
}

OPTICS_WINDOW_API int optics_window_a11y_prefs_watch(optics_window_a11y_prefs_changed_fn cb,
                                                     void *user) {
    if (!cb)
        return -1;
    if (ensure_observer() != 0)
        return -1;
    g_cb = cb;
    g_user = user;
    g_last = optics_window_a11y_prefs_query();
    return 0;
}

OPTICS_WINDOW_API void optics_window_a11y_prefs_unwatch(void) {
    g_cb = nullptr;
    g_user = nullptr;
    if (!g_backend_cb)
        drop_observer();
}

int optics_window_a11y_prefs__watch_backend(optics_window_a11y_prefs_changed_fn cb, void *user) {
    if (!cb)
        return -1;
    if (ensure_observer() != 0)
        return -1;
    g_backend_cb = cb;
    g_backend_user = user;
    g_last = optics_window_a11y_prefs_query();
    return 0;
}

void optics_window_a11y_prefs__unwatch_backend(void) {
    g_backend_cb = nullptr;
    g_backend_user = nullptr;
    if (!g_cb)
        drop_observer();
}
