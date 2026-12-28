/* Static feature discovery. Meson selects one native backend (ADR-0044).
 * Desktop services can also depend on separately linked transports. */
#include <optics/window/capability.h>

#include "a11y/a11y_internal.h" /* optics_window_a11y_bridge_present (ADR-0191) */

/* ------------------------------------------------------------------ */
/*  Backend identity                                                  */
/* ------------------------------------------------------------------ */

#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
#define OPTICS_WINDOW_BACKEND_NAME "wayland"
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
#define OPTICS_WINDOW_BACKEND_NAME "win32"
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
#define OPTICS_WINDOW_BACKEND_NAME "cocoa"
#elif defined(OPTICS_WINDOW_BACKEND_ANDROID)
#define OPTICS_WINDOW_BACKEND_NAME "android"
#else
#define OPTICS_WINDOW_BACKEND_NAME "none"
#endif

const char *optics_window_backend_name(void) {
    return OPTICS_WINDOW_BACKEND_NAME;
}

bool optics_window_supports(optics_window_capability cap) {
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    constexpr bool wayland = true;
#else
    constexpr bool wayland = false;
#endif
#if defined(OPTICS_WINDOW_BACKEND_WIN32)
    constexpr bool win32 = true;
#else
    constexpr bool win32 = false;
#endif
#if defined(OPTICS_WINDOW_BACKEND_COCOA)
    constexpr bool cocoa = true;
#else
    constexpr bool cocoa = false;
#endif
#if defined(OPTICS_WINDOW_HAVE_PORTAL_WATCH)
    constexpr bool portal = true;
#else
    constexpr bool portal = false;
#endif

#if defined(OPTICS_WINDOW_BACKEND_ANDROID)
    constexpr bool android = true;
#else
    constexpr bool android = false;
#endif

    switch (cap) {
    case OPTICS_WINDOW_CAP_CLIPBOARD:
        return wayland || win32 || cocoa || android;
    case OPTICS_WINDOW_CAP_WINDOW_CONTROL:
    case OPTICS_WINDOW_CAP_DROP_TARGET:
    case OPTICS_WINDOW_CAP_DRAG_SOURCE:
        return wayland || win32 || cocoa;
    case OPTICS_WINDOW_CAP_FILE_DIALOG:
    case OPTICS_WINDOW_CAP_THEME_WATCH:
        return (wayland && portal) || win32 || cocoa;
    case OPTICS_WINDOW_CAP_A11Y:
        return optics_window_a11y_bridge_present;
    case OPTICS_WINDOW_CAP_PRIMARY_SELECTION:
    case OPTICS_WINDOW_CAP_TABLET:
    case OPTICS_WINDOW_CAP_ACTIVATION_TOKEN:
        return wayland;
    case OPTICS_WINDOW_CAP_DECORATIONS:
        /* Wayland negotiates this per window. See optics_window_get_state. */
        return win32 || cocoa;
    case OPTICS_WINDOW_CAP_FRACTIONAL_SCALE:
        return wayland || win32 || android;
    }
    return false; /* Unknown values from a newer caller. */
}
