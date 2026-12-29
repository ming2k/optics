/* wayland/tablet.c — zwp_tablet_v2 (tablet-tool-unstable-v2) pen input.
 *
 * Bridges Wayland tablet events into the pointer accumulator: pen motion
 * drives the same cursor coordinates, tip contact drives OPTICS_WINDOW_BUTTON_LEFT,
 * and optics_window_input carries pen pressure and eraser state.
 * The tablet-tool protocol state machine (manager → seat →
 * per-tool objects) lives entirely here; display.c discovers the global
 * and seat.c provides the host callbacks.
 *
 * Scope: proximity/motion/frame, tip (contact) and button 1..n as mouse
 * buttons, pressure/tilt axes (pressure consumed; tilt reported through
 * tool capabilities but not surfaced — nothing downstream consumes it
 * yet). The ring/strip/mode-switch surfaces of the protocol are not
 * bound; adding them later does not disturb this file's bridge.
 */

#include "wayland/tablet.h"

#ifdef OPTICS_WINDOW_BACKEND_WAYLAND

#include "platform_internal.h"
#include <stdlib.h>

/* Generated protocol glue (meson wayland module, see libs/window/meson.build). */
#include "tablet-unstable-v2-client-protocol.h"
#include "wayland-client-protocol.h"

/* ------------------------------------------------------------------ */
/*  Pen state accumulated between frames                               */
/* ------------------------------------------------------------------ */

typedef struct wp_pen {
    struct zwp_tablet_tool_v2 *tool;
    struct wp_pen *next;
    bool eraser;
} wp_pen;

typedef struct wp_tablet {
    wp_pen *pens;
    struct zwp_tablet_manager_v2 *mgr;
    struct zwp_tablet_seat_v2 *seat;
    /* Tool currently in proximity (at most one drives pointer semantics;
     * extra tools that enter while one is down are ignored until it
     * leaves — same policy GTK uses to avoid crossed streams). */
    struct zwp_tablet_tool_v2 *active_tool;
    bool in_proximity;
    bool down;       /* tip contact or a barrel button is held */
    bool eraser;     /* tool type says eraser end */
    double pressure; /* normalised 0..1, 1.0 when the tool has none */
} wp_tablet;

/* Created lazily on first tablet-manager global. The host vtable is
 * captured at bind time and must outlive the backend. */
static thread_local wp_tablet g_tablet;
static thread_local optics_window_tablet_host g_host;
/* Seat attach may arrive before or after the manager global (registry
 * order is unspecified); remember the seat for a late manager. */
static thread_local struct wl_seat *g_pending_seat;

/* ------------------------------------------------------------------ */
/*  Pre-fold seam (ADR-0107) for pen state                             */
/* ------------------------------------------------------------------ */
/* Motion and tip/barrel buttons reach ui as POINTER_MOVE/BUTTON via
 * g_host (seat.c routes those through the seam). The remaining
 * pen state ui consumes — pen_active / pen_pressure / pen_eraser — is
 * gated here so the host can observe or rewrite it before the fold. */

static bool tablet_emit_pressure(double pressure) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TABLET,
                              .tablet = {.pressure = (float)pressure,
                                         .eraser = g_tablet.eraser,
                                         .proximity = g_tablet.in_proximity}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    g_tablet.pressure = ev.tablet.pressure;
    return true;
}

static bool tablet_emit_eraser(bool eraser) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TABLET,
                              .tablet = {.pressure = (float)g_tablet.pressure,
                                         .eraser = eraser,
                                         .proximity = g_tablet.in_proximity}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    g_tablet.eraser = ev.tablet.eraser;
    return true;
}

static bool tablet_emit_proximity(bool proximity) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TABLET,
                              .tablet = {.pressure = (float)g_tablet.pressure,
                                         .eraser = g_tablet.eraser,
                                         .proximity = proximity}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    g_tablet.in_proximity = ev.tablet.proximity;
    return true;
}

/* ------------------------------------------------------------------ */
/*  Tool events → pointer accumulator                                  */
/* ------------------------------------------------------------------ */

static void tool_apply_down(bool down) {
    if (down == g_tablet.down)
        return;
    g_tablet.down = down;
    if (g_host.button)
        g_host.button(g_host.user, OPTICS_WINDOW_BUTTON_LEFT, down);
}

static void tablet_tool_proximity_in(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t serial,
                                     struct zwp_tablet_v2 *tablet, struct wl_surface *surface) {
    const wp_pen *pen = data;
    (void)tablet;
    (void)surface;
    if (g_tablet.active_tool && g_tablet.active_tool != tool)
        return; /* a second tool while one is live: ignore until it leaves */
    g_tablet.active_tool = tool;
    (void)tablet_emit_eraser(pen->eraser);
    (void)tablet_emit_proximity(true);
    if (g_host.serial)
        g_host.serial(g_host.user, serial); /* selection ops may be pen-initiated */
    if (g_host.tool_proximity)
        g_host.tool_proximity(g_host.user, tool, serial, true);
}

