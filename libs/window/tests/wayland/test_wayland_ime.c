/* Run the text-input-v3 client against a private compositor connection. */
#include "optics_test.h"
#include "wayland/internal.h"
#include <sys/socket.h>
#include <wayland-server.h>

static struct wl_resource *input, *surface;
static unsigned enables, disables, commits, reports, rectangles, batches;

static void bind_object(struct wl_client *client, void *data, uint32_t version, uint32_t id);

static int request(const void *impl, void *object, uint32_t opcode, const struct wl_message *msg,
                   union wl_argument *args) {
    (void)impl;
    (void)opcode;
    struct wl_resource *resource = object;
    if (!strcmp(msg->name, "get_text_input")) {
        bind_object(wl_resource_get_client(resource), (void *)&zwp_text_input_v3_interface, 1,
                    args[0].n);
    } else if (!strcmp(msg->name, "enable")) {
        ++enables;
    } else if (!strcmp(msg->name, "disable")) {
        ++disables;
    } else if (!strcmp(msg->name, "commit")) {
        ++commits;
    } else if (!strcmp(msg->name, "set_surrounding_text")) {
        ++reports;
        OT_EXPECT(!strcmp(args[0].s, "text") && args[1].i == 2 && args[2].i == 2);
    } else if (!strcmp(msg->name, "set_cursor_rectangle")) {
        ++rectangles;
        OT_EXPECT(args[0].i == 8 && args[1].i == 9 && args[2].i == 1 && args[3].i == 20);
    } else if (!strcmp(msg->name, "destroy")) {
        if (resource == input)
            input = nullptr;
        wl_resource_destroy(resource);
    } else {
        OT_EXPECT(!strcmp(msg->name, "set_content_type"));
    }
    return 0;
}

static void bind_object(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct wl_resource *r = wl_resource_create(client, data, (int)version, id);
    OT_REQUIRE(r);
    wl_resource_set_dispatcher(r, request, nullptr, nullptr, nullptr);
    if (data == &wl_surface_interface)
        surface = r;
    if (data == &zwp_text_input_v3_interface)
        input = r;
}

static void advertise(void *data, struct wl_registry *registry, uint32_t name, const char *iface,
                      uint32_t version) {
    wp_platform *pl = data;
    if (!strcmp(iface, "zwp_text_input_manager_v3"))
        pl->ime.manager =
            wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, version);
    if (!strcmp(iface, "wl_seat"))
        pl->seat = wl_registry_bind(registry, name, &wl_seat_interface, version);
    if (!strcmp(iface, "wl_surface"))
        pl->surface = wl_registry_bind(registry, name, &wl_surface_interface, version);
}

