/* Wayland registry, outputs and display event pump. */
#include "wayland/internal.h"

/* Recompute the scale we should use: max integer scale across the outputs
 * the surface currently sits on. If none known yet, fall back to 1. */
static void wp_recompute_scale(wp_platform *pl) {
    if (pl->has_fractional_scale)
        return;
    int s = 0;
    for (int i = 0; i < pl->n_outputs; i++)
        if (pl->outputs[i].entered && pl->outputs[i].scale > s)
            s = pl->outputs[i].scale;
    if (s <= 0)
        s = 1;
    pl->pending_scale = (float)s;
}

/* ------------------------------------------------------------------ */
/*  xdg_wm_base — answer pings                                          */
/* ------------------------------------------------------------------ */

static void wm_base_ping(void *data, struct xdg_wm_base *b, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = {.ping = wm_base_ping};

/* ------------------------------------------------------------------ */
/*  wl_output — track each output's scale for HiDPI                    */
/* ------------------------------------------------------------------ */

static wp_output *find_output(wp_platform *pl, struct wl_output *wl) {
    for (int i = 0; i < pl->n_outputs; i++)
        if (pl->outputs[i].wl == wl)
            return &pl->outputs[i];
    return nullptr;
}

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                         int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d;
    (void)o;
    (void)x;
    (void)y;
    (void)pw;
    (void)ph;
    (void)sub;
    (void)mk;
    (void)md;
    (void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h,
                     int32_t r) {
    (void)o;
    (void)w;
    (void)h;
    /* ADR-0122: the display's *current* mode carries its refresh rate in mHz
     * (flags == WL_OUTPUT_MODE_CURRENT). Learning it here is what stops the
     * frame loop from clamping a 120/144 Hz panel to an assumed 60 Hz. Mode
     * changes (the user switching refresh rate) re-enter through this same
     * event, so the period stays current. */
    if (!(flags & WL_OUTPUT_MODE_CURRENT) || r <= 0)
        return;
    wp_platform *pl = d;
    pl->refresh_ns = 1000000000000LL / (int64_t)r; /* (1e9 ns * 1000) / mHz */
}
static void out_scale(void *data, struct wl_output *o, int32_t scale) {
    wp_platform *pl = data;
    wp_output *out = find_output(pl, o);
    if (!out)
        return;
    out->scale = scale;
    wp_recompute_scale(pl);
}
static void out_name(void *d, struct wl_output *o, const char *n) {
    (void)d;
    (void)o;
    (void)n;
}
static void out_desc(void *d, struct wl_output *o, const char *n) {
    (void)d;
    (void)o;
    (void)n;
}
static void out_done(void *d, struct wl_output *o) {
    (void)d;
    (void)o;
}

static const struct wl_output_listener output_listener = {
    .geometry = out_geometry,
    .mode = out_mode,
    .done = out_done,
    .scale = out_scale,
    .name = out_name,
    .description = out_desc,
};

/* wl_surface.enter / leave — which outputs the surface is currently on. */
static void surf_enter(void *data, struct wl_surface *s, struct wl_output *o) {
    (void)s;
    wp_platform *pl = data;
    wp_output *out = find_output(pl, o);
    if (out) {
        out->entered = true;
        wp_recompute_scale(pl);
    }
}
static void surf_leave(void *data, struct wl_surface *s, struct wl_output *o) {
    (void)s;
    wp_platform *pl = data;
    wp_output *out = find_output(pl, o);
    if (out) {
        out->entered = false;
        wp_recompute_scale(pl);
    }
}
/* wl_compositor v6: the compositor tells us the integer buffer scale it
 * wants for this surface. This is the modern, authoritative HiDPI signal
 * (niri and others rely on it instead of wl_output.scale + surface.enter). */
static void surf_preferred_buffer_scale(void *data, struct wl_surface *s, int32_t f) {
    (void)s;
    wp_platform *pl = data;
    if (!pl->has_fractional_scale && f >= 1)
        pl->pending_scale = (float)f;
}
static void surf_preferred_buffer_transform(void *d, struct wl_surface *s, uint32_t t) {
    (void)d;
    (void)s;
    (void)t;
}

/* wp_fractional_scale_v1 (wayland-protocols ≥ 1.31, staging) — compositors
 * that expose this global prefer it over wl_surface.preferred_buffer_scale
 * because it carries a 1/120 fractional scale (e.g. 1.25x, 1.5x) instead
 * of an integer. Paired with wp_viewporter, the swapchain renders at exact
 * device resolution and maps cleanly to the logical surface size; without
 * wp_viewporter it degrades safely to the nearest integer buffer scale. */
static void frac_scale_preferred(void *data, struct wp_fractional_scale_v1 *frac, uint32_t scale) {
    (void)frac;
    wp_platform *pl = data;
    if (scale == 0)
        return;
    float f = (float)scale / 120.0f;
    if (f < 1.0f)
        f = 1.0f;
    if (pl->viewport) {
        pl->has_fractional_scale = true;
        pl->pending_scale = f;
    } else {
        int b = (int)(f + 0.5f);
        if (b < 1)
            b = 1;
        pl->pending_scale = (float)b;
    }
}

static const struct wp_fractional_scale_v1_listener fractional_scale_listener = {
    .preferred_scale = frac_scale_preferred,
};

static const struct wl_surface_listener surface_listener = {
    .enter = surf_enter,
    .leave = surf_leave,
    .preferred_buffer_scale = surf_preferred_buffer_scale,
    .preferred_buffer_transform = surf_preferred_buffer_transform,
};

/* ------------------------------------------------------------------ */
/*  Registry                                                           */
/* ------------------------------------------------------------------ */

static void presentation_clock(void *data, struct wp_presentation *presentation, uint32_t id) {
    (void)presentation;
    wp_platform *pl = data;
    pl->presentation_clock_id = id;
}

static const struct wp_presentation_listener presentation_listener = {
    .clock_id = presentation_clock,
};

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                       uint32_t version) {
    wp_platform *pl = data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        /* v6 gives wl_surface.preferred_buffer_scale (HiDPI). */
        pl->compositor =
            wl_registry_bind(reg, name, &wl_compositor_interface, version < 6 ? version : 6);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        pl->cursor_shm_name = name;
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        /* Never exceed the generated protocol or the last audited listener. */
        uint32_t supported = (uint32_t)xdg_wm_base_interface.version;
        if (supported > 7)
            supported = 7;
        pl->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface,
                                       version < supported ? version : supported);
        xdg_wm_base_add_listener(pl->wm_base, &wm_base_listener, pl);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        wp_bind_seat(pl, name, version);
    } else if (strcmp(iface, zwp_tablet_manager_v2_interface.name) == 0) {
        /* Pen input (see wayland/tablet.c); no tablet → inert no-ops. */
        wp_bind_tablet_manager(pl, name, version);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        if (pl->n_outputs < WP_MAX_OUTPUTS) {
            /* version 2 introduces .scale; ask for it if available. */
            uint32_t v = version < 2 ? version : 2;
            wp_output *out = &pl->outputs[pl->n_outputs++];
            out->wl = wl_registry_bind(reg, name, &wl_output_interface, v);
            out->name = name;
            out->scale = 1;
            out->entered = false;
            wl_output_add_listener(out->wl, &output_listener, pl);
        }
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
        pl->data_device_mgr = wl_registry_bind(reg, name, &wl_data_device_manager_interface,
                                               version < 3 ? version : 3);
        wp_maybe_create_data_device(pl);
    } else if (strcmp(iface, zwp_primary_selection_device_manager_v1_interface.name) == 0) {
        /* primary-selection-unstable-v1: the X11-style middle-click
         * clipboard (mirror of wp_clip_set_text; read on middle press). */
        pl->primsel_mgr =
            wl_registry_bind(reg, name, &zwp_primary_selection_device_manager_v1_interface, 1);
        wp_maybe_create_primsel_device(pl);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        pl->deco_mgr = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    } else if (strcmp(iface, zwp_text_input_manager_v3_interface.name) == 0) {
        pl->ime.manager = wl_registry_bind(reg, name, &zwp_text_input_manager_v3_interface, 1);
    } else if (strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        /* Optional. Application bitmaps use wl_pointer even without this global. */
        pl->cursor_shape_mgr =
            wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        /* fractional-scale-v1 (wayland-protocols ≥ 1.31, staging). The
         * modern HiDPI signal for fractional scales (1.25x, 1.5x). Paired
         * with wp_viewporter for native fractional buffer presentation. */
        pl->fractional_scale_mgr =
            wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        pl->viewporter = wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    } else if (strcmp(iface, zxdg_exporter_v2_interface.name) == 0) {
        /* xdg-foreign-unstable-v2: exports a window handle for portal
         * dialogs (linux/file_dialog_portal.c passes it as parent_window). */
        pl->foreign_exporter = wl_registry_bind(reg, name, &zxdg_exporter_v2_interface, 1);
    } else if (strcmp(iface, xdg_activation_v1_interface.name) == 0) {
        pl->activation = wl_registry_bind(reg, name, &xdg_activation_v1_interface, 1);
        pl->activation_name = name;
    } else if (strcmp(iface, wp_presentation_interface.name) == 0) {
        /* presentation-time (stable). Optional: without it the loop still
         * paces from wl_surface.frame, and the refresh rate comes from
         * wl_output.mode instead (ADR-0122). */
        pl->presentation = wl_registry_bind(reg, name, &wp_presentation_interface, 1);
        if (pl->presentation)
            wp_presentation_add_listener(pl->presentation, &presentation_listener, pl);
    }
}

