/* A private client of the isolated Sway compositor. Keep the pointer alive
 * across window creation so even a headless seat advertises wl_pointer
 * before the application binds it. */
#include "wayland_test_pointer.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <linux/input-event-codes.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

static struct wl_display *display;
static struct zwlr_virtual_pointer_v1 *pointer;

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                   uint32_t version) {
    (void)data;
    (void)version;
    if (pointer || strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) != 0)
        return;
    struct zwlr_virtual_pointer_manager_v1 *manager =
        wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
    if (manager) {
        pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, nullptr);
        zwlr_virtual_pointer_manager_v1_destroy(manager);
    }
}

static void removed(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

void test_pointer_close(void) {
    if (pointer)
        zwlr_virtual_pointer_v1_destroy(pointer);
    if (display)
        wl_display_disconnect(display);
    pointer = nullptr;
    display = nullptr;
}

bool test_pointer_open(void) {
    display = wl_display_connect(nullptr);
    if (!display)
        return false;
    static const struct wl_registry_listener listener = {.global = global,
                                                         .global_remove = removed};
    struct wl_registry *registry = wl_display_get_registry(display);
    bool ready = registry && wl_registry_add_listener(registry, &listener, nullptr) == 0 &&
                 wl_display_roundtrip(display) >= 0 && pointer &&
                 wl_display_roundtrip(display) >= 0;
    if (registry)
        wl_registry_destroy(registry);
    if (!ready)
        test_pointer_close();
    return ready;
}

static uint32_t timestamp_ms(void) {
    struct timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)(now.tv_sec * 1000ull + now.tv_nsec / 1000000);
}

bool test_pointer_move(void) {
    /* Two distinct positions ensure motion even if the first event is enter. */
    zwlr_virtual_pointer_v1_motion_absolute(pointer, timestamp_ms(), 50, 50, 100, 100);
    zwlr_virtual_pointer_v1_frame(pointer);
    zwlr_virtual_pointer_v1_motion_absolute(pointer, timestamp_ms(), 51, 51, 100, 100);
    zwlr_virtual_pointer_v1_frame(pointer);
    return wl_display_roundtrip(display) >= 0;
}

bool test_pointer_scroll_and_click(void) {
    /* One notch with a non-default distance distinguishes discrete handling
     * from the fallback estimate of ten surface units per notch. */
    zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
    zwlr_virtual_pointer_v1_axis_discrete(pointer, timestamp_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                          wl_fixed_from_int(15), 1);
    zwlr_virtual_pointer_v1_frame(pointer);
    zwlr_virtual_pointer_v1_button(pointer, timestamp_ms(), BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED);
    zwlr_virtual_pointer_v1_frame(pointer);
    zwlr_virtual_pointer_v1_button(pointer, timestamp_ms(), BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_RELEASED);
    zwlr_virtual_pointer_v1_frame(pointer);
    return wl_display_roundtrip(display) >= 0;
}
