/* One xdg_surface.configure closes a batch of independent role events.
 * Keep the applied snapshot visible until that boundary, even when only
 * the frame owner changes and the swapchain stays the same size. */
#include "wayland/internal.h"

OPTICS_WINDOW_API optics_window_state optics_window_get_state(void) {
    if (!g_active_pl || optics_window_headless__active())
        return (optics_window_state){};
    return g_active_pl->state;
}

OPTICS_WINDOW_API optics_window_frame_hints optics_window_get_frame_hints(void) {
    if (!g_active_pl || optics_window_headless__active())
        return (optics_window_frame_hints){};
    return g_active_pl->hints;
}

OPTICS_WINDOW_API bool optics_window_show_window_menu(int32_t x, int32_t y) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->menu_press || !pl->seat || !pl->toplevel || optics_window_headless__active() ||
        !pl->hints.can_show_window_menu || pl->state.fullscreen ||
        pl->state.decoration != OPTICS_WINDOW_DECORATION_CLIENT)
        return false;
    xdg_toplevel_show_window_menu(pl->toplevel, pl->seat, pl->menu_serial, x, y);
    pl->menu_press = false;
    return true;
}

static bool has_grab(const wp_platform *pl) {
    if (!pl || !pl->seat || !pl->toplevel || optics_window_headless__active())
        return false;
    const wp_button_source source = pl->held_by[OPTICS_WINDOW_BUTTON_LEFT];
    return source == WP_SOURCE_POINTER || source == WP_SOURCE_TOUCH;
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    wp_platform *pl = g_active_pl;
    if (has_grab(pl))
        xdg_toplevel_move(pl->toplevel, pl->seat, pl->press_serial);
}