/* Global removal: destroy the proxies we bound for the departing global.
 * Outputs are hot-pluggable, so the slot is recycled (swap with the last)
 * for the array to keep accepting new outputs past WP_MAX_OUTPUTS
 * bind/unbind cycles; the seat tears down every object created from it. */
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
    (void)r;
    wp_platform *pl = d;
    for (int i = 0; i < pl->n_outputs; i++) {
        if (pl->outputs[i].name == name) {
            bool was_entered = pl->outputs[i].entered;
            wl_output_destroy(pl->outputs[i].wl);
            pl->outputs[i] = pl->outputs[--pl->n_outputs];
            if (was_entered)
                wp_recompute_scale(pl);
            return;
        }
    }
    if (name == pl->cursor_shm_name) {
        wp_cursor_drop_shm(pl);
    }
    if (pl->seat && name == pl->seat_name)
        wp_seat_removed(pl);
    if (pl->activation && name == pl->activation_name) {
        xdg_activation_v1_destroy(pl->activation);
        pl->activation = nullptr;
    }
}
static const struct wl_registry_listener registry_listener = {
    .global = reg_global,
    .global_remove = reg_remove,
};

/* ------------------------------------------------------------------ */
/*  xdg-foreign                                                        */
/* ------------------------------------------------------------------ */

