/* In-process compositor. Exercise real libwayland marshalling and wl_shm
 * without a desktop, GPU, driver thread or synthetic pointer movement. */
#include "optics_test.h"
#include "wayland/internal.h"
#include <sys/socket.h>
#include <wayland-server.h>

thread_local wp_platform *g_active_pl;
static struct wl_display *server;
static uint32_t shape_manager;
static struct wl_resource *tablet, *tablet_seat, *tool, *window;
static struct zwp_tablet_v2 *tablet_proxy;
static unsigned seats_created, seats_destroyed;
static struct {
    uint32_t serial, shape, mouse_surface, pen_surface;
    uint32_t window, selected, attached, damaged;
    int32_t x, y, density, width, height;
    unsigned commits, damage, requests, pen_retired;
    uint8_t pixel;
} seen;

static void bind_object(struct wl_client *client, void *data, uint32_t version, uint32_t id);

static int dispatch(const void *impl, void *object, uint32_t opcode, const struct wl_message *msg,
                    union wl_argument *args) {
    (void)impl;
    (void)opcode;
    struct wl_resource *resource = object;
    struct wl_client *client = wl_resource_get_client(resource);
    if (!strcmp(msg->name, "destroy")) {
        if (!strcmp(wl_resource_get_class(resource), "wl_surface") &&
            wl_resource_get_id(resource) == seen.pen_surface)
            ++seen.pen_retired;
        if (resource == tablet_seat) {
            ++seats_destroyed;
            tablet_seat = nullptr;
        }
        wl_resource_destroy(resource);
    } else if (!strcmp(msg->name, "get_tablet_seat")) {
        bind_object(client, (void *)&zwp_tablet_seat_v2_interface, 1, args[0].n);
        ++seats_created;
    } else if (!strcmp(msg->name, "create_surface")) {
        bind_object(client, (void *)&wl_surface_interface, 4, args[0].n);
    } else if (!strcmp(msg->name, "get_pointer") || !strcmp(msg->name, "get_tablet_tool_v2")) {
        bind_object(client, (void *)&wp_cursor_shape_device_v1_interface, 1, args[0].n);
    } else if (!strcmp(msg->name, "set_shape")) {
        ++seen.requests;
        seen.serial = args[0].u;
        seen.shape = args[1].u;
    } else if (!strcmp(msg->name, "set_cursor")) {
        ++seen.requests;
        seen.serial = args[0].u;
        seen.shape = 0;
        uint32_t surface = args[1].o ? wl_resource_get_id((struct wl_resource *)args[1].o) : 0;
        OT_EXPECT(surface != seen.window);
        seen.selected = surface;
        if (!strcmp(wl_resource_get_class(resource), "wl_pointer"))
            seen.mouse_surface = surface;
        else
            seen.pen_surface = surface;
        seen.x = args[2].i;
        seen.y = args[3].i;
    } else if (!strcmp(msg->name, "set_buffer_scale")) {
        seen.density = args[0].i;
    } else if (!strcmp(msg->name, "attach")) {
        struct wl_shm_buffer *buffer = wl_shm_buffer_get((struct wl_resource *)args[0].o);
        OT_REQUIRE(buffer);
        seen.attached = wl_resource_get_id(resource);
        OT_EXPECT(seen.attached == seen.selected && seen.attached != seen.window);
        seen.width = wl_shm_buffer_get_width(buffer);
        seen.height = wl_shm_buffer_get_height(buffer);
        wl_shm_buffer_begin_access(buffer);
        seen.pixel = *(const uint8_t *)wl_shm_buffer_get_data(buffer);
        wl_shm_buffer_end_access(buffer);
    } else if (!strcmp(msg->name, "damage")) {
        seen.damaged = wl_resource_get_id(resource);
        OT_EXPECT(seen.damaged == seen.attached && seen.damaged != seen.window);
        OT_EXPECT(args[0].i == 0 && args[1].i == 0);
        OT_EXPECT((int64_t)args[2].i * seen.density == seen.width);
        OT_EXPECT((int64_t)args[3].i * seen.density == seen.height);
        ++seen.damage;
    } else if (!strcmp(msg->name, "commit")) {
        OT_EXPECT(wl_resource_get_id(resource) == seen.damaged && seen.damaged != seen.window);
        seen.damaged = seen.attached = 0;
        ++seen.commits;
    } else {
        OT_EXPECT(false);
    }
    return 0;
}

