/* The compositor supplies standard shapes. Custom images and the legacy
 * theme fallback use immutable buffers on dedicated cursor surfaces. */
#include "wayland/internal.h"
#include <wayland-cursor.h>

struct cursor_resource {
    struct wl_buffer *buffers[OPTICS_WINDOW_CURSOR_MAX_SCALE];
    uint32_t count;
    int32_t width, height, hotspot_x, hotspot_y;
};

static void destroy_image(cursor_resource *image) {
    for (uint32_t i = 0; i < image->count; i++) {
        wl_buffer_destroy(image->buffers[i]);
        optics_window_process_release("wl_buffer");
    }
    free(image);
}

/* Write instead of mapping an unallocated file. A full tmpfs then gives a
 * short write or an error, never SIGBUS on the window thread. */
static bool copy_pixels(int fd, const optics_window_cursor_image_opts *opts) {
    for (uint32_t i = 0; i < opts->count; i++) {
        const uint8_t *src = opts->variants[i];
        size_t left = opts->byte_counts[i];
        while (left) {
            ssize_t n = write(fd, src, left);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return false;
            src += n;
            left -= (size_t)n;
        }
    }
    return true;
}

static bool create_buffers(struct wl_shm *shm, const optics_window_cursor_image_opts *opts,
                           int32_t total, cursor_resource *image) {
    int fd = memfd_create("optics-cursor", MFD_CLOEXEC);
    if (fd < 0)
        return false;
    optics_window_fd_open_record(fd, "fd_cursor");
    struct wl_shm_pool *pool = copy_pixels(fd, opts) ? wl_shm_create_pool(shm, fd, total) : nullptr;
    optics_window_fd_close_record(fd, "fd_cursor");
    if (!pool)
        return false;

    int32_t offset = 0;
    for (uint32_t i = 0; i < opts->count; i++) {
        const int32_t width = (int32_t)(opts->width * (i + 1));
        const int32_t height = (int32_t)(opts->height * (i + 1));
        image->buffers[i] = wl_shm_pool_create_buffer(pool, offset, width, height, width * 4,
                                                      WL_SHM_FORMAT_ARGB8888);
        if (!image->buffers[i])
            break;
        optics_window_process_acquire("wl_buffer");
        image->count++;
        offset += (int32_t)opts->byte_counts[i];
    }
    wl_shm_pool_destroy(pool);
    return image->count == opts->count;
}

static bool ensure_shm(wp_platform *pl) {
    if (!pl->cursor_shm && pl->cursor_shm_name)
        pl->cursor_shm = wl_registry_bind(pl->registry, pl->cursor_shm_name, &wl_shm_interface, 1);
    return pl->cursor_shm != nullptr;
}

static cursor_resource *create_image(const optics_window_cursor_image_opts *opts, int32_t total) {
    wp_platform *pl = g_active_pl;
    if (!pl->compositor || !ensure_shm(pl))
        return nullptr;
    cursor_resource *image = calloc(1, sizeof *image);
    if (!image)
        return nullptr;
    image->width = (int32_t)opts->width;
    image->height = (int32_t)opts->height;
    image->hotspot_x = (int32_t)opts->hotspot_x;
    image->hotspot_y = (int32_t)opts->hotspot_y;
    if (!create_buffers(pl->cursor_shm, opts, total, image)) {
        destroy_image(image);
        return nullptr;
    }
    return image;
}

typedef struct shape_info {
    uint32_t shape;
    const char *name, *alias;
} shape_info;