/* xdg-foreign-unstable-v2: the compositor answers an export with a handle
 * string ("<uuid>"), which portal dialogs use as parent_window so the
 * picker stays modal to our window. */
static void foreign_exported_handle(void *data, struct zxdg_exported_v2 *e, const char *handle) {
    wp_platform *pl = data;
    (void)e;
    snprintf(pl->foreign_handle, sizeof pl->foreign_handle, "%s", handle);
}
static const struct zxdg_exported_v2_listener foreign_exported_listener = {
    .handle = foreign_exported_handle,
};

/* ------------------------------------------------------------------ */
/*  Pump Wayland events without blocking the render loop               */
/* ------------------------------------------------------------------ */

/* Kick for the cross-thread wakeup seam (platform_wakeup.h): called from
 * any thread; writes to the eventfd in wp_pump_events' poll set so the loop
 * wakes and drains the callback queue on this (the main) thread. Never
 * blocks: the eventfd is non-blocking, and an EAGAIN just means a kick is
 * already pending. */
void wp_wakeup_kick(void *user) {
    wp_platform *pl = user;
    uint64_t one = 1;
    (void)!write(pl->wakeup_fd, &one, sizeof one);
}

bool wp_pump_events(wp_platform *pl, int timeout_ms) {
    struct wl_display *d = pl->display;
    bool dispatched = false;
    while (wl_display_prepare_read(d) != 0) {
        const int pending = wl_display_dispatch_pending(d);
        if (pending < 0)
            return false;
        dispatched |= pending > 0;
    }
    const int flushed = wl_display_flush(d);
    const bool write_pending = flushed < 0 && errno == EAGAIN;
    if (flushed < 0 && !write_pending) {
        wl_display_cancel_read(d);
        return dispatched;
    }

    /* Poll the Wayland display fd, the wakeup eventfd, the key-repeat
     * timerfd, and (if active) the AT-SPI bus fd together so we wake up on
     * any. `timeout_ms` is the frame-pacing budget: a non-blocking
     * (vsync=false) present leaves the render loop with no point that
     * sleeps, so we block here for up to a frame's worth of time. poll()
     * returns the instant input (or a wakeup / a11y event) arrives —
     * keeping latency low — and otherwise wakes on the deadline so
     * time-based UI (caret blink, ui animations) keeps ticking even with
     * no input. Passing 0 keeps the old non-blocking behaviour. Returns
     * true when any fd was signalled (as opposed to a timeout), so the
     * frame loop can tell an event wake from a deadline expiry. */
    struct pollfd pfds[4];
    int n = 1;
    int wakeup_idx = -1, a11y_idx = -1, repeat_idx = -1;
    pfds[0] = (struct pollfd){
        .fd = wl_display_get_fd(d),
        .events = POLLIN | (write_pending ? POLLOUT : 0),
    };
    if (pl->wakeup_fd >= 0) {
        wakeup_idx = n;
        pfds[n] = (struct pollfd){.fd = pl->wakeup_fd, .events = POLLIN};
        n++;
    }
    if (pl->repeat_fd >= 0) {
        repeat_idx = n;
        pfds[n] = (struct pollfd){.fd = pl->repeat_fd, .events = POLLIN};
        n++;
    }
    if (pl->a11y_fd >= 0) {
        /* AT-SPI is an sd-bus socket — poll its requested mask, not a
         * bare POLLIN: the socket is level-triggered and can read-ready at
         * the kernel with no sd-bus work pending, which would spin the
         * loop and defeat the frame-pacing sleep above. */
        short ev = optics_window_a11y__poll_events();
        if (ev != 0) {
            a11y_idx = n;
            pfds[n] = (struct pollfd){.fd = pl->a11y_fd, .events = ev};
            n++;
        }
    }
    /* A callback already dispatched from the default queue may have granted
     * this frame. Give it to the loop without sleeping for another event. */
    int pr = poll(pfds, n, dispatched ? 0 : timeout_ms);
    if (pr > 0) {
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))
            wl_display_read_events(d);
        else
            wl_display_cancel_read(d);
        if (pfds[0].revents & POLLOUT)
            (void)wl_display_flush(d);
        /* Cross-thread wakeup: a subsystem (colour-scheme watcher) posted
         * a callback from its own thread. Drain the eventfd counter, then
         * run the queued callbacks on this thread. */
        if (wakeup_idx >= 0 && pfds[wakeup_idx].revents & POLLIN) {
            uint64_t count;
            while (read(pl->wakeup_fd, &count, sizeof count) == sizeof count) {
            }
            optics_window_platform_wakeup_drain();
        }
        /* Key repeat tick. Each expiry is one repeated key, capped so a
         * long scheduling stall can't flood the frame with a huge backlog
         * (the coalescing bound desktop toolkits apply too). */
        if (repeat_idx >= 0 && pfds[repeat_idx].revents & POLLIN) {
            wp_drain_repeats(pl);
        }
        /* Any signalled event (POLLIN / POLLHUP / POLLERR) — let sd-bus
         * process it so an error/hangup is consumed rather than re-firing. */
        if (a11y_idx >= 0 && pfds[a11y_idx].revents)
            optics_window_a11y__pump();
    } else {
        wl_display_cancel_read(d);
    }

    const int pending = wl_display_dispatch_pending(d);
    return dispatched || pr > 0 || pending > 0;
}