static void removed(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static void requests(struct wl_display *server, const wp_platform *pl) {
    OT_REQUIRE(wl_display_flush(pl->display) >= 0);
    OT_REQUIRE(wl_event_loop_dispatch(wl_display_get_event_loop(server), 0) == 0);
}

static void events(struct wl_display *server, const wp_platform *pl) {
    wl_display_flush_clients(server);
    struct pollfd fd = {.fd = wl_display_get_fd(pl->display), .events = POLLIN};
    OT_REQUIRE(poll(&fd, 1, 1000) == 1);
    OT_REQUIRE(wl_display_dispatch(pl->display) >= 0);
}

static optics_window_event_disposition observe(optics_window_event *ev, void *user) {
    (void)user;
    static const optics_window_event_type order[] = {OPTICS_WINDOW_EVENT_IME_DELETE,
                                                     OPTICS_WINDOW_EVENT_TEXT_COMMIT,
                                                     OPTICS_WINDOW_EVENT_PREEDIT};
    OT_REQUIRE(batches < 3);
    OT_EXPECT(ev->type == order[batches]);
    ++batches;
    return OPTICS_WINDOW_EVENT_PASS;
}

int main(void) {
    int pair[2];
    OT_REQUIRE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
    struct wl_display *server = wl_display_create();
    OT_REQUIRE(server);
    const struct wl_interface *globals[] = {&zwp_text_input_manager_v3_interface,
                                            &wl_seat_interface, &wl_surface_interface};
    for (size_t i = 0; i < 3; ++i)
        OT_REQUIRE(wl_global_create(server, globals[i], 1, (void *)globals[i], bind_object));
    OT_REQUIRE(wl_client_create(server, pair[0]));
    const optics_window_ui_host ui = {};
    wp_platform pl = {.display = wl_display_connect_to_fd(pair[1]), .ui = &ui};
    OT_REQUIRE(pl.display);
    pl.registry = wl_display_get_registry(pl.display);
    const struct wl_registry_listener listener = {.global = advertise, .global_remove = removed};
    wl_registry_add_listener(pl.registry, &listener, &pl);
    requests(server, &pl);
    events(server, &pl);
    wp_ime_attach(&pl);
    requests(server, &pl);
    OT_REQUIRE(input && surface);
    wl_resource_post_event(input, 0, surface); /* enter */
    events(server, &pl);

    pl.ui_frame.text =
        (optics_window_text_context){.utf8 = "text", .len = 4, .cursor = 2, .caret = {8, 9, 1, 20}};
    wp_ime_update(&pl);
    requests(server, &pl);
    OT_EXPECT(enables == 0);
    pl.kb_focused = true;
    wp_ime_update(&pl);
    requests(server, &pl);
    OT_EXPECT(enables == 1 && reports == 1 && rectangles == 1 && commits > 0);
    const unsigned initial = commits;
    wp_ime_update(&pl);
    requests(server, &pl);
    OT_EXPECT(commits == initial && reports == 1 && rectangles == 1);

    /* Deliver out of order. The protocol batch becomes visible on done. */
    optics_window__event_seam_configure(observe, nullptr);
    wl_resource_post_event(input, 2, "ime", 1, 3); /* preedit_string */
    wl_resource_post_event(input, 3, "X");         /* commit_string */
    wl_resource_post_event(input, 4, 2u, 1u);      /* delete_surrounding_text */
    events(server, &pl);
    OT_EXPECT(batches == 0);
    wl_resource_post_event(input, 5, initial); /* done */
    events(server, &pl);
    optics_window__event_seam_clear();
    OT_EXPECT(batches == 3);
    optics_window_input in = {};
    optics_window_input_drain(&pl.acc, &in, (optics_gfx_point){}, 0);
    wp_ime_drain(&pl, &in);
    OT_EXPECT(!strcmp(in.text_utf8, "X") && !strcmp(in.preedit_utf8, "ime"));
    OT_EXPECT(in.preedit_cursor == 1 && in.preedit_sel_hi == 3);
    OT_EXPECT(in.ime_delete_before == 2 && in.ime_delete_after == 1);
    optics_window_input_drain(&pl.acc, &in, (optics_gfx_point){}, 0);
    wp_ime_drain(&pl, &in);
    OT_EXPECT(in.text_utf8[0] == '\0' && in.ime_delete_before == 0 && in.ime_delete_after == 0);
    OT_EXPECT(!strcmp(in.preedit_utf8, "ime"));

    pl.kb_focused = false;
    wp_ime_lost_focus(&pl);
    requests(server, &pl);
    OT_EXPECT(disables == 1 && pl.acc.preedit[0] == '\0');
    wp_ime_detach(&pl);
    requests(server, &pl);
    OT_EXPECT(!input);
    wp_ime_attach(&pl);
    pl.kb_focused = true;
    wp_ime_update(&pl);
    requests(server, &pl);
    OT_EXPECT(input && enables == 2 && reports == 2);
    wp_ime_detach(&pl);
    zwp_text_input_manager_v3_destroy(pl.ime.manager);
    wl_surface_destroy(pl.surface);
    wl_seat_destroy(pl.seat);
    wl_registry_destroy(pl.registry);
    requests(server, &pl);
    wl_display_disconnect(pl.display);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
    return OT_REPORT();
}
