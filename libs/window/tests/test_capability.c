/* test_capability.c — optics_window_supports() is the feature-discovery contract.
 *
 * Pins three properties:
 *   1. The answer is backend-consistent: what optics_window_supports() reports
 *      matches the backend this test runs on (wayland on CI).
 *   2. Unknown/newer capability values return false instead of reading
 *      out of the table's bounds (forward compatibility).
 *   3. The backend name is one of the documented spellings.
 */

#include "optics_test.h"

#include <string.h>

#include <optics/window.h>

int main(void) {
    const char *backend = optics_window_backend_name();
    OT_EXPECT(backend != nullptr);
    OT_EXPECT(strcmp(backend, "wayland") == 0 || strcmp(backend, "win32") == 0 ||
              strcmp(backend, "cocoa") == 0 || strcmp(backend, "android") == 0 ||
              strcmp(backend, "none") == 0);

    bool is_wayland = strcmp(backend, "wayland") == 0;
    bool is_android = strcmp(backend, "android") == 0;
    bool is_win32 = strcmp(backend, "win32") == 0;

    /* Platform-designed capability answers are load-bearing: an app that
     * shows a "primary selection" affordance on Windows would be wrong. */
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_PRIMARY_SELECTION) == is_wayland);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_TABLET) == is_wayland);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_FRACTIONAL_SCALE) ==
              (is_win32 || is_wayland || is_android));
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_ACTIVATION_TOKEN) == is_wayland);

    /* The Linux portal and AT-SPI both depend on libsystemd. */
    bool desktop = strcmp(backend, "none") != 0 && !is_android;
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_WINDOW_CONTROL) == desktop);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_CLIPBOARD) == (desktop || is_android));
#if defined(__linux__) && !defined(OPTICS_WINDOW_HAVE_PORTAL_WATCH)
    const bool has_dialog = false;
#else
    const bool has_dialog = desktop;
#endif
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_FILE_DIALOG) == has_dialog);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_THEME_WATCH) == has_dialog);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_DROP_TARGET) == desktop);
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_DRAG_SOURCE) == desktop);

    /* ADR-0191: the a11y capability is the linked bridge's answer, never a table
     * literal — a build that compiles a11y_stub.c says false, and one that links
     * AT-SPI (Linux + libsystemd), UI Automation (Windows), NSAccessibility
     * (macOS) or Android accessibility says true. Each platform predicate below is the same one
     * meson uses to pick the bridge file. */
#if defined(OPTICS_WINDOW_HAVE_ATSPI) || defined(_WIN32) || defined(__APPLE__) ||                  \
    defined(__ANDROID__)
    OT_EXPECT(optics_window_supports(OPTICS_WINDOW_CAP_A11Y));
#else
    OT_EXPECT(!optics_window_supports(OPTICS_WINDOW_CAP_A11Y));
#endif

    /* Forward compatibility: values a newer liboptics_window might define must not
     * index past the table. Exercise well beyond the current range. */
    for (int v = 100; v < 200; v++)
        OT_EXPECT(!optics_window_supports((optics_window_capability)v));
    OT_EXPECT(!optics_window_supports((optics_window_capability)-1));
    OT_EXPECT(!optics_window_supports((optics_window_capability)-100000));

    return OT_REPORT();
}