bool wp_bind_globals(wp_platform *pl) {
    pl->registry = wl_display_get_registry(pl->display);
    wl_registry_add_listener(pl->registry, &registry_listener, pl);
    wl_display_roundtrip(pl->display); /* bind globals */
    wl_display_roundtrip(pl->display); /* seat caps -> pointer/keyboard */

    wp_ime_attach(pl);

    if (!pl->compositor || !pl->wm_base) {
        fprintf(stderr, "compositor missing wl_compositor / xdg_wm_base\n");
        return false;
    }
    return true;
}

bool wp_create_window(wp_platform *pl, const optics_window_opts *cfg) {
    /* --- xdg-shell window --------------------------------------- */
    pl->surface = wl_compositor_create_surface(pl->compositor);
    if (!pl->surface)
        return false;
    optics_window_process_acquire("wl_surface");
    if (wl_surface_add_listener(pl->surface, &surface_listener, pl) < 0)
        return false;
    pl->xdg_surface = xdg_wm_base_get_xdg_surface(pl->wm_base, pl->surface);
    if (!wp_toplevel_init(pl, cfg->client_side_decorations))
        return false;
    xdg_toplevel_set_title(pl->toplevel, cfg->title ? cfg->title : "window");
    xdg_toplevel_set_app_id(pl->toplevel, cfg->app_id ? cfg->app_id : "org.optics.window");

    /* Bind viewport + fractional-scale objects if the compositor exposes both;
     * viewport MUST be created before fractional_scale listener fires so
     * frac_scale_preferred knows fractional presentation is available. */
    if (pl->viewporter) {
        pl->viewport = wp_viewporter_get_viewport(pl->viewporter, pl->surface);
    }
    if (pl->fractional_scale_mgr) {
        pl->fractional_scale_obj = wp_fractional_scale_manager_v1_get_fractional_scale(
            pl->fractional_scale_mgr, pl->surface);
        if (pl->fractional_scale_obj)
            wp_fractional_scale_v1_add_listener(pl->fractional_scale_obj,
                                                &fractional_scale_listener, pl);
    }

    /* Export a window handle for portal dialogs (parent_window). The handle
     * event arrives on the initial roundtrips below. */
    if (pl->foreign_exporter) {
        pl->foreign_exported = zxdg_exporter_v2_export_toplevel(pl->foreign_exporter, pl->surface);
        if (pl->foreign_exported)
            zxdg_exported_v2_add_listener(pl->foreign_exported, &foreign_exported_listener, pl);
    }

    wl_surface_commit(pl->surface);
    /* A sync reply alone does not guarantee the first role configuration. */
    constexpr int64_t configure_timeout_ns = INT64_C(5000000000);
    const int64_t configure_deadline = optics_window_now_ns() + configure_timeout_ns;
    while (pl->state.decoration == OPTICS_WINDOW_DECORATION_NONE) {
        const int64_t remaining = configure_deadline - optics_window_now_ns();
        if (!pl->running || remaining <= 0 || wl_display_get_error(pl->display))
            return false;
        wp_pump_events(pl, (int)optics_window_wake_ns_to_ms_ceil(remaining));
    }
    /* Output and scale events continue through the normal event pump. */
    return pl->running && !wl_display_get_error(pl->display);
}