static void tablet_tool_proximity_out(void *data, struct zwp_tablet_tool_v2 *tool) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    tool_apply_down(false);
    (void)tablet_emit_proximity(false);
    if (g_host.tool_proximity && g_tablet.active_tool)
        g_host.tool_proximity(g_host.user, g_tablet.active_tool, 0, false);
    g_tablet.active_tool = nullptr;
    g_tablet.eraser = false;
    g_tablet.pressure = 0.0;
}

static void tablet_tool_down(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t serial) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    if (g_host.serial)
        g_host.serial(g_host.user, serial);
    tool_apply_down(true);
}

static void tablet_tool_up(void *data, struct zwp_tablet_tool_v2 *tool) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    tool_apply_down(false);
}

static void tablet_tool_motion(void *data, struct zwp_tablet_tool_v2 *tool, wl_fixed_t x,
                               wl_fixed_t y) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    if (g_host.motion)
        g_host.motion(g_host.user, wl_fixed_to_double(x), wl_fixed_to_double(y));
}

static void tablet_tool_pressure(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t p) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    /* Normalised 0..65535 per the protocol. Tools that report no pressure
     * axis deliver none of these events; the default below covers them. */
    (void)tablet_emit_pressure(p / 65535.0);
}

static void tablet_tool_distance(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t d) {
    (void)data;
    (void)tool;
    (void)d; /* hover distance: not consumed yet */
}

static void ignore_tool_axes(void *data, struct zwp_tablet_tool_v2 *tool, wl_fixed_t tx,
                             wl_fixed_t ty) {
    (void)data;
    (void)tool;
    (void)tx;
    (void)ty;
}

static void tablet_tool_button(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t serial,
                               uint32_t button, uint32_t state) {
    (void)data;
    if (tool != g_tablet.active_tool)
        return;
    if (g_host.serial)
        g_host.serial(g_host.user, serial);
    /* Barrel buttons map onto mouse semantics: BTN_STYLUS → RIGHT,
     * BTN_STYLUS2 → MIDDLE, matching the evdev conventions ui's mouse
     * contract is built from. The tip contact keeps LEFT. */
    int i = -1;
    if (button == 0x14b) /* BTN_STYLUS */
        i = OPTICS_WINDOW_BUTTON_RIGHT;
    else if (button == 0x14c) /* BTN_STYLUS2 */
        i = OPTICS_WINDOW_BUTTON_MIDDLE;
    if (i < 0 || !g_host.button)
        return;
    g_host.button(g_host.user, i, state == ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED);
}

static void tablet_tool_frame(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t time) {
    (void)time;
    (void)data;
    (void)tool; /* events were applied as they arrived; nothing to batch */
}

static void tablet_tool_removed(void *data, struct zwp_tablet_tool_v2 *tool) {
    tablet_tool_proximity_out(data, tool);
    wp_pen *pen = data;
    wp_pen **link = &g_tablet.pens;
    while (*link && *link != pen)
        link = &(*link)->next;
    if (*link)
        *link = pen->next;
    zwp_tablet_tool_v2_destroy(tool);
    free(pen);
}

static void tablet_tool_type(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t type) {
    (void)tool;
    wp_pen *pen = data;
    pen->eraser = type == ZWP_TABLET_TOOL_V2_TYPE_ERASER;
}

static void tablet_tool_capability(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t cap) {
    (void)data;
    (void)tool;
    (void)cap; /* tilt/ring/strip presence: informational */
}

static void tablet_tool_done(void *data, struct zwp_tablet_tool_v2 *tool) {
    (void)data;
    (void)tool;
}

/* The protocol can send these events even when the host does not use them. */
static void ignore_tool_id(void *, struct zwp_tablet_tool_v2 *, uint32_t, uint32_t) {}
static void ignore_tool_axis(void *, struct zwp_tablet_tool_v2 *, int32_t) {}

static const struct zwp_tablet_tool_v2_listener tablet_tool_listener = {
    .type = tablet_tool_type,
    .hardware_serial = ignore_tool_id,
    .hardware_id_wacom = ignore_tool_id,
    .capability = tablet_tool_capability,
    .done = tablet_tool_done,
    .removed = tablet_tool_removed,
    .proximity_in = tablet_tool_proximity_in,
    .proximity_out = tablet_tool_proximity_out,
    .down = tablet_tool_down,
    .up = tablet_tool_up,
    .motion = tablet_tool_motion,
    .pressure = tablet_tool_pressure,
    .distance = tablet_tool_distance,
    .tilt = ignore_tool_axes,
    .rotation = ignore_tool_axis,
    .slider = ignore_tool_axis,
    .wheel = ignore_tool_axes,
    .button = tablet_tool_button,
    .frame = tablet_tool_frame,
};

