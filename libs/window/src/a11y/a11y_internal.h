/* a11y_internal.h — shared header for the AT-SPI bridge sources.
 *
 * Houses the OPTICS_WINDOW_HAVE_ATSPI gate so linux/a11y_atspi.c (real bridge) and
 * a11y_stub.c (fallback) stay mutually exclusive, and declares the
 * internal seams consumed by the platform backend.
 *
 * Event-loop integration point (Linux/AT-SPI only): the bridge answers
 * AT-SPI method calls from an sd-bus connection. Backends whose event
 * loop can poll a Unix fd (Wayland) add optics_window_a11y__fd() to their poll set
 * — with the mask from optics_window_a11y__poll_events(), never a hard-coded
 * POLLIN, or the level-triggered socket spins the loop — and call
 * optics_window_a11y__pump() when it is signalled. All three are event-loop-thread
 * only, which keeps every method handler and optics_window_a11y_update() on one
 * thread: AT-SPI reads of the semantic snapshot stay ordered with the
 * per-frame writes, exactly as the ui contract requires.
 *
 * Win32/Cocoa backends do NOT use this point: their OS accessibility
 * transports (UI Automation / NSAccessibility) are not pollable fds, so
 * those platforms ship their own bridge files satisfying <optics/window/a11y.h>
 * (until then, a11y_stub.c is compiled and the bridge is inert).
 */
#ifndef OPTICS_WINDOW_A11Y_INTERNAL_H
#define OPTICS_WINDOW_A11Y_INTERNAL_H

#include <optics/gfx/math.h>
#include <optics/window/host.h>
#include <stdbool.h>

/* Which accessibility transport this build links (ADR-0191). Exactly one bridge
 * per platform is compiled — linux/a11y_atspi.c (Linux), win32/a11y.c (Windows),
 * cocoa/a11y.m (macOS) or a11y_stub.c (otherwise) — so the compile-time
 * capability answer and the entry points cannot disagree. Every bridge defines it
 * true; the stub defines it false. */
extern const bool optics_window_a11y_bridge_present;

/* Poll integration for fd-capable backends (see header comment). -1 / 0 /
 * no-op respectively when the bridge is not running. Not part of the
 * public <optics/window/a11y.h> surface; hidden visibility. */
int optics_window_a11y__fd(void);
short optics_window_a11y__poll_events(void);
void optics_window_a11y__pump(void);

/* Win32: answer WM_GETOBJECT{UiaRootObjectId} from the window procedure. Returns
 * true when the bridge produced `out`, false when the message is not the bridge's
 * (the caller then falls through to DefWindowProcW). Declared here rather than in
 * <optics/window/a11y.h> because it takes HWND/WPARAM/LPARAM: the backend is the
 * only caller, and it already includes <windows.h>. The Win32 bridge defines it;
 * other platforms must not call it. */
#ifdef _WIN32
#include <windows.h>
bool optics_window_a11y__win32_getobject(HWND hwnd, WPARAM wparam, LPARAM lparam, LRESULT *out);
#endif

#endif /* OPTICS_WINDOW_A11Y_INTERNAL_H */