void wp_disconnect(wp_platform *pl) {
    optics_window_wayland__tablet_reset();
    if (pl->cursor_shape_mgr)
        wp_cursor_shape_manager_v1_destroy(pl->cursor_shape_mgr);

    wp_data_cleanup(pl);

    if (pl->foreign_exported)
        zxdg_exported_v2_destroy(pl->foreign_exported);
    if (pl->foreign_exporter)
        zxdg_exporter_v2_destroy(pl->foreign_exporter);
    if (pl->activation)
        xdg_activation_v1_destroy(pl->activation);

    wp_toplevel_destroy(pl);
    if (pl->fractional_scale_obj)
        wp_fractional_scale_v1_destroy(pl->fractional_scale_obj);
    if (pl->viewport)
        wp_viewport_destroy(pl->viewport);
    /* Display pacing (ADR-0122): drop any grant we are still waiting on
     * before the surface goes away, and release the presentation-time proxy.
     * An unanswered wl_surface.frame is simply never answered. */
    wp_cancel_pulse(pl);
    for (size_t i = 0; i < WP_MAX_PENDING_PRESENTATION_FEEDBACK; ++i)
        if (pl->pending_feedback[i])
            wp_presentation_feedback_destroy(pl->pending_feedback[i]);
    if (pl->presentation)
        wp_presentation_destroy(pl->presentation);
    if (pl->surface) {
        wl_surface_destroy(pl->surface);
        optics_window_process_release("wl_surface");
    }
    for (int i = 0; i < pl->n_outputs; i++)
        if (pl->outputs[i].wl)
            wl_output_destroy(pl->outputs[i].wl);
    wp_seat_shutdown(pl);
    if (pl->ime.manager)
        zwp_text_input_manager_v3_destroy(pl->ime.manager);
    if (pl->fractional_scale_mgr)
        wp_fractional_scale_manager_v1_destroy(pl->fractional_scale_mgr);
    if (pl->viewporter)
        wp_viewporter_destroy(pl->viewporter);
    if (pl->deco_mgr)
        zxdg_decoration_manager_v1_destroy(pl->deco_mgr);
    if (pl->data_device_mgr)
        wl_data_device_manager_destroy(pl->data_device_mgr);
    if (pl->seat)
        wp_seat_release(pl->seat);
    if (pl->wm_base)
        xdg_wm_base_destroy(pl->wm_base);
    if (pl->compositor)
        wl_compositor_destroy(pl->compositor);
    if (pl->registry)
        wl_registry_destroy(pl->registry);
    if (pl->display) {
        /* A disconnected or stalled compositor must not hold shutdown open. */
        (void)wl_display_flush(pl->display);
        /* wl_display_disconnect closes the fd it owns; record the release
         * first so the row balances rather than leaking a permanent +1. */
        optics_window_fd_release_record("fd_display"); /* wl_display_disconnect owns the fd */
        wl_display_disconnect(pl->display);
    }
}
