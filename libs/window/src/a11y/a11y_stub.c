/* a11y_stub.c — fallback when libsystemd is not available.
 *
 * All optics_window_a11y_* entry points report the bridge as unavailable. Callers
 * fall back to the contract-only behaviour: the ui semantic tree still
 * exists and is walked per frame, but no AT-SPI client sees it.
 */

#include "a11y/a11y_internal.h"

#ifndef OPTICS_WINDOW_HAVE_ATSPI

#include <optics/window/a11y.h>

/* The capability answer is this symbol, not a table literal (ADR-0191). */
const bool optics_window_a11y_bridge_present = false;

OPTICS_WINDOW_API int optics_window_a11y_init(void) {
    return -1;
}
OPTICS_WINDOW_API bool optics_window_a11y_is_active(void) {
    return false;
}
OPTICS_WINDOW_API int optics_window_a11y_update(const optics_window_ui_host *ui) {
    (void)ui;
    return -1;
}
OPTICS_WINDOW_API void optics_window_a11y_shutdown(void) { /* no-op */ }

/* Stub: no bridge → nothing to poll/pump. */
int optics_window_a11y__fd(void) {
    return -1;
}
short optics_window_a11y__poll_events(void) {
    return 0;
}
void optics_window_a11y__pump(void) { /* no-op */ }

#endif /* !OPTICS_WINDOW_HAVE_ATSPI */