/* ------------------------------------------------------------------ */
/*  Seat → tool plumbing                                               */
/* ------------------------------------------------------------------ */

static void tablet_seat_tool_added(void *data, struct zwp_tablet_seat_v2 *seat,
                                   struct zwp_tablet_tool_v2 *tool) {
    (void)seat;
    (void)data;
    wp_pen *pen = malloc(sizeof *pen);
    if (!pen || zwp_tablet_tool_v2_add_listener(tool, &tablet_tool_listener, pen) < 0) {
        zwp_tablet_tool_v2_destroy(tool);
        free(pen);
        return;
    }
    *pen = (wp_pen){.tool = tool, .next = g_tablet.pens};
    g_tablet.pens = pen;
}

/* Pointer input consumes tool events only. Release unused child proxies. */
static void ignore_tablet(void *, struct zwp_tablet_seat_v2 *, struct zwp_tablet_v2 *tablet) {
    zwp_tablet_v2_destroy(tablet);
}

static void ignore_pad(void *, struct zwp_tablet_seat_v2 *, struct zwp_tablet_pad_v2 *pad) {
    zwp_tablet_pad_v2_destroy(pad);
}

static const struct zwp_tablet_seat_v2_listener tablet_seat_listener = {
    .tablet_added = ignore_tablet,
    .tool_added = tablet_seat_tool_added,
    .pad_added = ignore_pad,
};

/* ------------------------------------------------------------------ */
/*  Backend bridge                          */
/* ------------------------------------------------------------------ */

void optics_window_wayland__tablet_bind_manager(struct wl_registry *reg, uint32_t name,
                                                uint32_t version, /* unused: v1 only (bind below) */
                                                const optics_window_tablet_host *host) {
    (void)version;
    if (g_tablet.mgr)
        return;
    /* v1 is the only protocol version. */
    g_tablet.mgr = wl_registry_bind(reg, name, &zwp_tablet_manager_v2_interface, 1);
    if (!g_tablet.mgr)
        return;
    if (host)
        g_host = *host;
    optics_window_wayland__tablet_set_seat(g_pending_seat);
}

static void drop_tools(void) {
    while (g_tablet.pens) {
        wp_pen *pen = g_tablet.pens;
        g_tablet.pens = pen->next;
        zwp_tablet_tool_v2_destroy(pen->tool);
        free(pen);
    }
    if (g_tablet.seat)
        zwp_tablet_seat_v2_destroy(g_tablet.seat);
    g_tablet = (wp_tablet){.mgr = g_tablet.mgr};
    g_pending_seat = nullptr;
}

void optics_window_wayland__tablet_set_seat(struct wl_seat *seat) {
    if (g_pending_seat && g_pending_seat != seat) {
        /* Retire the cursor role while its tool is still valid. The global
         * manager survives removal and can serve a replacement seat. */
        if (g_tablet.active_tool)
            tablet_tool_proximity_out(nullptr, g_tablet.active_tool);
        drop_tools();
    }
    g_pending_seat = seat;
    if (!g_tablet.mgr || g_tablet.seat || !seat)
        return;
    g_tablet.seat = zwp_tablet_manager_v2_get_tablet_seat(g_tablet.mgr, seat);
    if (g_tablet.seat &&
        zwp_tablet_seat_v2_add_listener(g_tablet.seat, &tablet_seat_listener, nullptr) < 0) {
        zwp_tablet_seat_v2_destroy(g_tablet.seat);
        g_tablet.seat = nullptr;
    }
}

void optics_window_wayland__tablet_fill_input(optics_window_input *in) {
    if (g_tablet.in_proximity)
        in->pointer_kind = OPTICS_WINDOW_POINTER_PEN;
    in->pen_active = g_tablet.in_proximity && g_tablet.down;
    /* Tools without a pressure axis never send pressure events; contact
     * should still read as full pressure so opacity math degrades
     * gracefully to mouse semantics. */
    in->pen_pressure = g_tablet.down && g_tablet.pressure == 0.0 ? 1.0f : (float)g_tablet.pressure;
    in->pen_eraser = g_tablet.in_proximity && g_tablet.eraser;
}

void optics_window_wayland__tablet_reset(void) {
    drop_tools();
    if (g_tablet.mgr)
        zwp_tablet_manager_v2_destroy(g_tablet.mgr);
    g_tablet = (wp_tablet){};
    g_host = (optics_window_tablet_host){};
}

#endif /* OPTICS_WINDOW_BACKEND_WAYLAND */
