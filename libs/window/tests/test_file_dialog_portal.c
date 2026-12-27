/* Run only on the private bus supplied by dbus-run-session. Exercise the
 * public picker against a real sd-bus peer without opening a desktop UI. */
#include "optics_test.h"
#include <optics/window/file_dialog.h>

#include <pthread.h>
#include <string.h>
#include <systemd/sd-bus.h>

static const char request[] = "/org/freedesktop/portal/desktop/request/test";
static const char folder[] = "/tmp/a b";
static const char selection[] = "file:///a\0file:///b\0";

static int open_files(sd_bus_message *m, void *userdata, sd_bus_error *error) {
    (void)error;
    unsigned *calls = userdata;
    OT_REQUIRE(sd_bus_message_is_method_call(m, "org.freedesktop.portal.FileChooser", "OpenFile") >
               0);
    OT_REQUIRE(sd_bus_message_skip(m, "ss") > 0);
    OT_REQUIRE(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
    bool saw_folder = false;
    int multiple = 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = nullptr;
        OT_REQUIRE(sd_bus_message_read(m, "s", &key) > 0);
        if (strcmp(key, "current_folder") == 0) {
            const void *bytes = nullptr;
            size_t size = 0;
            OT_REQUIRE(sd_bus_message_enter_container(m, 'v', "ay") > 0);
            OT_REQUIRE(sd_bus_message_read_array(m, 'y', &bytes, &size) > 0);
            OT_REQUIRE(size == sizeof folder && memcmp(bytes, folder, size) == 0);
            OT_REQUIRE(sd_bus_message_exit_container(m) >= 0);
            saw_folder = true;
        } else if (strcmp(key, "multiple") == 0) {
            OT_REQUIRE(sd_bus_message_read(m, "v", "b", &multiple) > 0);
        } else {
            OT_REQUIRE(sd_bus_message_skip(m, "v") > 0);
        }
        OT_REQUIRE(sd_bus_message_exit_container(m) >= 0);
    }
    OT_REQUIRE(saw_folder && multiple);
    /* An immediate response can arrive before the method reply. */
    unsigned status = (*calls)++ < 2 ? 0u : 1u;
    OT_REQUIRE(sd_bus_emit_signal(sd_bus_message_get_bus(m), request,
                                  "org.freedesktop.portal.Request", "Response", "ua{sv}", status, 1,
                                  "uris", "as", 2, "file:///a", "file:///b") >= 0);
    return sd_bus_reply_method_return(m, "o", request);
}

static void *pick(void *data) {
    optics_window_file_dialog_opts *opts = data;
    const int truncated = optics_window_pick_files(opts);
    const bool sized = *opts->out_bytes_used == sizeof selection - 1 && !opts->out_path[0];
    opts->out_cap++;
    const int count = optics_window_pick_files(opts);
    const bool complete = *opts->out_bytes_used == sizeof selection - 1 &&
                          memcmp(opts->out_path, selection, sizeof selection) == 0;
    const int cancelled = optics_window_pick_files(opts);
    return truncated == OPTICS_WINDOW_PICK_TRUNCATED && sized && count == 2 && complete &&
                   cancelled == OPTICS_WINDOW_PICK_CANCELLED
               ? data
               : nullptr;
}

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--private-bus") != 0)
        OT_SKIP("requires dbus-run-session");
    sd_bus *bus = nullptr;
    unsigned calls = 0;
    OT_REQUIRE(sd_bus_open_user(&bus) >= 0);
    OT_REQUIRE(sd_bus_add_object(bus, nullptr, "/org/freedesktop/portal/desktop", open_files,
                                 &calls) >= 0);
    OT_REQUIRE(sd_bus_request_name(bus, "org.freedesktop.portal.Desktop", 0) > 0);

    char buf[sizeof selection] = {};
    size_t used = 0;
    const optics_window_file_filter filters[] = {{"Text", "*.txt;*.md"}, {}};
    optics_window_file_dialog_opts opts = {.initial_uri = "file:///tmp/a%20b",
                                           .filters = filters,
                                           .out_path = buf,
                                           .out_cap = sizeof buf - 1,
                                           .out_bytes_used = &used};
    pthread_t thread;
    OT_REQUIRE(pthread_create(&thread, nullptr, pick, &opts) == 0);
    while (calls < 3) {
        int rc = sd_bus_process(bus, nullptr);
        OT_REQUIRE(rc >= 0);
        if (!rc)
            OT_REQUIRE(sd_bus_wait(bus, 3000000) > 0);
    }
    OT_REQUIRE(sd_bus_flush(bus) >= 0);
    void *result = nullptr;
    OT_REQUIRE(pthread_join(thread, &result) == 0);
    OT_EXPECT(result == &opts);
    sd_bus_flush_close_unref(bus);
    return OT_REPORT();
}
