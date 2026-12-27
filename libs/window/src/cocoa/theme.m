/* cocoa/theme.m — system colour-scheme query + live watching (macOS).
 *
 * Startup query reads NSApplication.effectiveAppearance:
 * bestMatchFromAppearancesWithNames: against DarkAqua decides dark/light.
 * Live watching is KVO on the same property: AppKit updates
 * effectiveAppearance on the main thread while processing events, so the
 * observer callback already runs on the window main thread and can invoke the
 * optics_window_color_scheme_changed_fn directly (theme.h contract: callbacks run on
 * the thread executing optics_window_run, serialized with the event loop). A
 * defensive off-main-thread fallback routes through the wakeup seam
 * (platform_wakeup.h) in case AppKit ever delivers the change elsewhere.
 *
 * Compiled with ARC (see the darwin branch in libs/window/meson.build).
 *
 * UNVERIFIED ASSUMPTIONS (no Apple SDK on the authoring machine):
 *  1. NSApplication.effectiveAppearance is KVO-observable (documented by
 *     Apple; the key path is "effectiveAppearance").
 *  2. KVO delivery happens on the main thread in practice. The fallback
 *     path covers the exception, at the cost of one wakeup post.
 *  3. bestMatchFromAppearancesWithNames: with exactly {DarkAqua, Aqua}
 *     always returns one of the two; anything non-DarkAqua is treated as
 *     light.
 */

#import <Cocoa/Cocoa.h>

#include "platform_wakeup.h"
#include "theme_watch_internal.h"

#include <optics/window/state.h>
#include <optics/window/theme.h>

#include <stdlib.h>

/* ------------------------------------------------------------------ */
/*  Query                                                              */
/* ------------------------------------------------------------------ */

static optics_window_color_scheme current_scheme(void) {
    NSAppearance *appearance = [[NSApplication sharedApplication] effectiveAppearance];
    NSAppearanceName best = [appearance
        bestMatchFromAppearancesWithNames:@[ NSAppearanceNameDarkAqua, NSAppearanceNameAqua ]];
    if ([best isEqualToString:NSAppearanceNameDarkAqua])
        return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
    return OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
}

OPTICS_WINDOW_API optics_window_color_scheme optics_window_query_system_color_scheme(void) {
    return current_scheme();
}

OPTICS_WINDOW_API bool optics_window_system_prefers_dark(void) {
    optics_window_color_scheme s = optics_window_query_system_color_scheme();
    return s == OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK ||
           s == OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
}

OPTICS_WINDOW_API size_t optics_window_query_system_locale(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap < 2)
        return 0;
    @autoreleasepool {
        NSArray<NSString *> *langs = [NSLocale preferredLanguages];
        NSString *first = langs.firstObject;
        if (!first)
            return 0;
        const char *utf8 = [first UTF8String];
        if (!utf8 || utf8[0] == '\0')
            return 0;
        size_t n = 0;
        for (const char *p = utf8; *p != '\0' && n + 1 < out_cap; p++) {
            out_buf[n++] = (*p == '_') ? '-' : *p;
        }
        out_buf[n] = '\0';
        return n;
    }
}

/* ------------------------------------------------------------------ */
/*  Live watching (KVO on NSApp.effectiveAppearance)                   */
/* ------------------------------------------------------------------ */

/* One watcher per process, carrying TWO independent registrations: the
 * host's public slot (optics_window_color_scheme_watch) and the platform backend's
 * internal slot (optics_window_theme__watch_backend, theme_watch_internal.h) — the
 * backend's apply-to-ui registration must not consume or overwrite the
 * host's. The observer object owns both cb/user pairs; the context pointer
 * distinguishes our observation from any subclass's. */
@interface OpticsThemeWatcher : NSObject {
  @public
    optics_window_color_scheme_changed_fn cb;
    void *user;
    optics_window_color_scheme_changed_fn backend_cb;
    void *backend_user;
    bool observing;
}
@end

static OpticsThemeWatcher *g_theme_watcher = nil;

/* Fallback delivery for the (unexpected) case the KVO callback fires off
 * the main thread: heap-carried record drained by the wakeup seam on the
 * loop thread. Dropped when no loop is registered (post returns -1). */