static void bind_object(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct wl_resource *resource = wl_resource_create(client, data, (int)version, id);
    OT_REQUIRE(resource);
    wl_resource_set_dispatcher(resource, dispatch, nullptr, nullptr, nullptr);
    if (data == &zwp_tablet_seat_v2_interface)
        tablet_seat = resource;
    if (data == &zwp_tablet_tool_v2_interface)
        tool = resource;
    if (data == &zwp_tablet_v2_interface)
        tablet = resource;
    if (data == &wl_surface_interface && id == seen.window)
        window = resource;
}

static void advertise(void *data, struct wl_registry *registry, uint32_t name, const char *iface,
                      uint32_t version) {
    wp_platform *pl = data;
    if (!strcmp(iface, "wl_shm"))
        pl->cursor_shm_name = name;
    else if (!strcmp(iface, "wl_compositor"))
        pl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, "wl_pointer"))
        pl->pointer = wl_registry_bind(registry, name, &wl_pointer_interface, 1);
    else if (!strcmp(iface, "zwp_tablet_v2"))
        tablet_proxy = wl_registry_bind(registry, name, &zwp_tablet_v2_interface, 1);
    else if (!strcmp(iface, "wl_seat")) {
        pl->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
        optics_window_wayland__tablet_set_seat(pl->seat);
    } else if (!strcmp(iface, "zwp_tablet_manager_v2")) {
        optics_window_wayland__tablet_bind_manager(
            registry, name, version,
            &(optics_window_tablet_host){.user = pl, .tool_proximity = wp_cursor_focus});
    } else if (!strcmp(iface, "wp_cursor_shape_manager_v1"))
        shape_manager = name;
}

static void remove_global(void *data, struct wl_registry *registry, uint32_t name) {
    (void)registry;
    wp_platform *pl = data;
    if (name == pl->cursor_shm_name)
        wp_cursor_drop_shm(pl);
}

static void pump(void) {
    OT_REQUIRE(wl_display_flush(g_active_pl->display) >= 0);
    OT_REQUIRE(wl_event_loop_dispatch(wl_display_get_event_loop(server), 0) == 0);
}

