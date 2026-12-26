/* One xdg_surface.configure closes a batch of independent role events.
 * Keep the applied snapshot visible until that boundary, even when only
 * the frame owner changes and the swapchain stays the same size. */
#include "wayland/internal.h"

OPTICS_WINDOW_API optics_window_state optics_window_get_state(void) {
    if (!g_active_pl || optics_window_headless__active())
        return (optics_window_state){};
    return g_active_pl->state;
}

static bool has_grab(const wp_platform *pl) {
    return pl && pl->seat && pl->toplevel && pl->primary_held && !optics_window_headless__active();
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    wp_platform *pl = g_active_pl;
    if (has_grab(pl))
        xdg_toplevel_move(pl->toplevel, pl->seat, pl->press_serial);
}

OPTICS_WINDOW_API void optics_window_start_resize(optics_window_resize_edge edge) {
    wp_platform *pl = g_active_pl;
    if (!has_grab(pl) || pl->state.decoration != OPTICS_WINDOW_DECORATION_CLIENT ||
        pl->state.maximized || pl->state.fullscreen)
        return;
    /* An invalid edge is a fatal xdg-shell protocol error. */
    switch (edge) {
    case OPTICS_WINDOW_RESIZE_TOP:
    case OPTICS_WINDOW_RESIZE_BOTTOM:
    case OPTICS_WINDOW_RESIZE_LEFT:
    case OPTICS_WINDOW_RESIZE_RIGHT:
    case OPTICS_WINDOW_RESIZE_TOP_LEFT:
    case OPTICS_WINDOW_RESIZE_TOP_RIGHT:
    case OPTICS_WINDOW_RESIZE_BOTTOM_LEFT:
    case OPTICS_WINDOW_RESIZE_BOTTOM_RIGHT:
        xdg_toplevel_resize(pl->toplevel, pl->seat, pl->press_serial, (uint32_t)edge);
        break;
    }
}

static int initial_size(int requested, int bound) {
    return bound > 0 && requested > bound ? bound : requested;
}

static void surface_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    wp_platform *pl = data;
    xdg_surface_ack_configure(surface, serial);
    const optics_window_state old = pl->state;
    const optics_window_state next = pl->pending.state;
    /* A negotiated frame needs an actual decoration event before the first
     * buffer can be attached. Keep the startup deadline in effect until then. */
    if (next.decoration == OPTICS_WINDOW_DECORATION_NONE)
        return;
    pl->state = next;
    if (old.decoration != next.decoration || old.maximized != next.maximized ||
        old.fullscreen != next.fullscreen || old.activated != next.activated ||
        old.resizing != next.resizing || old.can_minimize != next.can_minimize ||
        old.can_maximize != next.can_maximize)
        pl->animation_frame_requested = true;

    /* A zero dimension delegates that axis to the client. Preserve the last
     * floating size through maximize -> fullscreen -> maximize -> restore. */
    bool initial = old.decoration == OPTICS_WINDOW_DECORATION_NONE;
    if (initial) {
        /* Bounds are advice for choosing a default, never a hard limit on
         * explicit sizes or subsequent user resizes. */
        pl->normal_w = initial_size(pl->width, pl->pending.bounds_w);
        pl->normal_h = initial_size(pl->height, pl->pending.bounds_h);
    } else if (!old.maximized && !old.fullscreen) {
        pl->normal_w = pl->width;
        pl->normal_h = pl->height;
    }
    bool restore =
        initial || ((old.maximized || old.fullscreen) && !next.maximized && !next.fullscreen);
    int w = pl->pending.width > 0 ? pl->pending.width : (restore ? pl->normal_w : pl->width);
    int h = pl->pending.height > 0 ? pl->pending.height : (restore ? pl->normal_h : pl->height);
    pl->pending.width = pl->pending.height = 0;
    if (w != pl->width || h != pl->height) {
        pl->width = w;
        pl->height = h;
        pl->resized = true;
        optics_window_emit_resize((uint32_t)w, (uint32_t)h);
    }
}

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
                          struct wl_array *states) {
    (void)t;
    wp_platform *pl = data;
    pl->pending.width = w;
    pl->pending.height = h;
    optics_window_state *s = &pl->pending.state;
    s->maximized = s->fullscreen = s->activated = s->resizing = false;
    uint32_t *value;
    wl_array_for_each(value, states) {
        switch (*value) {
        case XDG_TOPLEVEL_STATE_MAXIMIZED:
            s->maximized = true;
            break;
        case XDG_TOPLEVEL_STATE_FULLSCREEN:
            s->fullscreen = true;
            break;
        case XDG_TOPLEVEL_STATE_ACTIVATED:
            s->activated = true;
            break;
        case XDG_TOPLEVEL_STATE_RESIZING:
            s->resizing = true;
            break;
        }
    }
}

