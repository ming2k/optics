/* test_capability.c — optics_window_supports() is the feature-discovery contract.
 *
 * Pins three properties:
 *   1. The answer is backend-consistent: what optics_window_supports() reports
 *      matches the backend this test runs on (wayland on CI).
 *   2. Unknown/newer capability values return false instead of reading
 *      out of the table's bounds (forward compatibility).
 *   3. The backend name is one of the four documented spellings.
 */

#include "optics_test.h"

#include <string.h>

#include <optics/window.h>

int main(void) {
    const char *backend = optics_window_backend_name();
    OT_EXPECT(backend != nullptr);
    OT_EXPECT(strcmp(backend, "wayland") == 0 || strcmp(backend, "win32") == 0 ||
              strcmp(backend, "cocoa") == 0 || strcmp(backend, "none") == 0);

    int is_wayland = strcmp(backend, "wayland") == 0;
    int is_win32 = strcmp(backend, "win32") == 0;

    /* Platform-designed capability answers are load-bearing: an app that
     * shows a "primary selection" affordance on Windows would be wrong. */
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_PRIMARY_SELECTION) == is_wayland);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_TABLET) == is_wayland);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_FRACTIONAL_SCALE) == is_win32);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_ACTIVATION_TOKEN) == is_wayland);

    /* The window/file-dialog/DnD capability is backend-level, not OS-level:
     * only the linkable shell (no backend) lacks them. */
    int has_backend = strcmp(backend, "none") != 0;
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_WINDOW_CONTROL) == has_backend);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_FILE_DIALOG) == has_backend);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_DROP_TARGET) == has_backend);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_DRAG_SOURCE) == has_backend);

    /* ADR-0191: the a11y capability is the linked bridge's answer, never a table
     * literal — a build that compiles a11y_stub.c says 0, and one that links
     * AT-SPI (Linux + libsystemd), UI Automation (Windows) or NSAccessibility
     * (macOS) says 1. Each platform predicate below is the same one meson uses to
     * pick the bridge file. */
#if defined(OPTICS_WINDOW_HAVE_ATSPI) || defined(_WIN32) || defined(__APPLE__)
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_A11Y) == 1);
#else
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_A11Y) == 0);
#endif

    /* Forward compatibility: values a newer liboptics_window might define must not
     * index past the table. Exercise well beyond the current range. */
    for (int v = 100; v < 200; v++)
        OT_EXPECT(optics_window_supports((optics_window_capability)v) == 0);
    OT_EXPECT(optics_window_supports((optics_window_capability)-1) == 0);
    OT_EXPECT(optics_window_supports((optics_window_capability)-100000) == 0);

    return OT_REPORT();
}