int main(void) {
    int pair[2];
    OT_REQUIRE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
    server = wl_display_create();
    OT_REQUIRE(server && wl_display_init_shm(server) == 0);
    const struct wl_interface *globals[] = {&wl_compositor_interface,
                                            &wl_pointer_interface,
                                            &wl_seat_interface,
                                            &zwp_tablet_v2_interface,
                                            &zwp_tablet_manager_v2_interface,
                                            &wp_cursor_shape_manager_v1_interface};
    for (size_t i = 0; i < sizeof globals / sizeof *globals; ++i)
        OT_REQUIRE(
            wl_global_create(server, globals[i], i == 0 ? 4 : 1, (void *)globals[i], bind_object));
    OT_REQUIRE(wl_client_create(server, pair[0]));
    wp_platform pl = {.display = wl_display_connect_to_fd(pair[1]), .scale = 1.5f};
    OT_REQUIRE(pl.display);
    g_active_pl = &pl;
    pl.registry = wl_display_get_registry(pl.display);
    const struct wl_registry_listener listener = {.global = advertise,
                                                  .global_remove = remove_global};
    wl_registry_add_listener(pl.registry, &listener, &pl);
    pump();
    wl_display_flush_clients(server);
    OT_REQUIRE(wl_display_dispatch(pl.display) >= 0);
    OT_REQUIRE(pl.pointer && pl.compositor && pl.cursor_shm_name && tablet_proxy && shape_manager);
    pl.surface = wl_compositor_create_surface(pl.compositor);
    OT_REQUIRE(pl.surface);
    seen.window = wl_proxy_get_id((struct wl_proxy *)pl.surface);
    wp_cursor_begin();

    /* No shape manager, no application override, no system theme required. */
    wp_cursor_focus(&pl, nullptr, 17, true);
    pump();
    OT_EXPECT(seen.serial == 17 && seen.mouse_surface && seen.width > 0 && seen.commits == 1);
    wp_cursor_focus(&pl, nullptr, 18, false);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_HIDDEN);
    pump();
    OT_EXPECT(seen.requests == 1);
    wp_cursor_focus(&pl, nullptr, 20, true);
    pump();
    OT_EXPECT(seen.serial == 20 && !seen.mouse_surface && seen.commits == 1);

    uint8_t pixels[64] = {42, 0, 0, 255};
    optics_window_cursor_image_opts opts = {.width = 2,
                                            .height = 2,
                                            .hotspot_x = 1,
                                            .count = 2,
                                            .variants = {pixels, pixels},
                                            .byte_counts = {16, 64}};
    OT_REQUIRE(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_TEXT, &opts));
    pixels[0] = 0;
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_TEXT);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_TEXT);
    pump();
    OT_EXPECT(seen.x == 1 && !seen.y && seen.pixel == 42 && seen.width == 4 && seen.density == 2);
    OT_EXPECT(seen.commits == 2 && seen.damage == 2);
    pl.scale = 1.f;
    wp_cursor_rescale(&pl);
    OT_REQUIRE(tablet_seat && tablet && window && seats_created == 1);
    bind_object(wl_resource_get_client(tablet_seat), (void *)&zwp_tablet_tool_v2_interface, 1, 0);
    wl_resource_post_event(tablet_seat, 1, tool);         /* tool_added */
    wl_resource_post_event(tool, 6, 23u, tablet, window); /* proximity_in */
    wl_resource_post_event(tool, 8, 24u);                 /* tip down */
    wl_display_flush_clients(server);
    OT_REQUIRE(wl_display_dispatch(pl.display) >= 0);
    pump();
    optics_window_input input = {};
    optics_window_wayland__tablet_fill_input(&input);
    OT_EXPECT(input.pen_active);
    OT_EXPECT(seen.width == 2 && seen.density == 1 && seen.serial == 23);
    OT_EXPECT(seen.pen_surface && seen.mouse_surface && seen.pen_surface != seen.mouse_surface);
    /* An unplug can arrive before proximity_out or tip up. */
    optics_window_wayland__tablet_set_seat(nullptr);
    optics_window_wayland__tablet_fill_input(&input);
    pump();
    OT_EXPECT(!input.pen_active && seen.pen_retired == 1 && seats_destroyed == 1);
    optics_window_wayland__tablet_set_seat(pl.seat);
    optics_window_wayland__tablet_set_seat(pl.seat);
    pump();
    OT_EXPECT(seats_created == 2);
    pl.cursor_shape_mgr =
        wl_registry_bind(pl.registry, shape_manager, &wp_cursor_shape_manager_v1_interface, 1);
    wp_cursor_focus(&pl, nullptr, 25, true);
    OT_REQUIRE(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_TEXT, nullptr));
    pump();
    OT_EXPECT(seen.serial == 25 && seen.shape == WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
    OT_EXPECT(seen.commits == 5 && seen.damage == 5);
    wp_cursor_cleanup(&pl);
    wp_cursor_shape_manager_v1_destroy(pl.cursor_shape_mgr);
    optics_window_wayland__tablet_reset();
    zwp_tablet_v2_destroy(tablet_proxy);
    wl_seat_destroy(pl.seat);
    wl_pointer_destroy(pl.pointer);
    wl_surface_destroy(pl.surface);
    wl_compositor_destroy(pl.compositor);
    wl_registry_destroy(pl.registry);
    pump();
    OT_EXPECT(seats_destroyed == 2);
    wl_display_disconnect(pl.display);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
    return OT_REPORT();
}
