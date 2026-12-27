/* Run only on the private bus supplied by dbus-run-session. The test peer
 * plays the session broker, registry and assistive technology client. */
#include "a11y/a11y_internal.h"
#include "optics_test.h"

#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>

static atomic_bool done;
static atomic_uint walks;
static optics_window_node_id activated;
static const char root[] = "/org/a11y/atspi/accessible/root";
static const char widget[] = "/org/a11y/atspi/accessible/42";
static const char accessible[] = "org.a11y.atspi.Accessible";
static const char application[] = "org.a11y.atspi.Application";
static const char value_iface[] = "org.a11y.atspi.Value";

static void walk(void *user, optics_window_a11y_visit_fn visit, void *visit_user) {
    (void)user;
    walks++;
    const optics_window_semantics slider = {
        .role = OPTICS_WINDOW_ROLE_SLIDER, .name = "Volume", .value = "17.5"};
    const optics_window_semantics button = {.role = OPTICS_WINDOW_ROLE_BUTTON};
    const optics_window_semantics field = {.role = OPTICS_WINDOW_ROLE_TEXTFIELD, .value = "a中b"};
    visit(&slider, (optics_gfx_rect){}, 42, 0, visit_user);
    visit(&button, (optics_gfx_rect){}, 43, 0, visit_user);
    visit(&field, (optics_gfx_rect){}, 44, 0, visit_user);
}

static void activate(void *user, optics_window_node_id id) {
    (void)user;
    activated = id;
}

static void *run_bridge(void *data) {
    optics_window_ui_host host = {.a11y_walk = walk, .a11y_activate = activate};
    if (optics_window_a11y_init() != 0 || optics_window_a11y_is_active() ||
        optics_window_a11y_update(&host) != 0 || walks)
        return nullptr;

    struct pollfd fd = {.fd = optics_window_a11y__fd()};
    while (!atomic_load(&done)) {
        fd.events = optics_window_a11y__poll_events();
        if (poll(&fd, 1, 20) > 0)
            optics_window_a11y__pump();
    }
    bool active = optics_window_a11y_is_active();
    optics_window_a11y_shutdown();
    return active && walks == 1 ? data : nullptr;
}

static sd_bus_message *next_call(sd_bus *bus, const char *iface, const char *method) {
    for (;;) {
        sd_bus_message *m = nullptr;
        int rc = sd_bus_process(bus, &m);
        OT_REQUIRE(rc >= 0);
        if (m && sd_bus_message_is_method_call(m, nullptr, nullptr) > 0) {
            OT_REQUIRE(sd_bus_message_is_method_call(m, iface, method) > 0);
            return m;
        }
        sd_bus_message_unref(m);
        if (!rc)
            OT_REQUIRE(sd_bus_wait(bus, 2000000) > 0);
    }
}

