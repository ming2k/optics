/* capability.c — static feature discovery (see window/capability.h).
 *
 * One translation unit, no backend headers: the backend answers are
 * compile-time constants chosen by the OPTICS_WINDOW_BACKEND_* defines that meson
 * sets per target (ADR-0044). Keeping every capability answer in this
 * single table is the point — a capability that is not wired here is
 * reported as unsupported everywhere, consistently, instead of being
 * discovered per-call by silence.
 */

#include <optics/window/capability.h>

#include "a11y_internal.h" /* optics_window_a11y_bridge_present (ADR-0191) */

/* ------------------------------------------------------------------ */
/*  Backend identity                                                  */
/* ------------------------------------------------------------------ */

#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
#define OPTICS_WINDOW_BACKEND_NAME "wayland"
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
#define OPTICS_WINDOW_BACKEND_NAME "win32"
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
#define OPTICS_WINDOW_BACKEND_NAME "cocoa"
#else
#define OPTICS_WINDOW_BACKEND_NAME "none"
#endif

const char *optics_window_backend_name(void) {
    return OPTICS_WINDOW_BACKEND_NAME;
}

/* ------------------------------------------------------------------ */
/*  Capability table                                                  */
/* ------------------------------------------------------------------ */
/* Tablet is Wayland-only because the protocol surface (zwp_tablet_v2)
 * is only wired there; pen input degrades to synthesized mouse events
 * elsewhere. Primary selection is Wayland-only by platform design.
 * Fractional scale: Win32 carries true per-monitor DPI into the scale
 * factor today; Wayland quantizes to the nearest integer buffer scale
 * and Cocoa reports integer backingScaleFactor (ADR-0067). */

static const int capability_caps_wayland[] = {
    1, /* OPTICS_WINDOW_CAP_WINDOW_CONTROL  */
    1, /* OPTICS_WINDOW_CAP_THEME_WATCH     */
    /* OPTICS_WINDOW_CAP_A11Y is answered by the bridge itself, below:
     * capability must never claim a transport this build does not link
     * (ADR-0191). Slot kept for the table's shape. */
    0, /* OPTICS_WINDOW_CAP_A11Y — see optics_window_supports */
    1, /* OPTICS_WINDOW_CAP_FILE_DIALOG     */
    1, /* OPTICS_WINDOW_CAP_CLIPBOARD       */
    1, /* OPTICS_WINDOW_CAP_PRIMARY_SELECTION */
    1, /* OPTICS_WINDOW_CAP_TABLET          */
    1, /* OPTICS_WINDOW_CAP_DROP_TARGET     */
    0, /* OPTICS_WINDOW_CAP_DECORATIONS — runtime: requires the compositor's
        * xdg-decoration protocol; the static answer is "not guaranteed".
        * A runtime-refined variant can flip this when the globals land. */
    0, /* OPTICS_WINDOW_CAP_FRACTIONAL_SCALE */
    1, /* OPTICS_WINDOW_CAP_DRAG_SOURCE     */
    1, /* OPTICS_WINDOW_CAP_ACTIVATION_TOKEN */
};

#if defined(OPTICS_WINDOW_BACKEND_WIN32)
static const int capability_caps_win32[] = {
    1, /* WINDOW_CONTROL  */
    1, /* THEME_WATCH     */
    0, /* A11Y — answered by the linked bridge, not this table (ADR-0191) */
    1, /* FILE_DIALOG     */
    1, /* CLIPBOARD       */
    0, /* PRIMARY_SELECTION — platform has none */
    0, /* TABLET          */
    1, /* DROP_TARGET — OLE IDropTarget (ADR-0086) */
    1, /* DECORATIONS — native */
    1, /* FRACTIONAL_SCALE — per-monitor DPI v2 */
    1, /* DRAG_SOURCE — OLE DoDragDrop (ADR-0086) */
    0, /* ACTIVATION_TOKEN */
};
#endif

#if defined(OPTICS_WINDOW_BACKEND_COCOA)
static const int capability_caps_cocoa[] = {
    1, /* WINDOW_CONTROL  */
    1, /* THEME_WATCH     */
    0, /* A11Y — answered by the linked bridge, not this table (ADR-0191) */
    1, /* FILE_DIALOG     */
    1, /* CLIPBOARD       */
    0, /* PRIMARY_SELECTION */
    0, /* TABLET          */
    1, /* DROP_TARGET — NSDraggingDestination (ADR-0086) */
    1, /* DECORATIONS — native */
    0, /* FRACTIONAL_SCALE — integer backingScaleFactor */
    1, /* DRAG_SOURCE — NSDraggingSource (ADR-0086) */
    0, /* ACTIVATION_TOKEN */
};
#endif

#define OPTICS_WINDOW_CAP_COUNT                                                                    \
    ((int)(sizeof(capability_caps_wayland) / sizeof(capability_caps_wayland[0])))

/* Compile-time guard: every table must answer every capability. A new
 * enum value that is not wired into all three tables fails the build
 * here rather than reading out of bounds at runtime. (The no-backend
 * fallback answers 0 inline in optics_window_supports below.) */
#if defined(OPTICS_WINDOW_BACKEND_WIN32)
static_assert(sizeof(capability_caps_win32) == sizeof(capability_caps_wayland),
              "capability table drift");
#endif
#if defined(OPTICS_WINDOW_BACKEND_COCOA)
static_assert(sizeof(capability_caps_cocoa) == sizeof(capability_caps_wayland),
              "capability table drift");
#endif

bool optics_window_supports(optics_window_capability cap) {
    if ((int)cap < 0 || (int)cap >= OPTICS_WINDOW_CAP_COUNT)
        return false; /* forward-compat: unknown newer values */
    /* A11Y is answered by the linked bridge, not by a table literal: a Wayland
     * build without libsystemd compiles a11y_stub.c and must answer false
     * (ADR-0191). The symbol is const, so the answer stays static per build. */
    if (cap == OPTICS_WINDOW_CAP_A11Y)
        return optics_window_a11y_bridge_present;
#if defined(OPTICS_WINDOW_BACKEND_WAYLAND)
    return capability_caps_wayland[(int)cap] != 0;
#elif defined(OPTICS_WINDOW_BACKEND_WIN32)
    return capability_caps_win32[(int)cap] != 0;
#elif defined(OPTICS_WINDOW_BACKEND_COCOA)
    return capability_caps_cocoa[(int)cap] != 0;
#else
    return false; /* no backend compiled in: every capability unsupported */
#endif
}
