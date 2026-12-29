/* Exercise the Linux startup query without depending on the host desktop. */
#include <optics/window/theme.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "optics_test.h"

static void check_scheme(const char *value, optics_window_color_scheme expected) {
    OT_REQUIRE(setenv("TEST_COLOR_SCHEME", value, 1) == 0);
    OT_EXPECT(optics_window_query_system_color_scheme() == expected);
    OT_EXPECT(optics_window_system_prefers_dark() ==
              (expected != OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT));
}

/* Watch callback for the lifecycle checks below: with no running
 * optics_window_run loop, deliveries are dropped before reaching it, so any
 * call here is a bug. */
static int watch_calls;
static void on_scheme_changed(optics_window_color_scheme scheme, void *user) {
    (void)scheme;
    (void)user;
    watch_calls++;
}

int main(void) {
    /* Isolate the gsettings fallback test from any live host desktop portal. */
    OT_REQUIRE(unsetenv("DBUS_SESSION_BUS_ADDRESS") == 0);
    OT_REQUIRE(unsetenv("XDG_RUNTIME_DIR") == 0);

    /* A private PATH covers both the schema values and a missing gsettings. */
    char dir[] = "window-test-XXXXXX";
    OT_REQUIRE(mkdtemp(dir));
    char shim[sizeof dir + sizeof "/gsettings"];
    snprintf(shim, sizeof shim, "%s/gsettings", dir);
    FILE *f = fopen(shim, "w");
    OT_REQUIRE(f);
    fputs("#!/bin/sh\n"
          "[ \"$*\" = 'get org.gnome.desktop.interface color-scheme' ] || exit 1\n"
          "echo \"'$TEST_COLOR_SCHEME'\"\n",
          f);
    OT_REQUIRE(fclose(f) == 0 && chmod(shim, 0700) == 0);
    OT_REQUIRE(setenv("PATH", dir, 1) == 0);

    check_scheme("prefer-light", OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT);
    check_scheme("prefer-dark", OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK);
    check_scheme("default", OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE);
    OT_REQUIRE(unlink(shim) == 0 && rmdir(dir) == 0);
    check_scheme("prefer-light", OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK);

    /* Enum values are exactly the documented discriminants. */
    OT_EXPECT(OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE == 0);
    OT_EXPECT(OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK == 1);
    OT_EXPECT(OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT == 2);

    /* Headless clients can register or get -1 when the portal is absent.
     * No callback should fire without a running event loop. */
    optics_window_color_scheme_unwatch(); /* safe no-op before any watch */
    OT_EXPECT(optics_window_color_scheme_watch(nullptr, nullptr) != 0);

    watch_calls = 0;
    if (optics_window_color_scheme_watch(on_scheme_changed, nullptr) == 0) {
        /* Re-registration replaces cb/user and keeps watching. */
        OT_EXPECT(optics_window_color_scheme_watch(on_scheme_changed, nullptr) == 0);
        optics_window_color_scheme_unwatch();
        /* After unwatch returns the registration is dead: the callback
         * must not fire, and a second unwatch is a safe no-op. */
        optics_window_color_scheme_unwatch();
        OT_EXPECT(watch_calls == 0);
    }
    /* -1 path (no libsystemd at build time / no session bus in CI): the
     * startup-only query above already covered the fallback. */

    return OT_REPORT();
}