static void top_close(void *data, struct xdg_toplevel *t) {
    (void)t;
    optics_window_emit_close();
    ((wp_platform *)data)->running = false;
}

static void top_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h) {
    (void)t;
    wp_platform *pl = data;
    pl->pending.bounds_w = w;
    pl->pending.bounds_h = h;
}

static void top_wm_caps(void *data, struct xdg_toplevel *t, struct wl_array *caps) {
    (void)t;
    optics_window_state *s = &((wp_platform *)data)->pending.state;
    s->can_minimize = s->can_maximize = false;
    uint32_t *cap;
    wl_array_for_each(cap, caps) {
        if (*cap == XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE)
            s->can_maximize = true;
        if (*cap == XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE)
            s->can_minimize = true;
    }
}

static void decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *deco,
                                 uint32_t mode) {
    (void)deco;
    wp_platform *pl = data;
    pl->pending.state.decoration = mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                                       ? OPTICS_WINDOW_DECORATION_NATIVE
                                       : OPTICS_WINDOW_DECORATION_CLIENT;
}

bool wp_toplevel_init(wp_platform *pl, bool client_side_decorations) {
    static const struct xdg_surface_listener surface_listener = {.configure = surface_configure};
    static const struct xdg_toplevel_listener top_listener = {
        .configure = top_configure,
        .close = top_close,
        .configure_bounds = top_bounds,
        .wm_capabilities = top_wm_caps,
    };
    static const struct zxdg_toplevel_decoration_v1_listener deco_listener = {
        .configure = decoration_configure,
    };
    if (!pl->xdg_surface || xdg_surface_add_listener(pl->xdg_surface, &surface_listener, pl) < 0)
        return false;
    pl->toplevel = xdg_surface_get_toplevel(pl->xdg_surface);
    if (!pl->toplevel || xdg_toplevel_add_listener(pl->toplevel, &top_listener, pl) < 0)
        return false;
    const bool negotiate = pl->deco_mgr && !client_side_decorations;
    const bool legacy =
        xdg_toplevel_get_version(pl->toplevel) < XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION;
    pl->pending.state = (optics_window_state){
        .decoration = negotiate ? OPTICS_WINDOW_DECORATION_NONE : OPTICS_WINDOW_DECORATION_CLIENT,
        .can_minimize = legacy,
        .can_maximize = legacy,
    };
    /* Creating a decoration object lets the compositor override set_mode.
     * Hosts with integrated controls keep xdg-shell's default client ownership
     * by never negotiating a server frame for this toplevel. */
    if (negotiate) {
        pl->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(pl->deco_mgr, pl->toplevel);
        if (!pl->deco || zxdg_toplevel_decoration_v1_add_listener(pl->deco, &deco_listener, pl) < 0)
            return false;
        zxdg_toplevel_decoration_v1_set_mode(pl->deco,
                                             ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    return true;
}

void wp_toplevel_destroy(wp_platform *pl) {
    if (pl->deco)
        zxdg_toplevel_decoration_v1_destroy(pl->deco);
    if (pl->toplevel)
        xdg_toplevel_destroy(pl->toplevel);
    if (pl->xdg_surface)
        xdg_surface_destroy(pl->xdg_surface);
}