OPTICS_WINDOW_API void optics_window_start_resize(optics_window_resize_edge edge) {
    wp_platform *pl = g_active_pl;
    if (!has_grab(pl) || pl->state.decoration != OPTICS_WINDOW_DECORATION_CLIENT ||
        pl->state.maximized || pl->state.fullscreen || (pl->hints.constrained & edge))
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

/* Acknowledge exactly the configuration captured by the frame being
 * committed. A newer configure can arrive during acquire, rendering or
 * submission. Its serial belongs to a future buffer. Failed WSI presents
 * retry without sending the same serial twice. */
void wp_ack_frame(wp_platform *pl, optics_window_frame_configure configure) {
    if (configure.generation <= pl->acked_generation)
        return;
    xdg_surface_ack_configure(pl->xdg_surface, configure.serial);
    pl->acked_generation = configure.generation;
    pl->ack_pending_commit = true;
}

/* An unchanged, newly hidden, or no-damage state/hint configure can keep its
 * current buffer once every prior configure requiring a painted buffer has
 * actually committed. Otherwise an in-flight resize or failed present could
 * consume this ack with an older buffer. Caller holds surface_mutex when one
 * exists. */
bool wp_ack_compatible_locked(wp_platform *pl, optics_window_frame_configure configure) {
    if (configure.generation <= pl->acked_generation)
        return false;
    const bool compatible = pl->has_geometry_committed && !pl->ack_pending_commit &&
                            pl->acked_generation >= pl->required_paint_generation;
    if (compatible) {
        xdg_surface_ack_configure(pl->xdg_surface, configure.serial);
        pl->acked_generation = configure.generation;
    }
    return compatible;
}

static bool ack_current_buffer(wp_platform *pl) {
    if (pl->has_surface_mutex)
        pthread_mutex_lock(&pl->surface_mutex);
    const bool compatible = wp_ack_compatible_locked(pl, pl->configure);
    if (pl->has_surface_mutex)
        pthread_mutex_unlock(&pl->surface_mutex);
    return compatible;
}

static void surface_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    wp_platform *pl = data;
    (void)surface;
    const optics_window_state old = pl->state;
    const optics_window_state next = pl->pending.state;
    /* A negotiated frame needs an actual decoration event before the first
     * buffer can be attached. Keep the startup deadline in effect until then. */
    if (next.decoration == OPTICS_WINDOW_DECORATION_NONE)
        return;
    ++pl->configure.generation;
    pl->configure.serial = serial;
    const optics_window_frame_hints before = pl->hints;
    const optics_window_frame_hints hints = pl->pending.hints;
    pl->hints = hints;
    pl->state = next;
    const bool mode_changed = old.decoration != next.decoration ||
                              old.maximized != next.maximized ||
                              old.fullscreen != next.fullscreen || before.tiled != hints.tiled;
    const bool resumed = before.suspended && !hints.suspended;
    const bool changed =
        mode_changed || old.activated != next.activated || old.resizing != next.resizing ||
        old.can_minimize != next.can_minimize || old.can_maximize != next.can_maximize ||
        before.constrained != hints.constrained || before.suspended != hints.suspended ||
        before.can_fullscreen != hints.can_fullscreen ||
        before.can_show_window_menu != hints.can_show_window_menu;

    /* A zero dimension delegates that axis to the client. Preserve the last
     * floating size through maximize -> fullscreen -> maximize -> restore. */
    bool initial = old.decoration == OPTICS_WINDOW_DECORATION_NONE;
    if (initial) {
        /* Bounds are advice for choosing a default, never a hard limit on
         * explicit sizes or subsequent user resizes. */
        pl->normal_w = initial_size(pl->width, pl->pending.bounds_w);
        pl->normal_h = initial_size(pl->height, pl->pending.bounds_h);
    } else if (!old.maximized && !old.fullscreen && !before.tiled) {
        pl->normal_w = pl->width;
        pl->normal_h = pl->height;
    }
    bool restore = initial || ((old.maximized || old.fullscreen || before.tiled) &&
                               !next.maximized && !next.fullscreen && !hints.tiled);
    int w = pl->pending.width > 0 ? pl->pending.width : (restore ? pl->normal_w : pl->width);
    int h = pl->pending.height > 0 ? pl->pending.height : (restore ? pl->normal_h : pl->height);
    pl->pending.width = pl->pending.height = 0;
    const bool resized = w != pl->width || h != pl->height;
    const bool must_paint = initial || resized || mode_changed || resumed;
    const bool keep_without_build =
        !must_paint && (hints.suspended || (!changed && !pl->configure_needs_build));
    if (must_paint) {
        pl->required_paint_generation = pl->configure.generation;
        pl->configure_needs_paint = true;
        pl->configure_needs_build = true;
    } else if (keep_without_build) {
        if (!ack_current_buffer(pl)) {
            pl->required_paint_generation = pl->configure.generation;
            pl->configure_needs_paint = true;
            pl->configure_needs_build = true;
        } else if (changed) {
            /* Newly suspended: run one build so the host observes the hint. */
            pl->configure_needs_build = true;
        }
    } else {
        /* Same-size, same-mode state or hint change (e.g. activated,
         * wm_capabilities, resizing, constrained). Defer ack_configure until
         * the next build decides whether pixels actually changed. */
        pl->configure_needs_build = true;
    }
    if (resized) {
        pl->width = w;
        pl->height = h;
        atomic_store_explicit(&pl->resize_generation, pl->configure.generation,
                              memory_order_release);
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
    optics_window_frame_hints *hints = &pl->pending.hints;
    hints->tiled = hints->constrained = 0;
    hints->suspended = false;
    s->maximized = s->fullscreen = s->activated = s->resizing = false;
    uint32_t *value;
    wl_array_for_each(value, states) {
        switch (*value) {
        case XDG_TOPLEVEL_STATE_TILED_LEFT:
            hints->tiled |= OPTICS_WINDOW_RESIZE_LEFT;
            break;
        case XDG_TOPLEVEL_STATE_TILED_RIGHT:
            hints->tiled |= OPTICS_WINDOW_RESIZE_RIGHT;
            break;
        case XDG_TOPLEVEL_STATE_TILED_TOP:
            hints->tiled |= OPTICS_WINDOW_RESIZE_TOP;
            break;
        case XDG_TOPLEVEL_STATE_TILED_BOTTOM:
            hints->tiled |= OPTICS_WINDOW_RESIZE_BOTTOM;
            break;
#ifdef XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION
        case XDG_TOPLEVEL_STATE_SUSPENDED:
            hints->suspended = true;
            break;
#endif
#ifdef XDG_TOPLEVEL_STATE_CONSTRAINED_LEFT_SINCE_VERSION
        case XDG_TOPLEVEL_STATE_CONSTRAINED_LEFT:
            hints->constrained |= OPTICS_WINDOW_RESIZE_LEFT;
            break;
        case XDG_TOPLEVEL_STATE_CONSTRAINED_RIGHT:
            hints->constrained |= OPTICS_WINDOW_RESIZE_RIGHT;
            break;
        case XDG_TOPLEVEL_STATE_CONSTRAINED_TOP:
            hints->constrained |= OPTICS_WINDOW_RESIZE_TOP;
            break;
        case XDG_TOPLEVEL_STATE_CONSTRAINED_BOTTOM:
            hints->constrained |= OPTICS_WINDOW_RESIZE_BOTTOM;
            break;
#endif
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
    optics_window_frame_hints *hints = &((wp_platform *)data)->pending.hints;
    hints->can_fullscreen = hints->can_show_window_menu = false;
    s->can_minimize = s->can_maximize = false;
    uint32_t *cap;
    wl_array_for_each(cap, caps) {
        if (*cap == XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN)
            hints->can_fullscreen = true;
        if (*cap == XDG_TOPLEVEL_WM_CAPABILITIES_WINDOW_MENU)
            hints->can_show_window_menu = true;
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
    pl->pending.hints = (optics_window_frame_hints){
        .can_fullscreen = legacy,
        .can_show_window_menu = legacy,
    };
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