typedef struct theme_delivery {
    optics_window_color_scheme_changed_fn cb;
    void *user;
    optics_window_color_scheme_changed_fn backend_cb;
    void *backend_user;
    optics_window_color_scheme scheme;
} theme_delivery;

static void theme_deliver_on_main(void *p) {
    theme_delivery *d = p;
    if (d->cb)
        d->cb(d->scheme, d->user);
    if (d->backend_cb)
        d->backend_cb(d->scheme, d->backend_user);
    free(d);
}

@implementation OpticsThemeWatcher

/* Deliver one scheme change to both registered slots, on the main thread
 * if we are already on it, else through the wakeup seam. */
- (void)deliver {
    optics_window_color_scheme scheme = current_scheme();
    if ([NSThread isMainThread]) {
        if (cb)
            cb(scheme, user);
        if (backend_cb)
            backend_cb(scheme, backend_user);
        return;
    }
    theme_delivery *d = malloc(sizeof *d);
    if (!d)
        return;
    d->cb = cb;
    d->user = user;
    d->backend_cb = backend_cb;
    d->backend_user = backend_user;
    d->scheme = scheme;
    if (optics_window_platform_wakeup_post(theme_deliver_on_main, d) != 0)
        free(d);
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context {
    if (context != &g_theme_watcher) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    if (!cb && !backend_cb)
        return;
    [self deliver];
}

@end

OPTICS_WINDOW_API int optics_window_color_scheme_watch(optics_window_color_scheme_changed_fn cb_,
                                                       void *user_) {
    NSApplication *app = [NSApplication sharedApplication];
    if (!g_theme_watcher)
        g_theme_watcher = [OpticsThemeWatcher new];
    g_theme_watcher->cb = cb_;
    g_theme_watcher->user = user_;
    if (!g_theme_watcher->observing) {
        [app addObserver:g_theme_watcher
              forKeyPath:@"effectiveAppearance"
                 options:NSKeyValueObservingOptionNew
                 context:&g_theme_watcher];
        g_theme_watcher->observing = true;
    }
    return 0;
}

OPTICS_WINDOW_API void optics_window_color_scheme_unwatch(void) {
    if (!g_theme_watcher)
        return;
    g_theme_watcher->cb = nullptr;
    g_theme_watcher->user = nullptr;
    /* The observer stays live while the backend slot is registered. */
    if (g_theme_watcher->observing && !g_theme_watcher->backend_cb) {
        [[NSApplication sharedApplication] removeObserver:g_theme_watcher
                                               forKeyPath:@"effectiveAppearance"
                                                  context:&g_theme_watcher];
        g_theme_watcher->observing = false;
        g_theme_watcher = nil;
    }
    /* removeObserver is synchronous and we are on the main thread: no
     * callback can fire after this returns (theme.h contract). */
}

int optics_window_theme__watch_backend(optics_window_color_scheme_changed_fn cb_, void *user_) {
    if (!cb_)
        return -1;
    NSApplication *app = [NSApplication sharedApplication];
    if (!g_theme_watcher)
        g_theme_watcher = [OpticsThemeWatcher new];
    g_theme_watcher->backend_cb = cb_;
    g_theme_watcher->backend_user = user_;
    if (!g_theme_watcher->observing) {
        [app addObserver:g_theme_watcher
              forKeyPath:@"effectiveAppearance"
                 options:NSKeyValueObservingOptionNew
                 context:&g_theme_watcher];
        g_theme_watcher->observing = true;
    }
    return 0;
}

void optics_window_theme__unwatch_backend(void) {
    if (!g_theme_watcher)
        return;
    g_theme_watcher->backend_cb = nullptr;
    g_theme_watcher->backend_user = nullptr;
    if (g_theme_watcher->observing && !g_theme_watcher->cb) {
        [[NSApplication sharedApplication] removeObserver:g_theme_watcher
                                               forKeyPath:@"effectiveAppearance"
                                                  context:&g_theme_watcher];
        g_theme_watcher->observing = false;
        g_theme_watcher = nil;
    }
}