#define SHAPE(id, name, alias) {WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_##id, name, alias}
static const shape_info shapes[] = {
    [OPTICS_WINDOW_CURSOR_DEFAULT] = SHAPE(DEFAULT, "default", "left_ptr"),
    [OPTICS_WINDOW_CURSOR_TEXT] = SHAPE(TEXT, "text", "xterm"),
    [OPTICS_WINDOW_CURSOR_POINTER] = SHAPE(POINTER, "pointer", "hand2"),
    [OPTICS_WINDOW_CURSOR_BUSY] = SHAPE(WAIT, "wait", "watch"),
    [OPTICS_WINDOW_CURSOR_CROSSHAIR] = SHAPE(CROSSHAIR, "crosshair", "cross"),
    [OPTICS_WINDOW_CURSOR_NOT_ALLOWED] = SHAPE(NOT_ALLOWED, "not-allowed", "crossed_circle"),
    [OPTICS_WINDOW_CURSOR_RESIZE_EW] = SHAPE(EW_RESIZE, "ew-resize", "sb_h_double_arrow"),
    [OPTICS_WINDOW_CURSOR_RESIZE_NS] = SHAPE(NS_RESIZE, "ns-resize", "sb_v_double_arrow"),
    [OPTICS_WINDOW_CURSOR_GRAB] = SHAPE(GRAB, "grab", "openhand"),
    [OPTICS_WINDOW_CURSOR_GRABBING] = SHAPE(GRABBING, "grabbing", "closedhand"),
    [OPTICS_WINDOW_CURSOR_RESIZE_NWSE] = SHAPE(NWSE_RESIZE, "nwse-resize", "bottom_right_corner"),
    [OPTICS_WINDOW_CURSOR_RESIZE_NESW] = SHAPE(NESW_RESIZE, "nesw-resize", "bottom_left_corner"),
    [OPTICS_WINDOW_CURSOR_MOVE] = SHAPE(MOVE, "move", "fleur"),
    [OPTICS_WINDOW_CURSOR_COPY] = SHAPE(COPY, "copy", "dnd-copy"),
    [OPTICS_WINDOW_CURSOR_ZOOM_IN] = SHAPE(ZOOM_IN, "zoom-in", "crosshair"),
    [OPTICS_WINDOW_CURSOR_ZOOM_OUT] = SHAPE(ZOOM_OUT, "zoom-out", "crosshair"),
};
#undef SHAPE
static_assert(sizeof shapes / sizeof *shapes == OPTICS_WINDOW_CURSOR_HIDDEN,
              "map every visible shape");

static struct wl_cursor_image *theme_image(wp_platform *pl, optics_window_cursor shape,
                                           uint32_t density) {
    struct wl_cursor_theme **slot = &pl->cursor_themes[density - 1];
    if (!*slot && ensure_shm(pl)) {
        enum : uint32_t { DEFAULT_THEME_SIZE = 24, MAX_THEME_SIZE = 512 };
        const char *size = getenv("XCURSOR_SIZE");
        char *end = nullptr;
        long px = size ? strtol(size, &end, 10) : 0;
        if (px <= 0 || px > MAX_THEME_SIZE || !end || *end)
            px = DEFAULT_THEME_SIZE;
        *slot =
            wl_cursor_theme_load(getenv("XCURSOR_THEME"), (int)px * (int)density, pl->cursor_shm);
    }
    if (!*slot)
        return nullptr;
    const char *names[] = {shapes[shape].name, shapes[shape].alias, "default", "left_ptr"};
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        struct wl_cursor *cursor = wl_cursor_theme_get_cursor(*slot, names[i]);
        if (cursor && cursor->image_count)
            return cursor->images[0];
    }
    return nullptr;
}

static void apply_target(wp_cursor_target *target, cursor_selection selection);

static void preferred_scale(void *data, struct wl_surface *surface, int32_t scale) {
    (void)surface;
    wp_cursor_target *target = data;
    if (scale > 0 && target->scale != scale) {
        target->scale = scale;
        apply_target(target, optics_window_cursor_current());
    }
}

static void ignore_output(void *data, struct wl_surface *surface, struct wl_output *output) {
    (void)data;
    (void)surface;
    (void)output;
}

static void ignore_transform(void *data, struct wl_surface *surface, uint32_t transform) {
    (void)data;
    (void)surface;
    (void)transform;
}

static const struct wl_surface_listener cursor_listener = {
    .enter = ignore_output,
    .leave = ignore_output,
    .preferred_buffer_scale = preferred_scale,
    .preferred_buffer_transform = ignore_transform,
};

static void set_surface(wp_cursor_target *target, struct wl_surface *surface, int32_t x,
                        int32_t y) {
    if (target->tool)
        zwp_tablet_tool_v2_set_cursor(target->tool, target->serial, surface, x, y);
    else
        wl_pointer_set_cursor(g_active_pl->pointer, target->serial, surface, x, y);
}

