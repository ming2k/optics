/* Exercise the real watcher and wakeup queue against a private Settings peer. */
#include "optics_test.h"
#include "platform_wakeup.h"
#include "theme_watch_internal.h"
#include <optics/window/a11y_prefs.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

static const char path[] = "/org/freedesktop/portal/desktop";
static const char iface[] = "org.freedesktop.portal.Settings";
static const char appearance[] = "org.freedesktop.appearance";
static const char desktop[] = "org.gnome.desktop.interface";
static atomic_bool done;
static atomic_uint kicks;
static unsigned schemes, updates;

static int read_setting(sd_bus_message *m, void *user, sd_bus_error *error) {
    (void)user;
    const char *ns, *key;
    if (sd_bus_message_read(m, "ss", &ns, &key) <= 0)
        return 0;
    if (strcmp(ns, appearance) == 0 && strcmp(key, "color-scheme") == 0)
        return sd_bus_reply_method_return(m, "v", "u", 2u);
    if (strcmp(ns, desktop) == 0 && strcmp(key, "enable-animations") == 0)
        return sd_bus_reply_method_return(m, "v", "b", 0);
    if (strcmp(ns, desktop) == 0 && strcmp(key, "text-scaling-factor") == 0 &&
        sd_bus_message_is_method_call(m, iface, "Read") > 0)
        return sd_bus_reply_method_return(m, "v", "v", "d", 1.5);
    if (strcmp(ns, "org.gnome.desktop.a11y.interface") == 0 && strcmp(key, "high-contrast") == 0)
        return sd_bus_reply_method_return(m, "v", "b", 1);
    return sd_bus_error_set_const(error, SD_BUS_ERROR_UNKNOWN_METHOD, "Unavailable");
}

static void *serve(void *arg) {
    sd_bus *bus = arg;
    for (unsigned i = 0; i < 1000 && !atomic_load(&done); ++i) {
        int rc = sd_bus_process(bus, nullptr);
        if (rc < 0 || (!rc && sd_bus_wait(bus, 10000) < 0))
            return nullptr;
    }
    return arg;
}

static void kick(void *user) {
    (void)user;
    atomic_fetch_add(&kicks, 1);
}

static void scheme_changed(optics_window_color_scheme scheme, void *user) {
    (void)user;
    OT_EXPECT(scheme == OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT);
    schemes++;
}

static void prefs_changed(const optics_window_a11y_prefs *prefs, void *user) {
    (void)user;
    OT_EXPECT(prefs->reduced_motion && prefs->high_contrast && prefs->text_scale == 1.5f);
    updates++;
}

static void wait_for_jobs(unsigned count) {
    for (unsigned i = 0; i < 2000 && atomic_load(&kicks) < count; ++i)
        usleep(1000);
    OT_REQUIRE(atomic_load(&kicks) == count);
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--private-bus") != 0)
        OT_SKIP("requires dbus-run-session");
    sd_bus *bus = nullptr;
    OT_REQUIRE(sd_bus_open_user(&bus) >= 0);
    OT_REQUIRE(sd_bus_add_object(bus, nullptr, path, read_setting, nullptr) >= 0);
    OT_REQUIRE(sd_bus_request_name(bus, "org.freedesktop.portal.Desktop", 0) > 0);
    optics_window_platform_wakeup_set_kick(kick, nullptr);
    OT_REQUIRE(optics_window_theme__watch_backend(scheme_changed, nullptr) == 0);
    OT_REQUIRE(optics_window_a11y_prefs_watch(prefs_changed, nullptr) == 0);
    OT_REQUIRE(sd_bus_emit_signal(bus, path, iface, "SettingChanged", "ssv", appearance, "contrast",
                                  "u", 1u) >= 0);
    OT_REQUIRE(sd_bus_emit_signal(bus, path, iface, "SettingChanged", "ssv", appearance,
                                  "color-scheme", "u", 2u) >= 0);
    OT_REQUIRE(sd_bus_flush(bus) >= 0);
    wait_for_jobs(2);
    pthread_t thread;
    OT_REQUIRE(pthread_create(&thread, nullptr, serve, bus) == 0);
    OT_EXPECT(optics_window_query_system_color_scheme() == OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT);
    optics_window_platform_wakeup_drain();
    OT_EXPECT(schemes == 1 && updates == 1);
    optics_window_theme__unwatch_backend();
    atomic_store(&done, true);
    OT_REQUIRE(pthread_join(thread, nullptr) == 0);

    OT_REQUIRE(sd_bus_emit_signal(bus, path, iface, "SettingChanged", "ssv", desktop,
                                  "enable-animations", "b", 0) >= 0);
    OT_REQUIRE(sd_bus_emit_signal(bus, path, iface, "SettingChanged", "ssv", desktop,
                                  "text-scaling-factor", "d", 1.5) >= 0);
    OT_REQUIRE(sd_bus_emit_signal(bus, path, iface, "SettingChanged", "ssv",
                                  "org.gnome.desktop.a11y.interface", "high-contrast", "b",
                                  1) >= 0);
    OT_REQUIRE(sd_bus_flush(bus) >= 0);
    wait_for_jobs(5);
    atomic_store(&done, false);
    OT_REQUIRE(pthread_create(&thread, nullptr, serve, bus) == 0);
    optics_window_platform_wakeup_drain();
    OT_EXPECT(schemes == 1 && updates == 4);
    optics_window_a11y_prefs_unwatch();
    optics_window_platform_wakeup_set_kick(nullptr, nullptr);
    atomic_store(&done, true);
    OT_REQUIRE(pthread_join(thread, nullptr) == 0);
    sd_bus_flush_close_unref(bus);
    return OT_REPORT();
}