static void check_action_and_text(sd_bus *bus, const char *name) {
    const char *button = "/org/a11y/atspi/accessible/43";
    const char *action = "org.a11y.atspi.Action";
    sd_bus_message *reply = nullptr;
    int32_t count = 0;
    OT_REQUIRE(sd_bus_get_property_trivial(bus, name, button, action, "NActions", nullptr, 'i',
                                           &count) >= 0);
    OT_EXPECT(count == 1);
    OT_REQUIRE(sd_bus_call_method(bus, name, button, action, "GetActions", nullptr, &reply, "") >=
               0);
    const char *verb = nullptr, *description = nullptr, *key = nullptr;
    OT_REQUIRE(sd_bus_message_read(reply, "a(sss)", 1, &verb, &description, &key) > 0);
    OT_EXPECT_STR_EQ(verb, "click");
    sd_bus_message_unref(reply);
    OT_REQUIRE(sd_bus_call_method(bus, name, button, action, "DoAction", nullptr, &reply, "i", 0) >=
               0);
    int ok = 0;
    OT_REQUIRE(sd_bus_message_read(reply, "b", &ok) > 0 && ok);
    sd_bus_message_unref(reply);

    const char *field = "/org/a11y/atspi/accessible/44";
    const char *text = "org.a11y.atspi.Text";
    OT_REQUIRE(sd_bus_get_property_trivial(bus, name, field, text, "CharacterCount", nullptr, 'i',
                                           &count) >= 0);
    OT_EXPECT(count == 3);
    OT_REQUIRE(sd_bus_call_method(bus, name, field, text, "GetText", nullptr, &reply, "ii", 1, 2) >=
               0);
    const char *slice = nullptr;
    OT_REQUIRE(sd_bus_message_read(reply, "s", &slice) > 0);
    OT_EXPECT_STR_EQ(slice, "中");
    sd_bus_message_unref(reply);
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--private-bus") != 0)
        OT_SKIP("requires dbus-run-session");
    OT_REQUIRE(unsetenv("NO_AT_BRIDGE") == 0 && unsetenv("AT_SPI_BUS_ADDRESS") == 0 &&
               unsetenv("OPTICS_WINDOW_A11Y_FORCE") == 0 && unsetenv("GTK_A11Y") == 0);
    const char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
    OT_REQUIRE(address && *address);
    sd_bus *bus = nullptr;
    OT_REQUIRE(sd_bus_open_user(&bus) >= 0);
    OT_REQUIRE(sd_bus_set_method_call_timeout(bus, 2000000) >= 0);
    OT_REQUIRE(sd_bus_request_name(bus, "org.a11y.Bus", 0) > 0);
    OT_REQUIRE(sd_bus_request_name(bus, "org.a11y.atspi.Registry", 0) > 0);
    pthread_t thread;
    OT_REQUIRE(pthread_create(&thread, nullptr, run_bridge, bus) == 0);

    /* The current broker omits ScreenReaderEnabled and exposes IsEnabled. */
    sd_bus_message *m = next_call(bus, "org.freedesktop.DBus.Properties", "Get");
    OT_REQUIRE(sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_PROPERTY,
                                          "No ScreenReaderEnabled") >= 0);
    sd_bus_message_unref(m);
    m = next_call(bus, "org.freedesktop.DBus.Properties", "Get");
    const char *iface = nullptr, *key = nullptr;
    OT_REQUIRE(sd_bus_message_read(m, "ss", &iface, &key) > 0);
    OT_EXPECT_STR_EQ(iface, "org.a11y.Status");
    OT_EXPECT_STR_EQ(key, "IsEnabled");
    OT_REQUIRE(sd_bus_reply_method_return(m, "v", "b", 1) >= 0);
    sd_bus_message_unref(m);
    m = next_call(bus, "org.a11y.Bus", "GetAddress");
    OT_REQUIRE(sd_bus_reply_method_return(m, "s", address) >= 0);
    sd_bus_message_unref(m);

    m = next_call(bus, "org.a11y.atspi.Socket", "Embed");
    const char *name = nullptr, *path = nullptr;
    OT_REQUIRE(sd_bus_message_read(m, "(so)", &name, &path) > 0);
    OT_EXPECT_STR_EQ(name, sd_bus_message_get_sender(m));
    OT_EXPECT_STR_EQ(path, root);
    OT_REQUIRE(sd_bus_set_property(bus, name, root, application, "Id", nullptr, "i", 71) >= 0);
    OT_EXPECT(atomic_load(&walks) == 0);
    OT_REQUIRE(sd_bus_reply_method_return(m, "(so)", "org.a11y.atspi.Registry", root) >= 0);

    /* Discover the slider through the tree, starting with the first client read. */
    int32_t count = 0;
    OT_REQUIRE(sd_bus_get_property_trivial(bus, name, root, accessible, "ChildCount", nullptr, 'i',
                                           &count) >= 0);
    OT_EXPECT(count == 3);
    sd_bus_message *child = nullptr;
    OT_REQUIRE(sd_bus_call_method(bus, name, root, accessible, "GetChildAtIndex", nullptr, &child,
                                  "i", 0) >= 0);
    const char *child_name = nullptr, *child_path = nullptr;
    OT_REQUIRE(sd_bus_message_read(child, "(so)", &child_name, &child_path) > 0);
    OT_EXPECT_STR_EQ(child_name, name);
    OT_EXPECT_STR_EQ(child_path, widget);
    sd_bus_message_unref(child);
    int32_t app_id = 0;
    OT_REQUIRE(sd_bus_get_property_trivial(bus, name, root, application, "Id", nullptr, 'i',
                                           &app_id) >= 0);
    OT_EXPECT(app_id == 71);
    const char *properties[] = {"ToolkitVersion", "Version", "AtspiVersion"};
    for (size_t i = 0; i < sizeof properties / sizeof properties[0]; i++) {
        char *version = nullptr;
        OT_REQUIRE(sd_bus_get_property_string(bus, name, root, application, properties[i], nullptr,
                                              &version) >= 0);
        OT_EXPECT_STR_EQ(version, strcmp(properties[i], "AtspiVersion") == 0
                                      ? "2.1"
                                      : optics_window_version_string());
        free(version);
    }
    char *label = nullptr;
    OT_REQUIRE(sd_bus_get_property_string(bus, name, widget, accessible, "Name", nullptr, &label) >=
               0);
    OT_EXPECT_STR_EQ(label, "Volume");
    free(label);

    /* A read-only host cannot acknowledge writes. */
    double value = 0;
    OT_EXPECT(sd_bus_get_property_trivial(bus, name, widget, value_iface, "CurrentValue", nullptr,
                                          'd', &value) >= 0);
    OT_EXPECT(value == 17.5);
    OT_EXPECT(
        sd_bus_set_property(bus, name, widget, value_iface, "CurrentValue", nullptr, "d", 1.0) < 0);
    OT_EXPECT(sd_bus_call_method(bus, name, widget, value_iface, "SetCurrentValue", nullptr,
                                 nullptr, "d", 1.0) < 0);
    check_action_and_text(bus, name);
    sd_bus_message_unref(m);
    atomic_store(&done, true);
    void *result = nullptr;
    OT_REQUIRE(pthread_join(thread, &result) == 0);
    OT_EXPECT(result == bus);
    OT_EXPECT(activated == 43);
    OT_EXPECT(!optics_window_a11y_is_active() && optics_window_a11y__fd() < 0);

    /* An explicit address needs no broker and still respects opt-out. */
    OT_REQUIRE(setenv("AT_SPI_BUS_ADDRESS", address, 1) == 0);
    OT_REQUIRE(setenv("NO_AT_BRIDGE", "1", 1) == 0);
    OT_EXPECT(optics_window_a11y_init() < 0 && optics_window_a11y__fd() < 0);
    OT_REQUIRE(unsetenv("NO_AT_BRIDGE") == 0);
    OT_EXPECT(optics_window_a11y_init() == 0 && optics_window_a11y_is_active());
    optics_window_a11y_shutdown();
    sd_bus_flush_close_unref(bus);
    return OT_REPORT();
}