static void apply_target(wp_cursor_target *target, cursor_selection selection) {
    if (!target->focused)
        return;
    if (selection.shape == OPTICS_WINDOW_CURSOR_HIDDEN) {
        set_surface(target, nullptr, 0, 0);
        return;
    }
    cursor_resource *image = selection.image;
    if (!image && target->device) {
        wp_cursor_shape_device_v1_set_shape(target->device, target->serial,
                                            shapes[selection.shape].shape);
        return;
    }
    wp_platform *pl = g_active_pl;
    if (!target->cursor_surface) {
        target->cursor_surface = wl_compositor_create_surface(pl->compositor);
        if (!target->cursor_surface)
            return;
        if (wl_surface_add_listener(target->cursor_surface, &cursor_listener, target) < 0) {
            wl_surface_destroy(target->cursor_surface);
            target->cursor_surface = nullptr;
            return;
        }
        optics_window_process_acquire("wl_surface");
    }
    const bool scalable =
        wl_surface_get_version(target->cursor_surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION;
    float scale = target->scale > 0 ? (float)target->scale : pl->scale;
    uint32_t density = scalable ? optics_window_cursor_density(
                                      image ? image->count : OPTICS_WINDOW_CURSOR_MAX_SCALE, scale)
                                : 1;
    struct wl_buffer *buffer;
    int32_t x, y, width, height;
    if (image) {
        buffer = image->buffers[density - 1];
        width = image->width;
        height = image->height;
        x = image->hotspot_x;
        y = image->hotspot_y;
    } else {
        struct wl_cursor_image *frame = theme_image(pl, selection.shape, density);
        /* A theme may return the nearest available size. A non-integral
         * logical extent would be a fatal wl_surface.invalid_size. */
        if (!frame || frame->width % density || frame->height % density) {
            density = 1;
            frame = theme_image(pl, selection.shape, density);
        }
        if (!frame || !(buffer = wl_cursor_image_get_buffer(frame)))
            return;
        width = (int32_t)(frame->width / density);
        height = (int32_t)(frame->height / density);
        x = (int32_t)(frame->hotspot_x / density);
        y = (int32_t)(frame->hotspot_y / density);
    }
    /* The hotspot and damage share the cursor surface's logical units. */
    set_surface(target, target->cursor_surface, x, y);
    if (scalable)
        wl_surface_set_buffer_scale(target->cursor_surface, (int32_t)density);
    wl_surface_attach(target->cursor_surface, buffer, 0, 0);
    wl_surface_damage(target->cursor_surface, 0, 0, width, height);
    wl_surface_commit(target->cursor_surface);
}

static void apply_selection(cursor_selection selection) {
    apply_target(&g_active_pl->mouse, selection);
    apply_target(&g_active_pl->pen, selection);
}

void wp_cursor_begin(void) {
    optics_window_cursor_begin((cursor_backend){create_image, destroy_image, apply_selection});
}

void wp_cursor_focus(void *user, struct zwp_tablet_tool_v2 *tool, uint32_t serial, bool focused) {
    wp_platform *pl = user;
    wp_cursor_target *target = tool ? &pl->pen : &pl->mouse;
    if (!focused) {
        if (!tool)
            target->focused = false;
        else if (target->tool == tool)
            wp_cursor_reset(target);
        return;
    }
    if (target->tool != tool)
        wp_cursor_reset(target);
    target->focused = true;
    target->serial = serial;
    target->tool = tool;
    if (!target->device && pl->cursor_shape_mgr)
        target->device =
            tool ? wp_cursor_shape_manager_v1_get_tablet_tool_v2(pl->cursor_shape_mgr, tool)
                 : wp_cursor_shape_manager_v1_get_pointer(pl->cursor_shape_mgr, pl->pointer);
    apply_target(target, optics_window_cursor_current());
}

void wp_cursor_rescale(wp_platform *pl) {
    if (pl->mouse.cursor_surface && !pl->mouse.scale)
        apply_target(&pl->mouse, optics_window_cursor_current());
    if (pl->pen.cursor_surface && !pl->pen.scale)
        apply_target(&pl->pen, optics_window_cursor_current());
}

void wp_cursor_reset(wp_cursor_target *target) {
    if (target->device)
        wp_cursor_shape_device_v1_destroy(target->device);
    if (target->cursor_surface) {
        wl_surface_destroy(target->cursor_surface);
        optics_window_process_release("wl_surface");
    }
    *target = (wp_cursor_target){};
}

void wp_cursor_cleanup(wp_platform *pl) {
    wp_cursor_reset(&pl->mouse);
    wp_cursor_reset(&pl->pen);
    optics_window_cursor_end();
    wp_cursor_drop_shm(pl);
}

void wp_cursor_drop_shm(wp_platform *pl) {
    for (unsigned i = 0; i < OPTICS_WINDOW_CURSOR_MAX_SCALE; ++i)
        if (pl->cursor_themes[i]) {
            wl_cursor_theme_destroy(pl->cursor_themes[i]);
            pl->cursor_themes[i] = nullptr;
        }
    if (pl->cursor_shm)
        wl_shm_destroy(pl->cursor_shm);
    pl->cursor_shm = nullptr;
    pl->cursor_shm_name = 0;
}
