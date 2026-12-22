/* app_wayland.c — native Wayland window + Vulkan (via gfx) + optics_window_input.
 *
 * Replaces the GLFW glue the examples used to share. Pure Wayland:
 * xdg-shell for the toplevel, xdg-decoration for a server-side title bar
 * when available, xkbcommon for the keymap, and VK_KHR_wayland_surface to
 * hand gfx core a VkSurfaceKHR. Pointer and keyboard events are folded
 * into one optics_window_input per frame (ADR-0029).
 */

#include "wayland_internal.h"

#include "frame_capture.h"
#include <time.h>

static int64_t wp_thread_cpu_ns(void) {
    struct timespec t = {};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0)
        return -1;
    return (int64_t)t.tv_sec * INT64_C(1000000000) + t.tv_nsec;
}

/* The shared keymap's keysym constants are xkbcommon's (ADR-0202). */
static_assert(OPTICS_WINDOW_XKB_BACKSPACE == XKB_KEY_BackSpace, "keysym BackSpace");
static_assert(OPTICS_WINDOW_XKB_TAB == XKB_KEY_Tab, "keysym Tab");
static_assert(OPTICS_WINDOW_XKB_RETURN == XKB_KEY_Return, "keysym Return");
static_assert(OPTICS_WINDOW_XKB_ESCAPE == XKB_KEY_Escape, "keysym Escape");
static_assert(OPTICS_WINDOW_XKB_HOME == XKB_KEY_Home, "keysym Home");
static_assert(OPTICS_WINDOW_XKB_LEFT == XKB_KEY_Left, "keysym Left");
static_assert(OPTICS_WINDOW_XKB_UP == XKB_KEY_Up, "keysym Up");
static_assert(OPTICS_WINDOW_XKB_RIGHT == XKB_KEY_Right, "keysym Right");
static_assert(OPTICS_WINDOW_XKB_DOWN == XKB_KEY_Down, "keysym Down");
static_assert(OPTICS_WINDOW_XKB_END == XKB_KEY_End, "keysym End");
static_assert(OPTICS_WINDOW_XKB_DELETE == XKB_KEY_Delete, "keysym Delete");
static_assert(OPTICS_WINDOW_XKB_ISO_LEFT_TAB == XKB_KEY_ISO_Left_Tab, "keysym ISO_Left_Tab");
static_assert(OPTICS_WINDOW_XKB_KP_FIRST == XKB_KEY_KP_Space, "keysym KP_Space");
static_assert(OPTICS_WINDOW_XKB_KP_SPACE == XKB_KEY_KP_Space, "keysym KP_Space");
static_assert(OPTICS_WINDOW_XKB_KP_TAB == XKB_KEY_KP_Tab, "keysym KP_Tab");
static_assert(OPTICS_WINDOW_XKB_KP_ENTER == XKB_KEY_KP_Enter, "keysym KP_Enter");
static_assert(OPTICS_WINDOW_XKB_KP_HOME == XKB_KEY_KP_Home, "keysym KP_Home");
static_assert(OPTICS_WINDOW_XKB_KP_LEFT == XKB_KEY_KP_Left, "keysym KP_Left");
static_assert(OPTICS_WINDOW_XKB_KP_UP == XKB_KEY_KP_Up, "keysym KP_Up");
static_assert(OPTICS_WINDOW_XKB_KP_RIGHT == XKB_KEY_KP_Right, "keysym KP_Right");
static_assert(OPTICS_WINDOW_XKB_KP_DOWN == XKB_KEY_KP_Down, "keysym KP_Down");
static_assert(OPTICS_WINDOW_XKB_KP_END == XKB_KEY_KP_End, "keysym KP_End");
static_assert(OPTICS_WINDOW_XKB_KP_DELETE == XKB_KEY_KP_Delete, "keysym KP_Delete");
static_assert(OPTICS_WINDOW_XKB_KP_EQUAL == XKB_KEY_KP_Equal, "keysym KP_Equal");
static_assert(OPTICS_WINDOW_XKB_KP_MULTIPLY == XKB_KEY_KP_Multiply, "keysym KP_Multiply");
static_assert(OPTICS_WINDOW_XKB_KP_ADD == XKB_KEY_KP_Add, "keysym KP_Add");
static_assert(OPTICS_WINDOW_XKB_KP_SEPARATOR == XKB_KEY_KP_Separator, "keysym KP_Separator");
static_assert(OPTICS_WINDOW_XKB_KP_SUBTRACT == XKB_KEY_KP_Subtract, "keysym KP_Subtract");
static_assert(OPTICS_WINDOW_XKB_KP_DECIMAL == XKB_KEY_KP_Decimal, "keysym KP_Decimal");
static_assert(OPTICS_WINDOW_XKB_KP_DIVIDE == XKB_KEY_KP_Divide, "keysym KP_Divide");
static_assert(OPTICS_WINDOW_XKB_KP_0 == XKB_KEY_KP_0, "keysym KP_0");
static_assert(OPTICS_WINDOW_XKB_KP_9 == XKB_KEY_KP_9, "keysym KP_9");
static_assert(OPTICS_WINDOW_XKB_KP_LAST == XKB_KEY_KP_Equal, "keysym KP_Equal");
static_assert(OPTICS_WINDOW_XKB_F1 == XKB_KEY_F1, "keysym F1");
static_assert(OPTICS_WINDOW_XKB_F12 == XKB_KEY_F12, "keysym F12");

/* Theme watcher callback: invoked on the window main thread (delivered
 * through the wakeup seam) when the portal emits a SettingChanged for
 * org.freedesktop.appearance.color-scheme. */
static void wp_on_color_scheme_changed(optics_window_color_scheme scheme, void *user) {
    wp_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_color_scheme(pl->ui, scheme);
    pl->animation_frame_requested = true;
}

/* Accessibility-preference watcher callback (ADR-0075): same delivery path
 * as the theme watcher. Applies the three OS accessibility preferences to
 * ui directly — this is the "last mile" that ui cannot own: ui is
 * headless and policy-free, window is the layer that can see the OS. */
static void wp_on_a11y_prefs(const optics_window_a11y_prefs *prefs, void *user) {
    wp_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_a11y_prefs(pl->ui, prefs);
    pl->animation_frame_requested = true;
}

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

/* Main thread: fractional presentation through wp_viewporter is active once
 * the compositor sent a fractional preferred scale and a viewport exists. */
static bool wp_fractional_viewport(const wp_platform *pl) {
    return pl->viewport && pl->has_fractional_scale;
}

/* Main thread: the geometry of a buffer rendered for the current logical size
 * and scale. Its buffer_w/h are the swapchain extent to render at. */
static optics_window_surface_geometry wp_current_geometry(const wp_platform *pl) {
    return optics_window_surface_geometry_for(pl->width, pl->height, pl->scale,
                                              wp_fractional_viewport(pl));
}

/* Stage `g` (buffer scale, viewport destination, opaque region) as pending
 * wl_surface state. Caller holds surface_mutex when one exists, and calls this
 * only immediately before the commit of a buffer `g` describes (or to restore
 * the attached buffer's geometry before a buffer-less commit). Re-staging an
 * unchanged geometry sends nothing. */
static void wp_stage_surface_geometry(wp_platform *pl, const optics_window_surface_geometry *g) {
    if (!pl->surface || (pl->has_geometry_pending &&
                         optics_window_surface_geometry_equal(&pl->geometry_pending, g)))
        return;
    wl_surface_set_buffer_scale(pl->surface, g->buffer_scale);
    if (pl->viewport) {
        /* -1, -1 unsets the destination: an integer-scaled buffer maps 1:1. */
        wp_viewport_set_destination(pl->viewport, g->viewport ? g->logical_w : -1,
                                    g->viewport ? g->logical_h : -1);
    }
    if (pl->compositor) {
        struct wl_region *region = wl_compositor_create_region(pl->compositor);
        if (region) {
            wl_region_add(region, 0, 0, g->logical_w, g->logical_h);
            wl_surface_set_opaque_region(pl->surface, region);
            wl_region_destroy(region);
        }
    }
    pl->geometry_pending = *g;
    pl->has_geometry_pending = true;
}

/* Present `frame` so that its buffer, the surface geometry that buffer has,
 * and the damage it wrote reach the compositor in ONE commit (the WSI commits
 * inside optics_gfx_frame_present). The geometry is reconciled against the
 * swapchain extent actually acquired, so a recreation that did not land at the
 * wanted size still commits legal state. Serialised against the other thread
 * through surface_mutex. Called by whichever thread presents.
 *
 * Damage is not sent here. The WSI owns the surface's buffer commits and
 * damages it from the present's `VkPresentRegionsKHR`, which gfx derives from
 * the frame's damage ledger (ADR-0205); without regions it damages the whole
 * buffer. A `wl_surface_damage_buffer` from this side can only add to that,
 * never narrow it. */
static optics_gfx_result wp_present_frame(wp_platform *pl, optics_gfx_surface *surface,
                                          optics_gfx_frame *frame,
                                          optics_window_surface_geometry want,
                                          wp_present_times *times) {
    const int64_t cpu = times ? wp_thread_cpu_ns() : -1;
    optics_gfx_present_trace trace = {.now_ns = optics_window_now_ns};
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    const optics_window_surface_geometry g =
        optics_window_surface_geometry_reconcile(want, info.width, info.height);

    if (pl->has_surface_mutex) {
        const int64_t start = times ? optics_window_now_ns() : 0;
        pthread_mutex_lock(&pl->surface_mutex);
        if (times)
            times->surface_lock_ns = optics_window_now_ns() - start;
    }
    wp_stage_surface_geometry(pl, &g);
    if (times)
        optics_gfx_frame_set_present_trace(frame, &trace);
    const optics_gfx_result r = optics_gfx_frame_present(frame);
    if (r == OPTICS_GFX_OK) {
        pl->geometry_committed = g;
        pl->has_geometry_committed = true;
    }
    if (pl->has_surface_mutex)
        pthread_mutex_unlock(&pl->surface_mutex);
    if (times) {
        const int64_t end = wp_thread_cpu_ns();
        times->thread_cpu_ns = cpu >= 0 && end >= cpu ? end - cpu : -1;
        times->queue_lock_ns = trace.queue_lock_ns;
        times->wsi_ns = trace.wsi_ns;
    }
    return r;
}

/* A commit that carries no new buffer (keeping the pacing pulse alive).
 * Caller holds surface_mutex when one exists. Geometry staged for a present
 * that never reached the compositor must not be applied to the buffer that is
 * still attached, so the attached buffer's geometry is restored first. */
static void wp_commit_without_buffer(wp_platform *pl) {
    if (pl->has_geometry_pending && pl->has_geometry_committed &&
        !optics_window_surface_geometry_equal(&pl->geometry_pending, &pl->geometry_committed))
        wp_stage_surface_geometry(pl, &pl->geometry_committed);
    wl_surface_commit(pl->surface);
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
/*  Pointer                                                            */
/* ------------------------------------------------------------------ */

/* evdev button code (linux/input-event-codes.h) → ui mouse index, via
 * the shared optics_window_pointer_button layer (platform_input.h) so the
 * Linux-only header never leaks past this file. Unknown buttons (side /
 * extra) return -1 and are ignored. */
static int mouse_index(uint32_t button) {
    optics_window_pointer_button b;
    switch (button) {
    case BTN_LEFT:
        b = OPTICS_WINDOW_POINTER_BUTTON_LEFT;
        break;
    case BTN_RIGHT:
        b = OPTICS_WINDOW_POINTER_BUTTON_RIGHT;
        break;
    case BTN_MIDDLE:
        b = OPTICS_WINDOW_POINTER_BUTTON_MIDDLE;
        break;
    default:
        b = OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN;
        break;
    }
    return optics_window_pointer_button_index(b);
}

/* Forward decl: cursor_apply is defined later (in the cursor section),
 * but ptr_enter needs to call it so the cursor is right when the pointer
 * enters our surface. */
static void cursor_apply(wp_platform *pl);

/* ------------------------------------------------------------------ */
/*  Pre-fold event seam helpers (ADR-0107)                            */
/*                                                                    */
/*  Every ui-facing input mutation goes through one of these: they   */
/*  reify the native event, run the host seam (event_internal.h), and  */
/*  apply the surviving — possibly host-rewritten — event to the       */
/*  accumulator. Platform bookkeeping (serials, cursor shape, DnD      */
/*  state) stays outside the seam.                                    */
/* ------------------------------------------------------------------ */

/* Clamp a text-input-v3 byte offset (-1 = none) into [0, len]. */
static uint32_t clamp_preedit_off(int32_t off, uint32_t len) {
    if (off < 0)
        return 0;
    return (uint32_t)off > len ? len : (uint32_t)off;
}

static bool wp_emit_pointer(wp_platform *pl, optics_window_event_type type, double x, double y) {
    optics_window_event ev = {.type = type, .pointer = {.x = (float)x, .y = (float)y}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    pl->acc.cx = ev.pointer.x;
    pl->acc.cy = ev.pointer.y;
    return true;
}

static bool wp_emit_button(wp_platform *pl, double x, double y, int optics_ui_button, bool down) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_POINTER_BUTTON,
        .button = {.x = (float)x, .y = (float)y, .button = optics_ui_button, .pressed = down}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    int i = ev.button.button;
    if (i < 0 || i >= OPTICS_WINDOW_BUTTON_COUNT)
        return false; /* host rewrote the button out of range: drop */
    pl->acc.cx = ev.button.x;
    pl->acc.cy = ev.button.y;
    bool d = ev.button.pressed;
    if (d && !pl->acc.down[i])
        pl->acc.pressed[i] = true;
    if (!d && pl->acc.down[i])
        pl->acc.released[i] = true;
    pl->acc.down[i] = d;
    return true;
}

static bool wp_emit_scroll(wp_platform *pl, uint32_t axis, double platform_delta, bool continuous) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_SCROLL,
                              .scroll = {.continuous = continuous}};
    double ui = optics_window_scroll_delta(platform_delta);
    if (axis == 0)
        ev.scroll.dy = (float)ui;
    else
        ev.scroll.dx = (float)ui;
    if (!optics_window__event_seam_emit(&ev))
        return false;
    /* The host may move the delta between axes or flip `continuous`. */
    if (ev.scroll.dx != 0.0f)
        optics_window_scroll_accum_delta(&pl->acc.scroll_y, &pl->acc.scroll_px_y, &pl->acc.scroll_x,
                                         &pl->acc.scroll_px_x, 1, (double)ev.scroll.dx,
                                         ev.scroll.continuous);
    if (ev.scroll.dy != 0.0f)
        optics_window_scroll_accum_delta(&pl->acc.scroll_y, &pl->acc.scroll_px_y, &pl->acc.scroll_x,
                                         &pl->acc.scroll_px_x, 0, (double)ev.scroll.dy,
                                         ev.scroll.continuous);
    return true;
}

static bool wp_emit_key(wp_platform *pl, int key, bool pressed, bool repeat, uint32_t mods) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_KEY,
        .keyboard = {.key = key, .pressed = pressed, .repeat = repeat, .mods = mods}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.keyboard.key != 0 && pl->acc.key_count < OPTICS_WINDOW_INPUT_MAX_KEYS)
        pl->acc.keys[pl->acc.key_count++] = (optics_window_key_event){
            .key = ev.keyboard.key, .pressed = ev.keyboard.pressed, .repeat = ev.keyboard.repeat};
    return true;
}

static bool wp_emit_modifiers(wp_platform *pl, uint32_t mods) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_MODIFIERS, .modifiers = {.mods = mods}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    pl->acc.mods = ev.modifiers.mods;
    return true;
}

static bool wp_emit_text(wp_platform *pl, const char *utf8, size_t len) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TEXT_COMMIT,
                              .text = {.utf8 = utf8, .len = len}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.text.utf8 && ev.text.len)
        optics_window_utf8_append(pl->acc.text, sizeof pl->acc.text, ev.text.utf8, ev.text.len);
    return true;
}

static bool wp_emit_preedit(wp_platform *pl, const char *utf8, int32_t cursor_begin,
                            int32_t cursor_end) {
    char clipped[OPTICS_WINDOW_PREEDIT_MAX];
    optics_window_utf8_copy(clipped, sizeof clipped, utf8);
    uint32_t plen = (uint32_t)strlen(clipped);
    uint32_t lo = clamp_preedit_off(cursor_begin, plen);
    uint32_t hi = cursor_end >= 0 ? clamp_preedit_off(cursor_end, plen) : lo;
    if (hi < lo)
        hi = lo;
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_PREEDIT,
        .preedit = {.utf8 = clipped, .len = plen, .cursor = lo, .sel_lo = lo, .sel_hi = hi}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    if (ev.preedit.utf8 && ev.preedit.utf8[0]) {
        optics_window_utf8_copy(pl->acc.preedit, sizeof pl->acc.preedit, ev.preedit.utf8);
        uint32_t alen = (uint32_t)strlen(pl->acc.preedit);
        pl->acc.preedit_cursor = ev.preedit.cursor > alen ? alen : ev.preedit.cursor;
        pl->acc.preedit_sel_lo = ev.preedit.sel_lo > alen ? alen : ev.preedit.sel_lo;
        pl->acc.preedit_sel_hi = ev.preedit.sel_hi > alen ? alen : ev.preedit.sel_hi;
    } else {
        pl->acc.preedit[0] = '\0';
        pl->acc.preedit_cursor = 0;
        pl->acc.preedit_sel_lo = pl->acc.preedit_sel_hi = 0;
    }
    return true;
}

static bool wp_emit_ime_delete(wp_platform *pl, uint32_t before, uint32_t after) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_IME_DELETE,
                              .ime_delete = {.before = before, .after = after}};
    if (!optics_window__event_seam_emit(&ev)) {
        pl->ime.delete_before = pl->ime.delete_after = 0;
        return false;
    }
    pl->ime.delete_before = ev.ime_delete.before;
    pl->ime.delete_after = ev.ime_delete.after;
    pl->ime.has_delete = true;
    return true;
}

/* Drag-and-drop position. The dropped payload itself is delivered through
 * the async paste path (optics_ui_deliver_drop), not folded into optics_window_input;
 * this event carries the cursor position and DnD activity so the host can
 * observe/intercept it like any other pointer motion. */
bool wp_emit_dnd(wp_platform *pl, double x, double y, bool active) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_DND,
                              .dnd = {.x = (float)x, .y = (float)y, .active = active}};
    if (!optics_window__event_seam_emit(&ev))
        return false;
    pl->acc.cx = ev.dnd.x;
    pl->acc.cy = ev.dnd.y;
    return true;
}

/* Lifecycle events are observe-only: window already applied the platform
 * state, so the host may read them but the payload is not folded back. */
static void wp_emit_resize(uint32_t w, uint32_t h) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_RESIZE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .resize = {.width = w, .height = h}};
    (void)optics_window__event_seam_emit(&ev);
}
static void wp_emit_scale(float scale) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_SCALE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .scale = {.scale = scale}};
    (void)optics_window__event_seam_emit(&ev);
}
static void wp_emit_focus(bool focused) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_FOCUS,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .focus = {.focused = focused}};
    (void)optics_window__event_seam_emit(&ev);
}
static void wp_emit_close(void) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_CLOSE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE};
    (void)optics_window__event_seam_emit(&ev);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf,
                      wl_fixed_t x, wl_fixed_t y) {
    (void)p;
    (void)surf;
    wp_platform *pl = data;
    pl->cursor_inside = true;
    pl->cursor_serial = serial;
    (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_ENTER, wl_fixed_to_double(x),
                          wl_fixed_to_double(y));
    cursor_apply(pl);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf) {
    (void)p;
    (void)serial;
    (void)surf;
    wp_platform *pl = data;
    pl->cursor_inside = false;
    /* Off-window sentinel clears hover. */
    (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_LEAVE, -100000.0, -100000.0);
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, wl_fixed_to_double(x),
                          wl_fixed_to_double(y));
}
/* Forward decl: defined in the primary-selection section, but ptr_button
 * needs it for middle-click paste. */

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t t,
                       uint32_t button, uint32_t state) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    int i = mouse_index(button);
    if (i < 0)
        return;
    /* Keep the serial fresh for pointer-initiated selection operations
     * (middle-click paste below, clipboard ops driven by mouse chords). */
    pl->last_serial = serial;
    bool down = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    (void)wp_emit_button(pl, pl->acc.cx, pl->acc.cy, i, down);
    if (down && button == BTN_MIDDLE)
        wp_primsel_paste(pl);
}
/* Wheel vs. touchpad is a *source* property (wl_pointer.axis_source),
 * not a property of the event type: a two-finger touchpad scroll arrives
 * as plain wl_pointer.axis / value120 deltas, exactly like a notched
 * wheel — only axis_source (FINGER/CONTINUOUS vs. WHEEL) distinguishes
 * them. optics_window_scroll_source_is_continuous() is the shared policy. The
 * source is delivered at the head of each frame group (see ptr_frame). */
/* Scroll deltas funnel through optics_window_scroll_accum (platform_input.h):
 * the platform-sign -> ui-sign inversion and the step/pixel channel
 * split live in exactly one place, shared with the win32/cocoa backends
 * and pinned by test_platform_input.c. A two-finger touchpad scroll
 * arrives as plain wl_pointer.axis / value120 deltas, exactly like a
 * notched wheel — only axis_source (FINGER/CONTINUOUS vs. WHEEL)
 * distinguishes them; optics_window_scroll_source_is_continuous() is the shared
 * policy. The source is delivered at the head of each frame group (see
 * ptr_frame). */
static void wp_axis_accum(wp_platform *pl, uint32_t axis, double delta, bool continuous) {
    (void)wp_emit_scroll(pl, axis, delta, continuous);
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t axis,
                     wl_fixed_t value) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    /* Legacy wl_pointer.axis: wheel notches are ~10 units each, positive
     * is a physical wheel-down gesture. ui uses the conventional UI
     * delta contract in which wheel-down is negative (content offset
     * increases), so invert at this platform boundary. A touchpad in
     * two-finger-scroll mode delivers the *same* event shape with pixel
     * units — routed by source onto the continuous channel, where the
     * delta is already in logical px and needs no scaling. Modern
     * compositors deliver via value120 instead — see ptr_axis_value120 —
     * but the legacy event still fires on older compositors, so we keep
     * handling it. */
    bool continuous = optics_window_scroll_source_is_continuous(pl->acc.axis_source);
    double raw = wl_fixed_to_double(value);
    /* Notches: ~10 units each. Continuous: `raw` is already logical px. */
    wp_axis_accum(pl, axis, continuous ? raw : raw / 10.0, continuous);
}
static void ptr_frame(void *d, struct wl_pointer *p) {
    (void)p;
    /* wl_pointer.frame terminates an event group. The axis source is
     * scoped to that group (axis_source precedes the group's axis events
     * and "carries the source information for all events within that
     * frame"), so reset it here: the next group must present its own
     * source before its axis events, and a group that omits it falls
     * back to the conservative wheel default instead of inheriting a
     * stale touchpad classification. */
    wp_platform *pl = d;
    pl->acc.axis_source = 0; /* WL_POINTER_AXIS_SOURCE_WHEEL */
}
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) {
    (void)p;
    wp_platform *pl = d;
    /* Delivered once at the head of each axis-event group, before the
     * axis/value120/discrete events it describes (Wayland pointer
     * protocol ordering) — record it so those handlers can classify. */
    pl->acc.axis_source = s;
}
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {
    (void)d;
    (void)p;
    (void)t;
    (void)a;
}
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {
    (void)d;
    (void)p;
    (void)a;
    (void)v;
}
/* Modern compositors (GNOME, KDE, wlroots ≥ 2022) deliver wheel events
 * here instead of the deprecated `axis` event. value120 is 120 per notch;
 * same Wayland sign convention as `axis`; invert it for ui. Many
 * compositors send BOTH this and `axis` for back-compat — accumulating
 * both would double the scroll, so we ONLY honour value120 when it fires
 * and zero the legacy accumulator contribution. The simplest way: handle
 * value120 here and accept that on compositors that send both, `axis`
 * will redundantly add a small legacy delta — empirically the latter is
 * zero on value120-supporting compositors, so this is fine in practice. */
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {
    (void)p;
    wp_platform *pl = d;
    double norm = (double)v / 120.0;
    /* value120 is specified for wheel sources, but classify by axis_source
     * regardless: a compositor that reports a continuous source here would
     * otherwise deliver sub-notch wheel-sized deltas as whole notches. The
     * 40 px/notch equivalence keeps the two channels commensurable for
     * consumers that fold them together (OPTICS_WINDOW_SCROLL_PIXELS_PER_NOTCH). */
    bool continuous = optics_window_scroll_source_is_continuous(pl->acc.axis_source);
    wp_axis_accum(pl, a, continuous ? norm * OPTICS_WINDOW_SCROLL_PIXELS_PER_NOTCH : norm,
                  continuous);
}
static void ptr_axis_relative_direction(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir) {
    (void)d;
    (void)p;
    (void)a;
    (void)dir;
}

/* ------------------------------------------------------------------ */
/*  Cursor (wayland-cursor)                                            */
/* ------------------------------------------------------------------ */

/* optics_window_set_cursor is a public, context-free API; it reaches the active
 * app's platform through this single static pointer. Set at the top of
 * optics_window_run_wayland, cleared at exit. Documented as thread-affine:
 * callers must drive it from the same thread that runs optics_window_run. */
wp_platform *g_active_pl = nullptr;

void optics_window_request_animation_frame_wayland(void) {
    wp_platform *pl = g_active_pl;
    if (pl)
        pl->animation_frame_requested = true;
}

void optics_window_schedule_wake_ms_wayland(uint32_t delay_ms) {
    wp_platform *pl = g_active_pl;
    if (!pl)
        return;
    pl->wake_deadline_ns =
        optics_window_wake_merge(pl->wake_deadline_ns, optics_window_now_ns(), delay_ms);
}

void optics_window_record_mark_static_wayland(void) {
    wp_platform *pl = g_active_pl;
    if (pl)
        pl->record_static = true;
}

void optics_window_request_frame_skip_render_wayland(void) {
    wp_platform *pl = g_active_pl;
    if (pl)
        pl->frame_skip_render = true;
}

/* Map the public cursor enum to the cursor-shape-v1 shape enum. The
 * compositor renders the cursor with its own configured theme, so we
 * never load a theme ourselves — this is why the cursor always matches
 * the user's desktop (Adwaita on GNOME, Breeze on KDE, …). */
static uint32_t cursor_shape_for(optics_window_cursor c) {
    switch (c) {
    case OPTICS_WINDOW_CURSOR_TEXT:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
    case OPTICS_WINDOW_CURSOR_POINTER:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    case OPTICS_WINDOW_CURSOR_BUSY:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT;
    case OPTICS_WINDOW_CURSOR_CROSSHAIR:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    case OPTICS_WINDOW_CURSOR_NOT_ALLOWED:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED;
    case OPTICS_WINDOW_CURSOR_RESIZE_EW:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE;
    case OPTICS_WINDOW_CURSOR_RESIZE_NS:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE;
    case OPTICS_WINDOW_CURSOR_GRAB:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB;
    case OPTICS_WINDOW_CURSOR_GRABBING:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING;
    case OPTICS_WINDOW_CURSOR_DEFAULT:
    default:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

/* Lazily create the per-pointer cursor_shape_device on first use. The
 * device is per-pointer; we make exactly one and reuse it for the app's
 * lifetime. */
static void cursor_ensure_device(wp_platform *pl) {
    if (pl->cursor_shape_device || !pl->cursor_shape_mgr || !pl->pointer)
        return;
    pl->cursor_shape_device =
        wp_cursor_shape_manager_v1_get_pointer(pl->cursor_shape_mgr, pl->pointer);
}

/* Show `pl->effective_cursor` for the pointer (when it is inside our
 * surface) and for the tablet tool in proximity. No-op without cursor-shape
 * support: the compositor's default cursor stays. Each set_shape carries the
 * enter / proximity_in serial that cursor-shape-v1 requires. */
static void cursor_apply(wp_platform *pl) {
    uint32_t shape = cursor_shape_for(pl->effective_cursor);
    if (pl->cursor_inside && pl->cursor_serial) {
        cursor_ensure_device(pl);
        if (pl->cursor_shape_device)
            wp_cursor_shape_device_v1_set_shape(pl->cursor_shape_device, pl->cursor_serial, shape);
    }
    if (pl->tablet_cursor_device && pl->tablet_cursor_serial)
        wp_cursor_shape_device_v1_set_shape(pl->tablet_cursor_device, pl->tablet_cursor_serial,
                                            shape);
}

static void tablet_cursor_release(wp_platform *pl) {
    if (pl->tablet_cursor_device)
        wp_cursor_shape_device_v1_destroy(pl->tablet_cursor_device);
    pl->tablet_cursor_device = nullptr;
    pl->tablet_cursor_serial = 0;
}

/* Effective cursor: an explicit host optics_window_set_cursor wins; while it is
 * DEFAULT, follow the semantic hint of the ui widget under the pointer
 * (I-beam over text fields, hand over clickable elements, …). Same policy
 * as the Win32/Cocoa backends, evaluated once per frame from the run loop
 * and after every optics_window_set_cursor. Returns true when the effective cursor
 * changed. */
static bool cursor_follow_hint(wp_platform *pl) {
    optics_window_cursor eff = pl->host_cursor;
    if (eff == OPTICS_WINDOW_CURSOR_DEFAULT && pl->ui)
        eff = pl->ui_frame.cursor;
    if (eff == pl->effective_cursor)
        return false;
    pl->effective_cursor = eff;
    return true;
}

/* Public API. Pins a host cursor until reset to OPTICS_WINDOW_CURSOR_DEFAULT, which
 * hands control back to the per-frame ui widget hint. No-op when window was
 * built without cursor-shape protocol support, or before optics_window_run
 * starts. */
OPTICS_WINDOW_API void optics_window_set_cursor(optics_window_cursor cursor) {
    wp_platform *pl = g_active_pl;
    if (!pl)
        return;
    if (cursor < OPTICS_WINDOW_CURSOR_DEFAULT)
        cursor = OPTICS_WINDOW_CURSOR_DEFAULT;
    if (cursor == pl->host_cursor)
        return;
    pl->host_cursor = cursor;
    if (cursor_follow_hint(pl))
        cursor_apply(pl);
}

/* ------------------------------------------------------------------ */
/*  Window state (window/window.h)                                       */
/* ------------------------------------------------------------------ */

/* All optics_window_* APIs operate on g_active_pl — the platform the active
 * optics_window_run call owns. They are documented as thread-affine to
 * optics_window_run and a no-op when no app is active. Each maps directly to the
 * matching xdg_toplevel request; compositors honour them according to
 * their own policy (tiling WMs may ignore maximise / minimise requests). */

OPTICS_WINDOW_API void optics_window_minimize(void) {
    wp_platform *pl = g_active_pl;
    if (pl && pl->toplevel)
        xdg_toplevel_set_minimized(pl->toplevel);
}

OPTICS_WINDOW_API void optics_window_maximize(void) {
    wp_platform *pl = g_active_pl;
    if (pl && pl->toplevel)
        xdg_toplevel_set_maximized(pl->toplevel);
}

OPTICS_WINDOW_API void optics_window_unmaximize(void) {
    wp_platform *pl = g_active_pl;
    if (pl && pl->toplevel)
        xdg_toplevel_unset_maximized(pl->toplevel);
}

OPTICS_WINDOW_API void optics_window_fullscreen(void) {
    wp_platform *pl = g_active_pl;
    if (pl && pl->toplevel)
        xdg_toplevel_set_fullscreen(pl->toplevel, nullptr);
}

OPTICS_WINDOW_API void optics_window_unfullscreen(void) {
    wp_platform *pl = g_active_pl;
    if (pl && pl->toplevel)
        xdg_toplevel_unset_fullscreen(pl->toplevel);
}

OPTICS_WINDOW_API void optics_window_restore(void) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->toplevel)
        return;
    xdg_toplevel_unset_maximized(pl->toplevel);
    xdg_toplevel_unset_fullscreen(pl->toplevel);
}

OPTICS_WINDOW_API bool optics_window_activate_with_token(const char *token) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->activation || !pl->surface || !token || !*token)
        return false;
    xdg_activation_v1_activate(pl->activation, token, pl->surface);
    return true;
}

OPTICS_WINDOW_API void optics_window_focus(void) {
    /* Wayland clients cannot activate themselves; the compositor is the
     * arbiter. Provide the hook for symmetry with future Win32/Cocoa
     * backends where it works. */
    (void)0;
}

OPTICS_WINDOW_API void optics_window_close(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__close();
        return;
    }
    wp_platform *pl = g_active_pl;
    if (pl)
        pl->running = false;
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->toplevel || !pl->seat)
        return;
    xdg_toplevel_move(pl->toplevel, pl->seat, pl->last_serial);
}

OPTICS_WINDOW_API void optics_window_set_title(const char *title) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->toplevel || !title)
        return;
    xdg_toplevel_set_title(pl->toplevel, title);
}

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->toplevel || !opts)
        return;
    pl->min_w = opts->width;
    pl->min_h = opts->height;
    xdg_toplevel_set_min_size(pl->toplevel, opts->width, opts->height);
}

OPTICS_WINDOW_API void optics_window_set_max_size(const optics_window_set_max_size_opts *opts) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->toplevel || !opts)
        return;
    pl->max_w = opts->width;
    pl->max_h = opts->height;
    xdg_toplevel_set_max_size(pl->toplevel, opts->width, opts->height);
}

OPTICS_WINDOW_API bool optics_window_get_geometry(int32_t *out_width, int32_t *out_height) {
    if (optics_window_headless__active())
        return optics_window_headless__get_geometry(out_width, out_height);
    wp_platform *pl = g_active_pl;
    if (!pl)
        return false;
    if (out_width)
        *out_width = pl->width;
    if (out_height)
        *out_height = pl->height;
    return true;
}

struct optics_window_token_capture {
    char token[512];
    bool done;
};

static void xdg_activation_token_done(void *data, struct xdg_activation_token_v1 *token,
                                      const char *token_str) {
    struct optics_window_token_capture *cap = data;
    if (token_str && token_str[0]) {
        strncpy(cap->token, token_str, sizeof(cap->token) - 1);
        cap->token[sizeof(cap->token) - 1] = '\0';
    }
    cap->done = true;
    (void)token;
}

static const struct xdg_activation_token_v1_listener activation_token_listener = {
    .done = xdg_activation_token_done,
};

OPTICS_WINDOW_API int
optics_window_create_activation_token(const optics_window_create_activation_token_opts *opts) {
    wp_platform *pl = g_active_pl;
    if (!pl || !pl->activation || !pl->surface || !opts || !opts->out_buf || opts->out_cap == 0)
        return -1;
    const char *app_id = opts->app_id;
    char *out_buf = opts->out_buf;
    size_t out_cap = opts->out_cap;

    struct wl_event_queue *queue = wl_display_create_queue(pl->display);
    if (!queue)
        return -1;

    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(pl->activation);
    if (!token) {
        wl_event_queue_destroy(queue);
        return -1;
    }

    wl_proxy_set_queue((struct wl_proxy *)token, queue);

    struct optics_window_token_capture cap = {};
    xdg_activation_token_v1_add_listener(token, &activation_token_listener, &cap);

    if (pl->seat && pl->last_serial)
        xdg_activation_token_v1_set_serial(token, pl->last_serial, pl->seat);
    xdg_activation_token_v1_set_surface(token, pl->surface);
    if (app_id && *app_id)
        xdg_activation_token_v1_set_app_id(token, app_id);
    xdg_activation_token_v1_commit(token);
    wl_display_flush(pl->display);

    /* Dedicated event queue dispatch with bounded polling to prevent deadlock
     * while completely isolating the token receipt from the main UI event queue. */
    int display_fd = wl_display_get_fd(pl->display);
    struct pollfd pfd = {.fd = display_fd, .events = POLLIN};
    int retries = 50; /* ~1 second maximum */
    while (!cap.done && retries-- > 0) {
        if (wl_display_dispatch_queue_pending(pl->display, queue) > 0) {
            if (cap.done)
                break;
            continue;
        }
        wl_display_flush(pl->display);
        int pr = poll(&pfd, 1, 20);
        if (pr <= 0)
            continue;
        if (wl_display_dispatch_queue(pl->display, queue) == -1)
            break;
    }

    xdg_activation_token_v1_destroy(token);
    wl_event_queue_destroy(queue);

    if (cap.done && cap.token[0]) {
        strncpy(out_buf, cap.token, out_cap - 1);
        out_buf[out_cap - 1] = '\0';
        return 0;
    }
    return -1;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
    .axis_value120 = ptr_axis_value120,
    .axis_relative_direction = ptr_axis_relative_direction,
};

/* ------------------------------------------------------------------ */
/*  Touch (wl_touch) — single-touch mapped to mouse + OPTICS_WINDOW_BUTTON_LEFT  */
/* ------------------------------------------------------------------ */

/* Multi-touch is intentionally collapsed to a single pointer; ui's input
 * model is mouse + IME, and a proper multi-touch widget API is a follow-on.
 * The first finger down drives the cursor and button state; subsequent
 * fingers without an explicit ID up are tracked but ignored. */

static int32_t g_touch_active_id = -1; /* -1 = no active touch */

static void touch_down(void *data, struct wl_touch *t, uint32_t serial, uint32_t time,
                       struct wl_surface *surf, int32_t id, wl_fixed_t x, wl_fixed_t y) {
    (void)t;
    (void)serial;
    (void)time;
    (void)surf;
    wp_platform *pl = data;
    if (g_touch_active_id == -1) {
        g_touch_active_id = id;
        double tx = wl_fixed_to_double(x), ty = wl_fixed_to_double(y);
        if (!pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT])
            (void)wp_emit_button(pl, tx, ty, OPTICS_WINDOW_BUTTON_LEFT, true);
        else
            (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, tx, ty);
    }
}
static void touch_up(void *data, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id) {
    (void)t;
    (void)serial;
    (void)time;
    wp_platform *pl = data;
    if (g_touch_active_id == id) {
        g_touch_active_id = -1;
        if (pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT])
            (void)wp_emit_button(pl, pl->acc.cx, pl->acc.cy, OPTICS_WINDOW_BUTTON_LEFT, false);
    }
}
static void touch_motion(void *data, struct wl_touch *t, uint32_t time, int32_t id, wl_fixed_t x,
                         wl_fixed_t y) {
    (void)t;
    (void)time;
    wp_platform *pl = data;
    if (g_touch_active_id == id)
        (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, wl_fixed_to_double(x),
                              wl_fixed_to_double(y));
}
static void touch_frame(void *d, struct wl_touch *t) {
    (void)d;
    (void)t;
}
static void touch_cancel(void *d, struct wl_touch *t) {
    (void)d;
    (void)t;
    /* The compositor cancels the entire active sequence; reset state so we
     * do not leave the mouse "stuck down". */
    wp_platform *pl = g_active_pl;
    if (pl) {
        pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT] = false;
    }
    g_touch_active_id = -1;
}
static void touch_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t maj, wl_fixed_t min) {
    (void)d;
    (void)t;
    (void)id;
    (void)maj;
    (void)min;
}
static void touch_orientation(void *d, struct wl_touch *t, int32_t id, wl_fixed_t ori) {
    (void)d;
    (void)t;
    (void)id;
    (void)ori;
}

static const struct wl_touch_listener touch_listener = {
    .down = touch_down,
    .up = touch_up,
    .motion = touch_motion,
    .frame = touch_frame,
    .cancel = touch_cancel,
    .shape = touch_shape,
    .orientation = touch_orientation,
};

/* ------------------------------------------------------------------ */
/*  Keyboard (xkbcommon)                                               */
/* ------------------------------------------------------------------ */

/* -- Client-side key repeat ----------------------------------------
 * Wayland delivers no auto-repeat events; the compositor only tells us
 * the user's preference (wl_keyboard.repeat_info: rate in chars/sec, delay
 * in ms). We implement repeat ourselves: while a key is held, a timerfd in
 * pump_events' poll set fires after `delay` ms and then every 1000/rate ms,
 * and each expiry re-emits the key as optics_window_key_event{pressed=true,
 * repeat=true} plus its UTF-8 text (composed sequences are a per-press
 * affair, so repeats bypass compose and emit the key's own utf8). The
 * repeat follows the newest pressed key and is cancelled by its release,
 * by kb_leave (focus loss), by any other key press, or by a modifier
 * change — matching the X11/desktop behaviour users expect. */

static void wp_repeat_cancel(wp_platform *pl) {
    if (!pl->rep_active)
        return;
    pl->rep_active = false;
    if (pl->repeat_fd >= 0) {
        const struct itimerspec disarm = {};
        (void)timerfd_settime(pl->repeat_fd, 0, &disarm, nullptr);
    }
}

/* (Re)arm the repeat timer for pl->rep_key from the compositor's
 * rate/delay. No-op when repeat is disabled (rate 0, or no repeat_info
 * ever received). */
static void wp_repeat_arm(wp_platform *pl) {
    if (pl->repeat_fd < 0 || pl->repeat_rate <= 0) {
        pl->rep_active = false;
        return;
    }
    long long interval_ns = 1000000000LL / pl->repeat_rate;
    long long delay_ns = (long long)(pl->repeat_delay > 0 ? pl->repeat_delay : 0) * 1000000LL;
    if (delay_ns <= 0)
        delay_ns = interval_ns; /* delay 0: first repeat after one interval */
    struct itimerspec its = {
        .it_value = {.tv_sec = delay_ns / 1000000000LL, .tv_nsec = delay_ns % 1000000000LL},
        .it_interval = {.tv_sec = interval_ns / 1000000000LL,
                        .tv_nsec = interval_ns % 1000000000LL},
    };
    pl->rep_active = timerfd_settime(pl->repeat_fd, 0, &its, nullptr) == 0;
}

/* The plain-text emission of a key press: boundary-aware append of the
 * key's xkb UTF-8 string into the per-frame accumulator, skipping control
 * characters. Shared by the compose fallback in kb_key and by repeats. */
static void kb_emit_text(wp_platform *pl, xkb_keycode_t code) {
    char buf[8];
    int n = xkb_state_key_get_utf8(pl->xkb_state, code, buf, sizeof buf);
    /* optics_window_cp_is_text, not a bare >= 0x20: the Delete keysym's xkb UTF-8
     * mapping is exactly U+007F, so the plain test let every Delete press
     * leak "\x7f" into text_utf8 alongside the (correct) key event. */
    if (n > 0 && optics_window_cp_is_text((unsigned char)buf[0]))
        (void)wp_emit_text(pl, buf, (size_t)n);
}

/* One repeat tick: the key event (repeat=true) plus its text. Repeats
 * deliberately bypass the compose state — a composed sequence completes on
 * the original press; the held key repeats its own character. */
static void repeat_emit_one(wp_platform *pl) {
    if (pl->rep_ui_key)
        (void)wp_emit_key(pl, pl->rep_ui_key, true, true, pl->acc.mods);
    kb_emit_text(pl, pl->rep_key + 8); /* evdev -> xkb */
}

/* -- IM session state ----------------------------------------------
 * The text-input-v3 object is enabled exactly while the window has
 * keyboard focus AND a ui text widget is focused, re-evaluated once per
 * frame after optics_ui_end (im_frame_update). kb_enter/kb_leave only track the
 * window-level focus; the per-frame evaluation owns enable/disable. */

/* Drop every piece of pending composition state: the double-buffered IME
 * batch and the accumulator's preedit. Called when the IM session ends
 * (kb_leave, ti_leave, per-widget blur) so an abandoned composition never
 * renders after focus loss. */
static void im_clear_pending(wp_platform *pl) {
    memset(&pl->ime, 0, sizeof pl->ime);
    pl->acc.preedit[0] = '\0';
    pl->acc.preedit_cursor = 0;
    pl->acc.preedit_sel_lo = pl->acc.preedit_sel_hi = 0;
}

/* End the IM session: disable + commit, drop pending composition state,
 * and reset the surrounding-text memento (the compositor forgets it on
 * disable, so the next enable must re-report even for identical text). */
static void im_deactivate(wp_platform *pl) {
    if (pl->text_input) {
        zwp_text_input_v3_disable(pl->text_input);
        zwp_text_input_v3_commit(pl->text_input);
    }
    pl->im_active = false;
    im_clear_pending(pl);
    free(pl->im_surr);
    pl->im_surr = nullptr;
    pl->im_surr_len = 0;
    pl->im_surr_cursor = 0;
    pl->im_cursor_valid = false;
}

/* Report the widget's text + caret as the IME surrounding text, but only
 * when it changed since the last report (the memento compare is the shared
 * platform_text helper). Returns true when set_surrounding_text was sent;
 * the caller then folds the commit into its own (enable transition or
 * steady-state update). */
static bool im_report_surrounding(wp_platform *pl, const optics_window_text_context *ctx) {
    if (!optics_window_text_memento_update(&pl->im_surr, &pl->im_surr_len, &pl->im_surr_cursor,
                                           ctx->utf8, ctx->len, ctx->cursor))
        return false;
    zwp_text_input_v3_set_surrounding_text(pl->text_input, ctx->utf8, (int32_t)ctx->cursor,
                                           (int32_t)ctx->cursor);
    return true;
}

static void kb_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd,
                      uint32_t size) {
    (void)k;
    wp_platform *pl = data;
    /* The compositor hands us a keymap fd: adopted here, closed on every
     * path below, counted so a leak of it is attributable. */
    optics_window_fd_open_record(fd, "fd_keymap");
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        optics_window_fd_close_record(fd, "fd_keymap");
        return;
    }
    char *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        optics_window_fd_close_record(fd, "fd_keymap");
        return;
    }
    struct xkb_keymap *km = xkb_keymap_new_from_string(pl->xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1,
                                                       XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    optics_window_fd_close_record(fd, "fd_keymap");
    if (!km)
        return;
    struct xkb_state *st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return;
    }
    if (pl->xkb_state)
        xkb_state_unref(pl->xkb_state);
    if (pl->xkb_keymap)
        xkb_keymap_unref(pl->xkb_keymap);
    pl->xkb_keymap = km;
    pl->xkb_state = st;
    /* The held key's meaning may have changed under it. */
    wp_repeat_cancel(pl);
}
/* Window-level keyboard focus. kb_enter deliberately does NOT enable the
 * text input: the wl_keyboard enter arrives before any frame has rendered,
 * so which ui text widget (if any) holds focus is unknowable here —
 * im_frame_update's per-frame evaluation is the single owner of
 * enable/disable and picks the state up on the next frame. kb_leave ends
 * the IM session immediately (and cancels key repeat) rather than waiting
 * for a frame, so an abandoned composition can never linger. */
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf,
                     struct wl_array *keys) {
    (void)k;
    (void)s;
    (void)keys;
    (void)surf;
    wp_platform *pl = d;
    pl->kb_focused = true;
    wp_emit_focus(true);
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf) {
    (void)k;
    (void)s;
    (void)surf;
    wp_platform *pl = d;
    pl->kb_focused = false;
    wp_emit_focus(false);
    wp_repeat_cancel(pl);
    if (pl->im_active)
        im_deactivate(pl);
    else
        im_clear_pending(pl);
}

/* ------------------------------------------------------------------ */
/*  zwp_text_input_v3 listener (IME)                                  */
/* ------------------------------------------------------------------ */

static void ti_enter(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
    wp_platform *pl = data;
    (void)ti;
    pl->text_input_surface = surface;
}

static void ti_leave(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
    wp_platform *pl = data;
    (void)ti;
    (void)surface;
    pl->text_input_surface = nullptr;
    /* The compositor's text-input focus left our surface: drop any pending
     * composition so an abandoned preedit never renders afterwards. */
    im_clear_pending(pl);
}

static void ti_preedit(void *data, struct zwp_text_input_v3 *ti, const char *text,
                       int32_t cursor_begin, int32_t cursor_end) {
    wp_platform *pl = data;
    (void)ti;
    /* boundary-aware copy: a raw byte cap could split a multi-byte sequence
     * at the buffer edge and hand ui invalid UTF-8. */
    optics_window_utf8_copy(pl->ime.preedit, sizeof pl->ime.preedit, text);
    pl->ime.preedit_cursor_begin = cursor_begin;
    pl->ime.preedit_cursor_end = cursor_end; /* active clause (ui underline) */
    pl->ime.has_preedit = true;
}

static void ti_commit(void *data, struct zwp_text_input_v3 *ti, const char *text) {
    wp_platform *pl = data;
    (void)ti;
    optics_window_utf8_copy(pl->ime.commit, sizeof pl->ime.commit, text);
    pl->ime.has_commit = true;
}

static void ti_delete_surrounding(void *data, struct zwp_text_input_v3 *ti, uint32_t before,
                                  uint32_t after) {
    wp_platform *pl = data;
    (void)ti;
    pl->ime.delete_before = before;
    pl->ime.delete_after = after;
    pl->ime.has_delete = true;
}

static void ti_done(void *data, struct zwp_text_input_v3 *ti, uint32_t serial) {
    wp_platform *pl = data;
    (void)ti;
    (void)serial;

    /* Apply pending IME state in the order specified by the protocol:
     * 1. Delete surrounding text
     * 2. Insert commit string
     * 3. Set preedit string
     *
     * The actual deletion is performed by ui when it sees the
     * ime_delete_before / ime_delete_after fields in optics_window_input — we just
     * forward the request through drain_input. */
    if (pl->ime.has_delete)
        (void)wp_emit_ime_delete(pl, pl->ime.delete_before, pl->ime.delete_after);

    if (pl->ime.has_commit && pl->ime.commit[0]) {
        /* Boundary-aware append: an over-long commit is clipped on a
         * code-point boundary instead of being dropped wholesale (old
         * behaviour) or split mid-sequence. */
        (void)wp_emit_text(pl, pl->ime.commit, strlen(pl->ime.commit));
        pl->ime.commit[0] = '\0';
    }

    if (pl->ime.has_preedit)
        (void)wp_emit_preedit(pl, pl->ime.preedit, pl->ime.preedit_cursor_begin,
                              pl->ime.preedit_cursor_end);

    pl->ime.has_commit = false;
    pl->ime.has_preedit = false;
    /* NOTE: delete_before/delete_after are NOT cleared here — drain_input
     * consumes them when it assembles optics_window_input, then clears. This is so
     * a ti_done arriving between frames still delivers the delete request
     * to ui on the next frame. */
}

/* The interface is bound at v1, so the v2-only events below never arrive
 * today. They are still filled in: libwayland aborts the process when any
 * event hits a NULL listener slot, so raising the bind version later must not
 * be the difference between working IME and a crash. */
static void ti_action(void *data, struct zwp_text_input_v3 *ti, uint32_t action, uint32_t serial) {
    (void)data;
    (void)ti;
    (void)action;
    (void)serial;
}

static void ti_language(void *data, struct zwp_text_input_v3 *ti, const char *language) {
    (void)data;
    (void)ti;
    (void)language;
}

static void ti_preedit_hint(void *data, struct zwp_text_input_v3 *ti, uint32_t start, uint32_t end,
                            uint32_t hint) {
    (void)data;
    (void)ti;
    (void)start;
    (void)end;
    (void)hint;
}

static const struct zwp_text_input_v3_listener text_input_listener = {
    .enter = ti_enter,
    .leave = ti_leave,
    .preedit_string = ti_preedit,
    .commit_string = ti_commit,
    .delete_surrounding_text = ti_delete_surrounding,
    .done = ti_done,
    .action = ti_action,
    .language = ti_language,
    .preedit_hint = ti_preedit_hint,
};

static void kb_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key,
                   uint32_t state) {
    (void)k;
    (void)t;
    wp_platform *pl = data;
    if (!pl->xkb_state)
        return;
    pl->last_serial = serial; /* needed for wl_data_device_set_selection */
    bool pressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
    xkb_keycode_t code = key + 8; /* evdev -> xkb */

    /* Keyboard contract (platform_internal.h, ADR-0202): both edges are
     * reported and the id comes from the shared keymap. The level-0 keysym
     * of the key's active layout is its unmodified one, so press and release
     * agree on the id whatever the modifiers did in between; keypad keys also
     * need the effective keysym, where Num Lock picks digit or navigation. */
    xkb_layout_index_t layout = xkb_state_key_get_layout(pl->xkb_state, code);
    const xkb_keysym_t *level0 = nullptr;
    int n_level0 = xkb_keymap_key_get_syms_by_level(pl->xkb_keymap, code, layout, 0, &level0);
    xkb_keysym_t effective = xkb_state_key_get_one_sym(pl->xkb_state, code);
    xkb_keysym_t sym = (n_level0 > 0) ? level0[0] : effective;

    int fk = 0;
    if (pl->acc.key_count < OPTICS_WINDOW_INPUT_MAX_KEYS) {
        fk = optics_window_key_from_xkb(sym, effective);
        if (fk) {
            /* Physical press/release edges carry repeat=false; repeats are
             * synthesised by the timerfd path (repeat_emit_one) and carry
             * repeat=true. ui treats a repeat like any other press. */
            (void)wp_emit_key(pl, fk, pressed, false, pl->acc.mods);
        }
    }

    /* Key repeat follows the newest press and dies on its release. The
     * timer arms even for unmappable keys (fk == 0): they can still repeat
     * their text (e.g. a non-ASCII printable). */
    if (pressed) {
        pl->rep_key = key;
        pl->rep_ui_key = fk;
        wp_repeat_arm(pl);
    } else if (pl->rep_active && pl->rep_key == key) {
        wp_repeat_cancel(pl);
    }

    if (pressed) {
        /* Dead-key composition: feed the press's own keysym (shift-aware,
         * unlike the level-0 id above) to the compose state. While a
         * sequence is composing the press produces no text; a completed
         * sequence emits the composed UTF-8 (possibly several characters);
         * a cancelled or non-sequence key falls back to the plain xkb
         * text. Repeats never reach here — repeat_emit_one bypasses
         * compose on purpose. */
        if (pl->compose_state) {
            xkb_keysym_t csym = xkb_state_key_get_one_sym(pl->xkb_state, code);
            if (xkb_compose_state_feed(pl->compose_state, csym) == XKB_COMPOSE_FEED_ACCEPTED) {
                switch (xkb_compose_state_get_status(pl->compose_state)) {
                case XKB_COMPOSE_COMPOSING:
                    return; /* mid-sequence: swallow this press's text */
                case XKB_COMPOSE_COMPOSED: {
                    char buf[64];
                    int n = xkb_compose_state_get_utf8(pl->compose_state, buf, sizeof buf);
                    xkb_compose_state_reset(pl->compose_state);
                    if (n > 0)
                        (void)wp_emit_text(pl, buf, (size_t)n);
                    return;
                }
                case XKB_COMPOSE_CANCELLED:
                    xkb_compose_state_reset(pl->compose_state);
                    break; /* fall through to the plain text */
                case XKB_COMPOSE_NOTHING:
                default:
                    break;
                }
            }
        }
        kb_emit_text(pl, code);
    }
}
static void kb_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep,
                         uint32_t latched, uint32_t locked, uint32_t group) {
    (void)k;
    (void)serial;
    wp_platform *pl = data;
    if (!pl->xkb_state)
        return;
    enum xkb_state_component changed =
        xkb_state_update_mask(pl->xkb_state, dep, latched, locked, 0, 0, group);
    struct {
        const char *name;
        uint32_t bit;
    } m[] = {
        {XKB_MOD_NAME_SHIFT, OPTICS_WINDOW_MOD_SHIFT},
        {XKB_MOD_NAME_CTRL, OPTICS_WINDOW_MOD_CTRL},
        {XKB_MOD_NAME_ALT, OPTICS_WINDOW_MOD_ALT},
        {XKB_MOD_NAME_LOGO, OPTICS_WINDOW_MOD_SUPER},
    };
    uint32_t new_mods = 0;
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        if (xkb_state_mod_name_is_active(pl->xkb_state, m[i].name, XKB_STATE_MODS_EFFECTIVE) > 0)
            new_mods |= m[i].bit;
    }
    bool mods_changed = (new_mods != pl->acc.mods);
    (void)wp_emit_modifiers(pl, new_mods);

    /* A genuine modifier or layout change ends any in-flight repeat:
     * the held key's meaning (and text) just changed under it. Compositors
     * post an authoritative modifier snapshot after every key event;
     * unchanged snapshots must NOT cancel the repeat timer. */
    if (mods_changed || (changed & (XKB_STATE_MODS_EFFECTIVE | XKB_STATE_LAYOUT_EFFECTIVE)))
        wp_repeat_cancel(pl);
}
/* The compositor's repeat preference (wl_keyboard ≥ v4). rate 0 disables
 * repeat entirely; a change re-arms an in-flight repeat with the new
 * timing. Negative values are protocol-hostile; clamp them. */
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)k;
    wp_platform *pl = d;
    pl->repeat_rate = rate > 0 ? rate : 0;
    pl->repeat_delay = delay > 0 ? delay : 0;
    if (!pl->rep_active)
        return;
    if (pl->repeat_rate == 0)
        wp_repeat_cancel(pl);
    else
        wp_repeat_arm(pl);
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = kb_modifiers,
    .repeat_info = kb_repeat,
};

/* ------------------------------------------------------------------ */
/*  Seat                                                               */
/* ------------------------------------------------------------------ */

/* seat/pointer/keyboard/touch gained a _release request in version 3 (the
 * destructor for objects created from a seat); data_device in version 2.
 * Use _release when the bound version supports it — plain _destroy races
 * the compositor's own cleanup on capability loss / hot-unplug. */
static void wp_pointer_release(struct wl_pointer *p) {
    if (wl_pointer_get_version(p) >= WL_POINTER_RELEASE_SINCE_VERSION)
        wl_pointer_release(p);
    else
        wl_pointer_destroy(p);
}
static void wp_keyboard_release(struct wl_keyboard *k) {
    if (wl_keyboard_get_version(k) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
        wl_keyboard_release(k);
    else
        wl_keyboard_destroy(k);
}
static void wp_touch_release(struct wl_touch *t) {
    if (wl_touch_get_version(t) >= WL_TOUCH_RELEASE_SINCE_VERSION)
        wl_touch_release(t);
    else
        wl_touch_destroy(t);
}
static void wp_seat_release(struct wl_seat *s) {
    if (wl_seat_get_version(s) >= WL_SEAT_RELEASE_SINCE_VERSION)
        wl_seat_release(s);
    else
        wl_seat_destroy(s);
}
static void wp_data_device_release(struct wl_data_device *d) {
    if (wl_data_device_get_version(d) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
        wl_data_device_release(d);
    else
        wl_data_device_destroy(d);
}

/* The text input is per-seat; create it lazily so a seat arriving after
 * startup (or returning after a hot-unplug) gets one too. */
static void wp_maybe_create_text_input(wp_platform *pl) {
    if (pl->text_input || !pl->text_input_mgr || !pl->seat)
        return;
    pl->text_input = zwp_text_input_manager_v3_get_text_input(pl->text_input_mgr, pl->seat);
    if (pl->text_input)
        zwp_text_input_v3_add_listener(pl->text_input, &text_input_listener, pl);
}

/* Tablet bridge (tablet_wayland.c): pen events land in the same
 * accumulator the mouse uses — motion → cursor, tip → LEFT, barrel →
 * RIGHT/MIDDLE — so every existing widget works with a pen unchanged. */
static void tablet_motion(void *user, double x, double y) {
    wp_platform *pl = user;
    (void)wp_emit_pointer(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, x, y);
}
static void tablet_button(void *user, int i, bool down) {
    wp_platform *pl = user;
    (void)wp_emit_button(pl, pl->acc.cx, pl->acc.cy, i, down);
}
static void tablet_serial(void *user, uint32_t serial) {
    wp_platform *pl = user;
    pl->last_serial = serial;
}
static void tablet_tool_proximity(void *user, struct zwp_tablet_tool_v2 *tool, uint32_t serial,
                                  bool in) {
    wp_platform *pl = user;
    tablet_cursor_release(pl);
    if (!in || !pl->cursor_shape_mgr)
        return;
    pl->tablet_cursor_device =
        wp_cursor_shape_manager_v1_get_tablet_tool_v2(pl->cursor_shape_mgr, tool);
    pl->tablet_cursor_serial = serial;
    cursor_apply(pl);
}
static optics_window_tablet_host tablet_host_bridge = {
    /* The platform is a stack object inside optics_window_run_wayland; the
     * registry (and thus tablet globals) can only arrive during that
     * call, where this pointer is set before dispatch starts. Writable
     * on purpose: the vtable is copied (g_host = *host) at bind time,
     * so user must be populated before the first registry dispatch —
     * and .rodata (static const) is not writable, which is why this is
     * not const. */
    .user = nullptr,
    .motion = tablet_motion,
    .button = tablet_button,
    .serial = tablet_serial,
    .tool_proximity = tablet_tool_proximity,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    wp_platform *pl = data;
    bool has_ptr = caps & WL_SEAT_CAPABILITY_POINTER;
    bool has_kb = caps & WL_SEAT_CAPABILITY_KEYBOARD;
    bool has_touch = caps & WL_SEAT_CAPABILITY_TOUCH;

    if (has_ptr && !pl->pointer) {
        pl->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(pl->pointer, &pointer_listener, pl);
    } else if (!has_ptr && pl->pointer) {
        /* The cursor-shape device is per-pointer: it dies with it. */
        if (pl->cursor_shape_device) {
            wp_cursor_shape_device_v1_destroy(pl->cursor_shape_device);
            pl->cursor_shape_device = nullptr;
        }
        pl->cursor_inside = false;
        wp_pointer_release(pl->pointer);
        pl->pointer = nullptr;
    }
    if (has_kb && !pl->keyboard) {
        pl->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(pl->keyboard, &keyboard_listener, pl);
    } else if (!has_kb && pl->keyboard) {
        /* Keyboard gone: end the IM session and any key repeat first, so
         * no composition or held key outlives the device. */
        wp_repeat_cancel(pl);
        if (pl->im_active)
            im_deactivate(pl);
        else
            im_clear_pending(pl);
        pl->kb_focused = false;
        wp_keyboard_release(pl->keyboard);
        pl->keyboard = nullptr;
    }
    if (has_touch && !pl->touch) {
        pl->touch = wl_seat_get_touch(seat);
        if (pl->touch)
            wl_touch_add_listener(pl->touch, &touch_listener, pl);
    } else if (!has_touch && pl->touch) {
        wp_touch_release(pl->touch);
        pl->touch = nullptr;
        g_touch_active_id = -1;
    }

    wp_maybe_create_data_device(pl);
    wp_maybe_create_primsel_device(pl);
    wp_maybe_create_text_input(pl);
}

/* Destroy every object created from pl->seat (capability objects, the data
 * and primary-selection devices, the text input) and then the seat itself.
 * Used when the seat's registry global goes away (hot-unplug). In-flight
 * async drop reads keep their offer via the dnd_job_offer slot, finished
 * on delivery or at app teardown. */
static void seat_teardown(wp_platform *pl) {
    wp_repeat_cancel(pl);
    if (pl->im_active)
        im_deactivate(pl);
    else
        im_clear_pending(pl);
    pl->kb_focused = false;

    if (pl->cursor_shape_device) {
        wp_cursor_shape_device_v1_destroy(pl->cursor_shape_device);
        pl->cursor_shape_device = nullptr;
    }
    pl->cursor_inside = false;
    if (pl->pointer) {
        wp_pointer_release(pl->pointer);
        pl->pointer = nullptr;
    }
    if (pl->keyboard) {
        wp_keyboard_release(pl->keyboard);
        pl->keyboard = nullptr;
    }
    if (pl->touch) {
        wp_touch_release(pl->touch);
        pl->touch = nullptr;
        g_touch_active_id = -1;
    }
    if (pl->text_input) {
        zwp_text_input_v3_destroy(pl->text_input);
        pl->text_input = nullptr;
        pl->text_input_surface = nullptr;
    }
    if (pl->selection_offer) {
        wl_data_offer_destroy(pl->selection_offer);
        pl->selection_offer = nullptr;
        pl->selection_offer_mimes = (struct wp_offer_mimes){};
    }
    if (pl->dnd_offer) {
        wl_data_offer_destroy(pl->dnd_offer);
        pl->dnd_offer = nullptr;
        pl->dnd_offer_mimes = (struct wp_offer_mimes){};
    }
    if (pl->pending_offer_mimes.offer) {
        wl_data_offer_destroy(pl->pending_offer_mimes.offer);
        pl->pending_offer_mimes = (struct wp_offer_mimes){};
    }
    if (pl->copy_source) {
        wl_data_source_destroy(pl->copy_source);
        pl->copy_source = nullptr;
    }
    if (pl->data_device) {
        wp_data_device_release(pl->data_device);
        pl->data_device = nullptr;
    }
    if (pl->primsel_offer) {
        zwp_primary_selection_offer_v1_destroy(pl->primsel_offer);
        pl->primsel_offer = nullptr;
        pl->primsel_offer_mimes = (struct wp_offer_mimes){};
    }
    if (pl->primsel_pending_mimes.offer) {
        zwp_primary_selection_offer_v1_destroy(
            (struct zwp_primary_selection_offer_v1 *)pl->primsel_pending_mimes.offer);
        pl->primsel_pending_mimes = (struct wp_offer_mimes){};
    }
    if (pl->primsel_source) {
        zwp_primary_selection_source_v1_destroy(pl->primsel_source);
        pl->primsel_source = nullptr;
    }
    if (pl->primsel_device) {
        zwp_primary_selection_device_v1_destroy(pl->primsel_device);
        pl->primsel_device = nullptr;
    }
    if (pl->seat) {
        wp_seat_release(pl->seat);
        pl->seat = nullptr;
    }
    pl->seat_name = 0;
}
static void seat_name(void *d, struct wl_seat *s, const char *n) {
    (void)d;
    (void)s;
    (void)n;
}
static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_caps,
    .name = seat_name,
};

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
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        pl->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(pl->wm_base, &wm_base_listener, pl);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        pl->seat = wl_registry_bind(reg, name, &wl_seat_interface, version < 5 ? version : 5);
        pl->seat_name = name;
        wl_seat_add_listener(pl->seat, &seat_listener, pl);
        optics_window_wayland__tablet_attach_seat(pl->seat);
    } else if (strcmp(iface, zwp_tablet_manager_v2_interface.name) == 0) {
        /* Pen input (see tablet_wayland.c); no tablet → inert no-ops. */
        optics_window_wayland__tablet_bind_manager(reg, name, version, &tablet_host_bridge);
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
        pl->text_input_mgr = wl_registry_bind(reg, name, &zwp_text_input_manager_v3_interface, 1);
    } else if (strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        /* cursor-shape-v1 (wayland-protocols ≥ 1.32, staging). The
         * compositor renders the cursor with its own configured theme,
         * so we never load a cursor theme ourselves — the cursor always
         * matches the user's desktop. Optional: compositors that don't
         * expose this global leave optics_window_set_cursor as a no-op. */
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
         * dialogs (file_dialog_portal.c passes it as parent_window). */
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
    } else if (strcmp(iface, wl_subcompositor_interface.name) == 0) {
        /* wl_subcompositor (core Wayland): enables hardware subsurface overlay
         * plane composition between host canvas and UI chrome (ADR-0123). */
        pl->subcompositor = wl_registry_bind(reg, name, &wl_subcompositor_interface, 1);
        pl->subcompositor_name = name;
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
    if (pl->seat && name == pl->seat_name)
        seat_teardown(pl);
    if (pl->activation && name == pl->activation_name) {
        xdg_activation_v1_destroy(pl->activation);
        pl->activation = nullptr;
    }
    if (pl->subcompositor && name == pl->subcompositor_name) {
        wl_subcompositor_destroy(pl->subcompositor);
        pl->subcompositor = nullptr;
    }
}
static const struct wl_registry_listener registry_listener = {
    .global = reg_global,
    .global_remove = reg_remove,
};

/* ------------------------------------------------------------------ */
/*  xdg_surface / xdg_toplevel                                          */
/* ------------------------------------------------------------------ */

static void xdg_surf_configure(void *data, struct xdg_surface *s, uint32_t serial) {
    wp_platform *pl = data;
    xdg_surface_ack_configure(s, serial);
    if (pl->pending_w > 0 && pl->pending_h > 0 &&
        (pl->pending_w != pl->width || pl->pending_h != pl->height)) {
        pl->width = pl->pending_w;
        pl->height = pl->pending_h;
        pl->resized = true;
        wp_emit_resize((uint32_t)pl->width, (uint32_t)pl->height);
    }
}
static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surf_configure,
};

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
                          struct wl_array *states) {
    (void)t;
    (void)states;
    wp_platform *pl = data;
    pl->pending_w = w; /* 0 means "you choose"; handled at surf.configure */
    pl->pending_h = h;
}
static void top_close(void *data, struct xdg_toplevel *t) {
    (void)t;
    wp_emit_close();
    ((wp_platform *)data)->running = false;
}
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) {
    (void)d;
    (void)t;
    (void)w;
    (void)h;
}
static void top_wm_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) {
    (void)d;
    (void)t;
    (void)c;
}
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = top_configure,
    .close = top_close,
    .configure_bounds = top_bounds,
    .wm_capabilities = top_wm_caps,
};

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

/* Internal seam for file_dialog_portal.c (hidden visibility): while a
 * modal portal dialog waits for its D-Bus answer, the wait loop must keep
 * dispatching our display or xdg_wm_base pings go unanswered and the
 * compositor marks the window unresponsive. NULL when no app is running. */
struct wl_display *optics_window_wayland__display(void) {
    return g_active_pl ? g_active_pl->display : nullptr;
}

/* The exported xdg-foreign handle for the active window ("wayland:<handle>"
 * is composed by the caller), or NULL when unavailable. */
const char *optics_window_wayland__foreign_handle(void) {
    return (g_active_pl && g_active_pl->foreign_handle[0]) ? g_active_pl->foreign_handle : nullptr;
}

/* ------------------------------------------------------------------ */
/*  Build one optics_window_input from the accumulated state                      */
/* ------------------------------------------------------------------ */

static void drain_input(wp_platform *pl, optics_window_input *in, float dt) {
    memset(in, 0, sizeof *in);
    in->cursor = (optics_gfx_point){(float)pl->acc.cx, (float)pl->acc.cy};
    in->display_size = (optics_gfx_point){(float)pl->width, (float)pl->height};
    in->dt_seconds = dt;
    in->mods = pl->acc.mods;
    in->scroll_x = (float)pl->acc.scroll_x;
    in->scroll_y = (float)pl->acc.scroll_y;
    in->scroll_pixels_x = (float)pl->acc.scroll_px_x;
    in->scroll_pixels_y = (float)pl->acc.scroll_px_y;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++) {
        in->mouse_down[i] = pl->acc.down[i];
        in->mouse_pressed[i] = pl->acc.pressed[i];
        in->mouse_released[i] = pl->acc.released[i];
    }
    memcpy(in->text_utf8, pl->acc.text, sizeof in->text_utf8);
    memcpy(in->preedit_utf8, pl->acc.preedit, sizeof in->preedit_utf8);
    in->preedit_cursor = pl->acc.preedit_cursor;
    in->preedit_sel_lo = pl->acc.preedit_sel_lo;
    in->preedit_sel_hi = pl->acc.preedit_sel_hi;
    in->key_count = pl->acc.key_count;
    for (uint32_t i = 0; i < pl->acc.key_count; i++)
        in->keys[i] = pl->acc.keys[i];

    /* Forward IME delete_surrounding (text-input-v3). ui consumes it
     * in textfield/textarea to honour compositor corrections (e.g. when
     * an IME replaces "teh" -> "the", it asks us to delete "teh" first). */
    if (pl->ime.delete_before || pl->ime.delete_after) {
        in->ime_delete_before = pl->ime.delete_before;
        in->ime_delete_after = pl->ime.delete_after;
    }
    optics_window_wayland__tablet_fill_input(in);

    /* clear per-frame edges; keep level state (down/cursor/mods). The
     * axis source is per frame-group and reset at wl_pointer.frame
     * (ptr_frame); resetting again here is defense in depth for a
     * compositor that ends a group without a frame event. */
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        pl->acc.pressed[i] = pl->acc.released[i] = false;
    pl->acc.scroll_x = pl->acc.scroll_y = 0.0;
    pl->acc.scroll_px_x = pl->acc.scroll_px_y = 0.0;
    pl->acc.axis_source = 0; /* WL_POINTER_AXIS_SOURCE_WHEEL */
    pl->acc.key_count = 0;
    pl->acc.text[0] = '\0';
    pl->ime.delete_before = pl->ime.delete_after = 0;
    pl->ime.has_delete = false;
}

/* Diagnostics go to stderr, never stdout: a consumer's stdout may be an
 * IPC wire (see optics_gfx_console_logger). */
static void log_raw(const optics_window_input *in) {
    static const char *names[OPTICS_WINDOW_BUTTON_COUNT] = {"left", "right", "middle"};
    for (int b = 0; b < OPTICS_WINDOW_BUTTON_COUNT; b++) {
        if (in->mouse_pressed[b])
            fprintf(stderr, "[raw] mouse press   %s\n", names[b]);
        if (in->mouse_released[b])
            fprintf(stderr, "[raw] mouse release %s\n", names[b]);
    }
    if (in->scroll_x != 0.0f || in->scroll_y != 0.0f || in->scroll_pixels_x != 0.0f ||
        in->scroll_pixels_y != 0.0f)
        fprintf(stderr, "[raw] scroll dx=%.2f dy=%.2f px dx=%.2f dy=%.2f\n", in->scroll_x,
                in->scroll_y, in->scroll_pixels_x, in->scroll_pixels_y);
    for (uint32_t k = 0; k < in->key_count; k++)
        fprintf(stderr, "[raw] key %d %s%s\n", in->keys[k].key,
                in->keys[k].pressed ? "down" : "up  ", in->keys[k].repeat ? " (repeat)" : "");
}

/* ------------------------------------------------------------------ */
/*  Pump Wayland events without blocking the render loop               */
/* ------------------------------------------------------------------ */

/* Kick for the cross-thread wakeup seam (platform_wakeup.h): called from
 * any thread; writes to the eventfd in pump_events' poll set so the loop
 * wakes and drains the callback queue on this (the main) thread. Never
 * blocks: the eventfd is non-blocking, and an EAGAIN just means a kick is
 * already pending. */
static void wp_wakeup_kick(void *user) {
    wp_platform *pl = user;
    uint64_t one = 1;
    (void)!write(pl->wakeup_fd, &one, sizeof one);
}

static bool pump_events(wp_platform *pl, int timeout_ms) {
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
            uint64_t expirations = 0;
            if (read(pl->repeat_fd, &expirations, sizeof expirations) ==
                    (ssize_t)sizeof expirations &&
                pl->rep_active && pl->xkb_state) {
                if (expirations > 8)
                    expirations = 8;
                for (uint64_t i = 0; i < expirations; i++)
                    repeat_emit_one(pl);
            }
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

/* ------------------------------------------------------------------ */
/*  Display pacing (ADR-0122)                                          */
/* ------------------------------------------------------------------ */

enum : uint32_t { WP_FRAME_CALLBACK_TIMEOUT_MS = 200 };

/* wl_surface.frame — the compositor granting us the next frame. This is the
 * clock the whole loop runs on: we do not decide when to draw, the display
 * does. Wayland leaves the callback timestamp's base unspecified. */
static void frame_cb_done(void *data, struct wl_callback *cb, uint32_t time) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace, (wp_pace_trace_sample){
                                              .event = WP_PACE_TRACE_CALLBACK,
                                              .now_ns = optics_window_now_ns(),
                                              .pulse_token = pl->pulse_token,
                                              .callback_ms = time,
                                          });
    pl->frame_cb_fired = true;
    pl->frame_cb_pending = false;
    pl->frame_cb_deadline_ns = 0;
    pl->frame_cb_time_ns = (int64_t)time * 1000000LL;
    if (pl->frame_cb == cb)
        pl->frame_cb = nullptr;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_cb_listener = {.done = frame_cb_done};

static void wp_release_feedback(wp_platform *pl, struct wp_presentation_feedback *fb) {
    for (size_t i = 0; i < WP_MAX_PENDING_PRESENTATION_FEEDBACK; ++i) {
        if (pl->pending_feedback[i] == fb) {
            pl->pending_feedback[i] = nullptr;
            break;
        }
    }
    wp_presentation_feedback_destroy(fb);
}

/* The pacer learns the refresh interval from feedback. Diagnostics preserve
 * the raw compositor timestamp and the advertised clock ID. */
static void feedback_presented(void *data, struct wp_presentation_feedback *fb, uint32_t tv_sec_hi,
                               uint32_t tv_sec_lo, uint32_t tv_nsec, uint32_t refresh,
                               uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace,
                          (wp_pace_trace_sample){
                              .event = WP_PACE_TRACE_PRESENTED,
                              .now_ns = optics_window_now_ns(),
                              .presented =
                                  {
                                      .id = wl_proxy_get_id((struct wl_proxy *)fb),
                                      .flags = flags,
                                      .refresh_ns = refresh,
                                      .nanoseconds = tv_nsec,
                                      .seconds = ((uint64_t)tv_sec_hi << 32) | tv_sec_lo,
                                      .sequence = ((uint64_t)seq_hi << 32) | seq_lo,
                                  },
                          });
    if (refresh > 0)
        pl->refresh_ns = (int64_t)refresh;
    wp_release_feedback(pl, fb);
}
static void feedback_discarded(void *data, struct wp_presentation_feedback *fb) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace, (wp_pace_trace_sample){
                                              .event = WP_PACE_TRACE_DISCARDED,
                                              .now_ns = optics_window_now_ns(),
                                              .feedback_id = wl_proxy_get_id((struct wl_proxy *)fb),
                                          });
    wp_release_feedback(pl, fb);
}
/* sync_output precedes presented/discarded for every feedback object, and the
 * compositor sends it unconditionally — even when the client never bound the
 * matching wl_output. libwayland aborts on the first event whose slot in the
 * listener table is NULL, so this stub is mandatory, not a refinement: without
 * it the client dies on its first presented frame. Which output presented is
 * not needed for pacing; the refresh interval rides on `presented` itself. */
static void feedback_sync_output(void *data, struct wp_presentation_feedback *fb,
                                 struct wl_output *output) {
    (void)data;
    (void)fb;
    (void)output;
}
static const struct wp_presentation_feedback_listener feedback_listener = {
    .sync_output = feedback_sync_output,
    .presented = feedback_presented,
    .discarded = feedback_discarded,
};

/* Subscribe to the next display grant. Must be called before the commit it
 * is meant to pace: the compositor answers a wl_surface.frame request only
 * once the surface has been committed, so a request with no following commit
 * would never fire and the pulse train would stall. */
static void wp_request_pulse(wp_platform *pl) {
    if (pl->frame_cb_pending || !pl->surface)
        return;
    struct wl_callback *cb = wl_surface_frame(pl->surface);
    if (!cb)
        return;
    wl_callback_add_listener(cb, &frame_cb_listener, pl);
    pl->frame_cb = cb;
    pl->frame_cb_pending = true;
    pl->frame_cb_deadline_ns =
        optics_window_now_ns() + WP_FRAME_CALLBACK_TIMEOUT_MS * INT64_C(1000000);
    pl->pulse_token++;
    struct wp_presentation_feedback *fb =
        pl->presentation ? wp_presentation_feedback(pl->presentation, pl->surface) : nullptr;
    if (fb) {
        /* Diagnostic feedback may outlive the pulse that requested it. A
         * failed buffer commit can strand it until the window is destroyed. */
        const size_t slot = pl->next_feedback_slot++ % WP_MAX_PENDING_PRESENTATION_FEEDBACK;
        if (pl->pending_feedback[slot])
            wp_presentation_feedback_destroy(pl->pending_feedback[slot]);
        pl->pending_feedback[slot] = fb;
        wp_presentation_feedback_add_listener(fb, &feedback_listener, pl);
    }
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace,
                          (wp_pace_trace_sample){
                              .event = WP_PACE_TRACE_REQUEST,
                              .now_ns = optics_window_now_ns(),
                              .pulse_token = pl->pulse_token,
                              .feedback_id = fb ? wl_proxy_get_id((struct wl_proxy *)fb) : 0,
                          });
}

/* Drop an outstanding grant (quiescence, teardown). The compositor will simply
 * never answer it; no protocol error. */
static void wp_cancel_pulse(wp_platform *pl) {
    if (pl->frame_cb) {
        wl_callback_destroy(pl->frame_cb);
        pl->frame_cb = nullptr;
    }
    pl->frame_cb_pending = false;
    pl->frame_cb_deadline_ns = 0;
}

static void wp_arm_paint_pulse(wp_platform *pl, bool *pulse_from_paint) {
    if (pl->frame_cb_pending && !*pulse_from_paint)
        wp_cancel_pulse(pl);
    wp_request_pulse(pl);
    *pulse_from_paint = pl->frame_cb_pending;
}

/* True if the input accumulator holds genuine user activity (pointer motion,
 * buttons, scroll, keys, or text/IME) since the last check. Frame-callback and
 * buffer-release traffic from our own present does NOT touch the accumulator,
 * so this stays false when the user is idle — which is what lets the loop drop
 * to a low idle frame rate. `*pcx`/`*pcy` carry the previous cursor position so
 * motion can be detected; they are updated in place. */
static bool acc_has_discrete_input(const wp_platform *pl) {
    if (pl->acc.key_count != 0 || pl->acc.text[0] != '\0' || pl->acc.preedit[0] != '\0' ||
        pl->acc.scroll_x != 0.0 || pl->acc.scroll_y != 0.0 || pl->acc.scroll_px_x != 0.0 ||
        pl->acc.scroll_px_y != 0.0)
        return true;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++) {
        if (pl->acc.pressed[i] || pl->acc.released[i])
            return true;
    }
    return false;
}

static bool acc_has_user_input(wp_platform *pl, double *pcx, double *pcy) {
    bool moved = (pl->acc.cx != *pcx) || (pl->acc.cy != *pcy);
    *pcx = pl->acc.cx;
    *pcy = pl->acc.cy;
    bool edge = acc_has_discrete_input(pl);
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        edge = edge || pl->acc.down[i];
    return moved || edge;
}

/* ------------------------------------------------------------------ */
/*  System theme detection (best-effort, no extra deps)               */
/* ------------------------------------------------------------------ */

/* System colour-scheme query is provided by window (src/theme_linux.c).
 * Drop the local copy so we have one source of truth and so future live
 * updates / portal queries plug in here. */

/* ------------------------------------------------------------------ */
/*  Vulkan surface helpers (platform-specific)                        */
/* ------------------------------------------------------------------ */

static VkSurfaceKHR wp_create_vk_surface(const optics_gfx_device *device,
                                         struct wl_display *display,
                                         struct wl_surface *wl_surface) {
    VkWaylandSurfaceCreateInfoKHR wsci = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = display,
        .surface = wl_surface,
    };
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    if (vkCreateWaylandSurfaceKHR(optics_gfx_device_vk_instance(device), &wsci, nullptr,
                                  &vk_surface) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    /* The VkSurfaceKHR lives until this backend destroys it, so it is a
     * process-scope row rather than a device-scope one (ADR-0129). */
    optics_window_process_acquire("vk_surface");
    return vk_surface;
}

static void wp_destroy_vk_surface(const optics_gfx_device *device, VkSurfaceKHR vk_surface) {
    if (vk_surface && device) {
        vkDestroySurfaceKHR(optics_gfx_device_vk_instance(device), vk_surface, nullptr);
        optics_window_process_release("vk_surface");
    }
}

/* ------------------------------------------------------------------ */
/*  Per-frame IM evaluation (text-input-v3)                              */
/* ------------------------------------------------------------------ */

/* Once per frame after optics_ui_end: keep the text input enabled exactly while
 * the window has keyboard focus AND a ui text widget is focused, report
 * the widget's surrounding text when it changes, and position the IME
 * candidate window at the caret.
 *
 * Why per-frame: the wl_keyboard enter arrives before any frame has
 * rendered, so at enter time we cannot know whether a text widget holds
 * ui focus; and ui-side focus changes (Tab traversal, click) never
 * produce Wayland events at all. optics_ui_text_context_get() is the one
 * authoritative signal, refreshed by the focused text widget every frame,
 * so this evaluation owns enable/disable outright — kb_enter/kb_leave only
 * track the window-level focus that gates it. Transitions alone issue
 * protocol requests; steady state sends nothing (surrounding text goes out
 * only on content/cursor change, via the memento compare). */
static void im_frame_update(wp_platform *pl) {
    if (!pl->text_input || !pl->ui)
        return;

    const optics_window_text_context ctx = pl->ui_frame.text;
    bool want = pl->kb_focused && ctx.utf8 != nullptr;
    if (want != pl->im_active) {
        if (want) {
            zwp_text_input_v3_enable(pl->text_input);
            zwp_text_input_v3_set_content_type(pl->text_input,
                                               ctx.multiline
                                                   ? ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE
                                                   : ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                               ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
            im_report_surrounding(pl, &ctx); /* fresh session: always reports */
            zwp_text_input_v3_commit(pl->text_input);
            pl->im_active = true;
        } else {
            im_deactivate(pl);
        }
    } else if (want) {
        /* Steady state: report surrounding text only when it changed. */
        if (im_report_surrounding(pl, &ctx))
            zwp_text_input_v3_commit(pl->text_input);
    }

    /* Candidate window follows the caret — only send when the integer
     * rectangle changed so steady-state frames do not spam protocol commits. */
    if (pl->im_active && pl->text_input_surface) {
        optics_gfx_rect caret = ctx.caret;
        if (caret.w > 0.0f) {
            int32_t cx = (int32_t)caret.x;
            int32_t cy = (int32_t)caret.y;
            int32_t cw = (int32_t)caret.w;
            int32_t ch = (int32_t)caret.h;
            if (!pl->im_cursor_valid || cx != pl->im_cursor_x || cy != pl->im_cursor_y ||
                cw != pl->im_cursor_w || ch != pl->im_cursor_h) {
                pl->im_cursor_x = cx;
                pl->im_cursor_y = cy;
                pl->im_cursor_w = cw;
                pl->im_cursor_h = ch;
                pl->im_cursor_valid = true;
                zwp_text_input_v3_set_cursor_rectangle(pl->text_input, cx, cy, cw, ch);
                zwp_text_input_v3_commit(pl->text_input);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/*  Decoupled Presentation Engine (ADR-0124)                          */
/* ------------------------------------------------------------------ */

typedef struct wp_present_context {
    wp_platform *pl;
    optics_gfx_device *device;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;
    const optics_window_opts *cfg;
    wp_pace_trace *trace;
} wp_present_context;

static void wp_trace_decision(wp_pace_trace *trace, uint64_t token,
                              const optics_window_pace_inputs *in,
                              const optics_window_pace_decision *d, int64_t build_ns) {
    wp_pace_trace_add(
        trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_DECISION,
                                      .now_ns = optics_window_now_ns(),
                                      .pulse_token = token,
                                      .decision = {.action = d->action,
                                                   .request = d->request_pulse,
                                                   .pending = in->pulse_pending,
                                                   .fired = in->pulse_fired,
                                                   .damaged = in->chrome_damaged,
                                                   .forced = in->surface_needs_paint,
                                                   .host_animation = in->host_animating,
                                                   .ui_animation = in->ui_animating,
                                                   .host_skip = in->host_skip_render,
                                                   .host_static = in->host_static,
                                                   .has_content = in->has_host_content,
                                                   .input = in->input_active,
                                                   .caret = in->caret_ticking,
                                                   .pulse_without_buffer = in->pulse_without_buffer,
                                                   .build_ns = build_ns}});
}

static optics_gfx_display_list *wp_record_host(const optics_window_opts *cfg, float scale,
                                               bool trace, int64_t *elapsed_ns) {
    const bool measure = trace && cfg->record;
    const int64_t start = measure ? optics_window_now_ns() : 0;
    optics_gfx_display_list *list = optics_window_record_host_canvas(cfg, scale);
    *elapsed_ns = measure ? optics_window_now_ns() - start : 0;
    return list;
}

static void wp_trace_present(wp_pace_trace *trace, uint64_t token, int64_t start, int64_t acquired,
                             int64_t recorded, int64_t submitted, optics_gfx_result result,
                             int64_t host_record_ns, wp_present_times times) {
    const int64_t now = optics_window_now_ns();
    wp_pace_trace_add(trace, (wp_pace_trace_sample){
                                 .event = WP_PACE_TRACE_PRESENT,
                                 .now_ns = now,
                                 .pulse_token = token,
                                 .present =
                                     {
                                         .acquire_ns = acquired - start,
                                         .record_ns = recorded - acquired,
                                         .submit_ns = submitted - recorded,
                                         .present_ns = now - submitted,
                                         .times = times,
                                         .result = result,
                                         .host_record_ns = host_record_ns,
                                     },
                             });
}

/* Main-thread handling of a retry signalled by the presenter when a present fails
 * (e.g. SURFACE_LOST) so the wl_surface.frame grant that commit carried is not
 * left stranded. Only that exact grant is dropped, and only if no later packet
 * has committed it meanwhile (optics_window_pulse_abort_applies). */
static void wp_presenter_on_present_aborted(wp_platform *pl) {
    pthread_mutex_lock(&pl->surface_mutex);
    const uint64_t aborted = atomic_load_explicit(&pl->pulse_aborted_token, memory_order_acquire);
    const uint64_t committed =
        atomic_load_explicit(&pl->pulse_committed_token, memory_order_acquire);
    if (optics_window_pulse_abort_applies(pl->frame_cb_pending, pl->pulse_token, aborted,
                                          committed))
        wp_cancel_pulse(pl);
    pthread_mutex_unlock(&pl->surface_mutex);
}

static void *wp_presenter_thread_main(void *arg) {
    wp_present_context *ctx = arg;
    wp_platform *pl = ctx->pl;
    wp_pace_trace *trace = ctx->trace;

#if defined(__linux__)
    /* Linux allows 15 bytes plus the terminator. */
    (void)pthread_setname_np(pthread_self(), "optics-present");
    /* Elevate presentation worker to realtime or high priority so display pacing
     * is not starved by background compilation or user-space compute tasks. */
    struct sched_param sp = {.sched_priority = 10};
    if (pthread_setschedparam(pthread_self(), SCHED_RR, &sp) != 0) {
        (void)setpriority(PRIO_PROCESS, 0, -10);
    }
#endif

    optics_window_present_state present_state = {};

    while (atomic_load_explicit(&pl->presenter_running, memory_order_acquire)) {
        /* Publication and shutdown both post. The presenter never needs to
         * sample the event thread's refresh rate or wake on its own. */
        if (sem_wait(&pl->present_sem) != 0) {
            if (errno == EINTR)
                continue;
            atomic_store_explicit(&pl->presenter_error, OPTICS_GFX_ERROR_BACKEND_FAILURE,
                                  memory_order_release);
            wp_wakeup_kick(pl);
            return nullptr;
        }

        if (!atomic_load_explicit(&pl->presenter_running, memory_order_acquire))
            break;

        optics_window_frame_packet *pkt = optics_window_mailbox_claim(&pl->mailbox);
        if (!pkt)
            continue;

        if (pkt->snapshot || pkt->host_list) {
            optics_gfx_surface *target_surface = ctx->surface;
            optics_gfx_canvas *target_canvas = ctx->canvas;

            /* The geometry this packet's buffer is rendered at; it is staged
             * only with this buffer's present (wp_present_frame). */
            const optics_window_surface_geometry want = optics_window_surface_geometry_for(
                pkt->width, pkt->height, pkt->scale, pkt->fractional_viewport);
            const uint32_t target_w = want.buffer_w;
            const uint32_t target_h = want.buffer_h;
            optics_gfx_surface_info sinfo;
            optics_gfx_surface_get_info(target_surface, &sinfo);
            optics_gfx_result r = OPTICS_GFX_OK;
            if (target_w > 0 && target_h > 0 &&
                (sinfo.width != target_w || sinfo.height != target_h)) {
                r = optics_gfx_surface_resize(target_surface, target_w, target_h);
                present_state = (optics_window_present_state){};
            }

            const int64_t pt0 = trace ? optics_window_now_ns() : 0;
            if (trace)
                wp_pace_trace_add(trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE,
                                                                .now_ns = pt0,
                                                                .pulse_token = pkt->pulse_token});
            /* The packet's damage is recorded in the surface's ledger at begin
             * (ADR-0205); the pass scope and the compositor damage both come
             * back out of it, so neither can disagree with what was drawn. */
            optics_window_frame_damage dmg = optics_window_present_damage(&present_state, pkt);
            optics_gfx_frame *frame = nullptr;
            if (r == OPTICS_GFX_OK)
                r = optics_window_frame_begin(target_surface, &dmg, &frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                r = optics_gfx_surface_resize(target_surface, target_w, target_h);
                if (r == OPTICS_GFX_OK) {
                    present_state = (optics_window_present_state){};
                    dmg = optics_window_present_damage(&present_state, pkt);
                    r = optics_window_frame_begin(target_surface, &dmg, &frame);
                }
            }
            const int64_t pt_begin = trace ? optics_window_now_ns() : 0;
            if (trace && r != OPTICS_GFX_OK)
                wp_trace_present(trace, pkt->pulse_token, pt0, pt_begin, pt_begin, pt_begin, r,
                                 pkt->host_record_ns, (wp_present_times){});
            if (r == OPTICS_GFX_OK) {
                optics_gfx_color theme_clear = pkt->clear_color;
                optics_gfx_color *pass_clear = pkt->has_clear ? &theme_clear : nullptr;

                /* The set travels to the pass as a set (ADR-0149): the canvas
                 * scissors each rectangle, so a box would repaint every widget
                 * between two distant bands. */
                const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
                optics_gfx_canvas_pass_desc pass_desc = {
                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                    .frame = frame,
                    .clear_color = pass_clear,
                    .damage = {.rects = scope.rects, .count = scope.count},
                    .clear_extent = scope.full,
                };

                r = optics_gfx_canvas_begin(target_canvas, &pass_desc);
                if (r == OPTICS_GFX_OK) {
                    if (pkt->host_list)
                        r = optics_gfx_canvas_submit_display_list(
                            target_canvas,
                            &(optics_gfx_canvas_submit_display_list_opts){.list = pkt->host_list});
                    if (r == OPTICS_GFX_OK && pkt->snapshot)
                        r = optics_window__ui_snapshot_submit(ctx->cfg->ui, pkt->snapshot,
                                                              target_canvas);
                    const optics_gfx_result end = optics_gfx_canvas_end(target_canvas);
                    if (r == OPTICS_GFX_OK)
                        r = end;
                }
                const int64_t pt_draw = trace ? optics_window_now_ns() : 0;

                optics_window__capture_job capture_job = {};
                if (r == OPTICS_GFX_OK) {
                    optics_window__capture_arm(target_surface, frame, &capture_job);
                    r = optics_gfx_frame_submit(frame);
                }
                if (r == OPTICS_GFX_OK) {
                    const int64_t pt_submit = trace ? optics_window_now_ns() : 0;
                    /* Buffer, its surface geometry, damage and the frame
                     * callback the UI thread armed land in one commit. */
                    wp_present_times times = {};
                    r = wp_present_frame(pl, target_surface, frame, want, trace ? &times : nullptr);
                    if (trace)
                        wp_trace_present(trace, pkt->pulse_token, pt0, pt_begin, pt_draw, pt_submit,
                                         r, pkt->host_record_ns, times);
                    if (r == OPTICS_GFX_OK) {
                        optics_window__capture_write(target_surface, &capture_job);
                    } else if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                        const optics_gfx_result resized =
                            optics_gfx_surface_resize(target_surface, target_w, target_h);
                        if (resized != OPTICS_GFX_OK)
                            r = resized;
                        present_state = (optics_window_present_state){};
                    }
                }
            }
            if (r == OPTICS_GFX_OK) {
                optics_window_present_record(&present_state, pkt);
                if (pkt->pulse_token)
                    atomic_store_explicit(&pl->pulse_committed_token, pkt->pulse_token,
                                          memory_order_release);
            } else if (r == OPTICS_GFX_ERROR_TIMEOUT || r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                if (pkt->pulse_token)
                    atomic_store_explicit(&pl->pulse_aborted_token, pkt->pulse_token,
                                          memory_order_release);
                atomic_store_explicit(&pl->presenter_retry, true, memory_order_release);
                wp_wakeup_kick(pl);
            } else {
                atomic_store_explicit(&pl->presenter_error, r, memory_order_release);
                wp_wakeup_kick(pl);
                return nullptr;
            }
        }
    }
    return nullptr;
}

/* ------------------------------------------------------------------ */
/*  Run                                                                */
/* ------------------------------------------------------------------ */

int optics_window_run_wayland(const optics_window_opts *cfg) {
    /* All resources declared up front and NULL/VK_NULL_HANDLE-initialized so
     * a single `fail:` cleanup block can run on every exit path (error or
     * success) without referencing out-of-scope or indeterminate pointers. */
    optics_gfx_device *device = nullptr;
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const optics_window_ui_host *ui = nullptr; /* set once the UI host started */
    bool ui_started = false;
    bool host_started = false;
    wp_pace_trace *present_trace = nullptr;
    const char *trace_path = nullptr;
    int trace_fd = -1;
    int rc = 1; /* pessimistic; set to 0 only on success */

    wp_platform pl = {
        .running = true,
        .width = cfg->width > 0 ? cfg->width : 960,
        .height = cfg->height > 0 ? cfg->height : 720,
        .scale = 1.0f,
        .pending_scale = 1.0f,
        .host_cursor = OPTICS_WINDOW_CURSOR_DEFAULT,
        .effective_cursor = OPTICS_WINDOW_CURSOR_DEFAULT,
        .a11y_running = false,
        .a11y_fd = -1, /* so the cleanup guards are correct even if
                        * we fail before the bridge is started */
        .wakeup_fd = -1,
        .presentation_clock_id = -1,
        .repeat_fd = -1,
        .repeat_rate = 25,
        .repeat_delay = 250,
    };

    /* Publish `pl` as the active app instance so the context-free
     * optics_window_set_cursor() can reach it. Cleared on the way out (success
     * or fail). */
    g_active_pl = &pl;
    /* Tablet bridge needs the (stack) platform for its host callbacks; the
     * bridge is a writable static (see its initializer) so this store is
     * legal and lands in .data, not .rodata. */
    tablet_host_bridge.user = &pl;

    /* --- Wayland connection + globals ---------------------------- */
    pl.display = wl_display_connect(nullptr);
    if (pl.display)
        optics_window_fd_open_record(wl_display_get_fd(pl.display), "fd_display");
    if (!pl.display) {
        fprintf(stderr, "no Wayland display (is a compositor running?)\n");
        /* Unpublish before the stack frame dies: the globals must never
         * outlive `pl` (an optics_window_set_cursor after a failed start would
         * otherwise read freed stack). Same invariant as the fail path. */
        g_active_pl = nullptr;
        tablet_host_bridge.user = nullptr;
        return 1;
    }

    /* Cross-thread wakeup seam: an eventfd in pump_events' poll set, plus
     * a kick that writes to it. Must exist before the theme watcher starts
     * (its pump thread posts through this seam). Created only after the
     * early return above so that path cannot leak the fd or leave a kick
     * registered against stack memory. */
    pl.wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pl.wakeup_fd >= 0) {
        optics_window_fd_open_record(pl.wakeup_fd, "fd_wakeup");
        optics_window_platform_wakeup_set_kick(wp_wakeup_kick, &pl);
    }

    pl.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!pl.xkb_ctx) {
        fprintf(stderr, "xkb_context_new failed\n");
        goto fail;
    }

    /* Dead-key compose table for the session locale. xkbcommon idiom: the
     * process locale comes from setlocale(LC_CTYPE, ""); XKB_DEFAULT_LOCALE
     * overrides it (test harnesses and tools set it to force a table). No
     * table for the locale → compose stays NULL and dead keys fall through
     * as ordinary keysyms. */
    setlocale(LC_CTYPE, "");
    const char *locale = getenv("XKB_DEFAULT_LOCALE");
    if (!locale || !locale[0])
        locale = setlocale(LC_CTYPE, nullptr);
    if (locale && locale[0]) {
        pl.compose_table =
            xkb_compose_table_new_from_locale(pl.xkb_ctx, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
        if (pl.compose_table)
            pl.compose_state = xkb_compose_state_new(pl.compose_table, XKB_COMPOSE_STATE_NO_FLAGS);
    }

    /* Key-repeat timer: armed per held key from the compositor's
     * repeat_info; pump_events polls it alongside the display fd. */
    pl.repeat_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    optics_window_fd_open_record(pl.repeat_fd, "fd_repeat");

    pl.registry = wl_display_get_registry(pl.display);
    wl_registry_add_listener(pl.registry, &registry_listener, &pl);
    wl_display_roundtrip(pl.display); /* bind globals */
    wl_display_roundtrip(pl.display); /* seat caps -> pointer/keyboard */

    wp_maybe_create_text_input(&pl);

    if (!pl.compositor || !pl.wm_base) {
        fprintf(stderr, "compositor missing wl_compositor / xdg_wm_base\n");
        goto fail;
    }

    /* --- Vulkan instance via gfx (Wayland WSI extensions) ------- */
    const char *inst_exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
    };
    const char *dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    optics_gfx_device_desc ddesc = {
        .type = OPTICS_GFX_TYPE_DEVICE_DESC,
        .log = optics_gfx_console_logger,
        .validation = OPTICS_GFX_VALIDATION_AUTO,
        .required_instance_extensions = inst_exts,
        .required_instance_extension_count = sizeof inst_exts / sizeof *inst_exts,
        .required_device_extensions = dev_exts,
        .required_device_extension_count = sizeof dev_exts / sizeof *dev_exts,
        .frames_in_flight = 2,
    };
    if (optics_gfx_device_create(&ddesc, &device) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_device_create failed\n");
        goto fail;
    }

    /* --- xdg-shell window --------------------------------------- */
    pl.surface = wl_compositor_create_surface(pl.compositor);
    optics_window_process_acquire("wl_surface");
    wl_surface_add_listener(pl.surface, &surface_listener, &pl);
    pl.xdg_surface = xdg_wm_base_get_xdg_surface(pl.wm_base, pl.surface);
    xdg_surface_add_listener(pl.xdg_surface, &xdg_surface_listener, &pl);
    pl.toplevel = xdg_surface_get_toplevel(pl.xdg_surface);
    xdg_toplevel_add_listener(pl.toplevel, &toplevel_listener, &pl);
    xdg_toplevel_set_title(pl.toplevel, cfg->title ? cfg->title : "window");
    xdg_toplevel_set_app_id(pl.toplevel, cfg->app_id ? cfg->app_id : "org.optics.window");

    /* Bind viewport + fractional-scale objects if the compositor exposes both;
     * viewport MUST be created before fractional_scale listener fires so
     * frac_scale_preferred knows fractional presentation is available. */
    if (pl.viewporter) {
        pl.viewport = wp_viewporter_get_viewport(pl.viewporter, pl.surface);
    }
    if (pl.fractional_scale_mgr) {
        pl.fractional_scale_obj = wp_fractional_scale_manager_v1_get_fractional_scale(
            pl.fractional_scale_mgr, pl.surface);
        if (pl.fractional_scale_obj)
            wp_fractional_scale_v1_add_listener(pl.fractional_scale_obj, &fractional_scale_listener,
                                                &pl);
    }

    /* Ask the compositor for a server-side title bar when it can. */
    if (pl.deco_mgr) {
        pl.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(pl.deco_mgr, pl.toplevel);
        zxdg_toplevel_decoration_v1_set_mode(pl.deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    } else {
        fprintf(stderr, "note: compositor offers no server-side decorations "
                        "(no title bar)\n");
    }

    /* Export a window handle for portal dialogs (parent_window). The handle
     * event arrives on the initial roundtrips below. */
    if (pl.foreign_exporter) {
        pl.foreign_exported = zxdg_exporter_v2_export_toplevel(pl.foreign_exporter, pl.surface);
        if (pl.foreign_exported)
            zxdg_exported_v2_add_listener(pl.foreign_exported, &foreign_exported_listener, &pl);
    }

    wl_surface_commit(pl.surface);
    wl_display_roundtrip(pl.display); /* receive + ack initial configure */
    wl_display_roundtrip(pl.display); /* receive .enter(output) for scale */

    /* If no output reported yet (rare), keep the default scale = 1; the
     * frame loop will pick up changes via pl.pending_scale. */
    if (pl.pending_scale > 0.0f) {
        pl.scale = pl.pending_scale;
        wp_emit_scale(pl.scale);
    }

    /* --- Vulkan surface + gfx surface/canvas ------------------- */
    vk_surface = wp_create_vk_surface(device, pl.display, pl.surface);
    if (!vk_surface) {
        fprintf(stderr, "vkCreateWaylandSurfaceKHR failed\n");
        goto fail;
    }

    /* Swapchain is sized in *device* pixels while layout and
     * optics_window_input stay in logical units. No surface geometry is
     * staged here: buffer scale, viewport destination and opaque region are
     * committed with the first buffer that has them (wp_present_frame). */
    const optics_window_surface_geometry init_geometry = wp_current_geometry(&pl);
    optics_gfx_surface_desc sdesc = {
        .type = OPTICS_GFX_TYPE_SURFACE_DESC,
        .vk_surface_khr = vk_surface,
        .width = init_geometry.buffer_w,
        .height = init_geometry.buffer_h,
        /* Non-blocking present (MAILBOX, or IMMEDIATE as fallback — see
         * pick_present_mode in gfx). A FIFO/vsync present blocks the main
         * thread in vkAcquireNextImageKHR until the compositor releases an
         * image, freezing input handling and time-based UI between frames;
         * the frame loop paces itself instead (see below). */
        .vsync = false,
    };
    if (optics_gfx_surface_create(device, &sdesc, &surface) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_surface_create failed\n");
        goto fail;
    }

    if (optics_gfx_canvas_create(
            &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
            &canvas) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_canvas_create failed\n");
        goto fail;
    }

    if (!optics_window__ui_start(cfg->ui,
                                 &(optics_window_ui_start_info){
                                     .device = device,
                                     .scale = pl.scale,
                                     .dark = cfg->dark || optics_window_system_prefers_dark(),
                                     .services = {.clipboard_set_text = wp_clip_set_text,
                                                  .clipboard_request_text = wp_clip_request_text,
                                                  .start_drag = wp_start_drag,
                                                  .user = &pl},
                                 })) {
        fprintf(stderr, "window UI host start failed\n");
        goto fail;
    }
    ui = cfg->ui;
    ui_started = true;

    if (cfg->start && !cfg->start(device, cfg->user)) {
        fprintf(stderr, "window host start callback failed\n");
        goto fail;
    }
    host_started = true;

    const char *trace_env = getenv("OPTICS_TRACE_PACE");
    if (trace_env && strcmp(trace_env, "1") == 0) {
        trace_path = getenv("OPTICS_TRACE_PACE_FILE");
        pl.pace_trace = calloc(1, sizeof *pl.pace_trace);
        if (!cfg->prepare)
            present_trace = calloc(1, sizeof *present_trace);
        trace_fd = wp_pace_trace_connect(getenv("OPTICS_TRACE_PACE_FD"), pl.presentation_clock_id);
        if (pl.pace_trace) {
            pl.pace_trace->stream_fd_plus_one = trace_fd + 1;
            pl.pace_trace->stream_name = "main";
        }
        if (present_trace) {
            present_trace->stream_fd_plus_one = trace_fd + 1;
            present_trace->stream_name = "presenter";
        }
    }
    wp_present_context pctx = {
        .pl = &pl,
        .device = device,
        .surface = surface,
        .canvas = canvas,
        .cfg = cfg,
        .trace = present_trace,
    };

    /* Decoupled Presentation Engine (ADR-0124): launch the dedicated
     * presentation worker thread for every host that does not need a
     * main-thread prepare pass. Recorded host content travels through the
     * mailbox as an immutable display list. */
    if (!cfg->prepare) {
        optics_window_mailbox_init(&pl.mailbox, cfg->ui);
        if (pthread_mutex_init(&pl.surface_mutex, nullptr) == 0) {
            pl.has_surface_mutex = true;
            atomic_init(&pl.presenter_running, true);
            atomic_init(&pl.presenter_retry, false);
            atomic_init(&pl.presenter_error, OPTICS_GFX_OK);
            atomic_init(&pl.pulse_committed_token, 0);
            atomic_init(&pl.pulse_aborted_token, 0);
            if (sem_init(&pl.present_sem, 0, 0) == 0) {
                if (pthread_create(&pl.present_thread, nullptr, wp_presenter_thread_main, &pctx) ==
                    0)
                    pl.has_presenter_thread = true;
                else
                    sem_destroy(&pl.present_sem);
            }
            if (!pl.has_presenter_thread) {
                pthread_mutex_destroy(&pl.surface_mutex);
                pl.has_surface_mutex = false;
                optics_window_mailbox_destroy(&pl.mailbox);
            }
        } else {
            optics_window_mailbox_destroy(&pl.mailbox);
        }
    }

    /* --- Frame loop --------------------------------------------------
     * Presentation is paced by the display, not by this loop (ADR-0122).
     *
     * The surface still presents non-blocking (Mailbox, see optics_gfx_surface_desc
     * above) so that acquiring an image can never freeze input handling — but
     * the loop no longer *times* anything itself. It subscribes to the
     * compositor's frame grant (wl_surface.frame, armed in wp_request_pulse
     * before each commit) and draws when that grant arrives. The display's
     * refresh is the cadence: 120/144 Hz panels are followed rather than
     * clamped to an assumed 60 Hz, and the client clock can no longer beat
     * against the compositor's latch (the old micro-stutter).
     *
     * optics_window_pacer (display_pacer.h) is the single authority for the cadence and
     * owns the whole decision: paint, skip, or quiesce — plus the poll budget.
     * Two properties are structural, not incidental:
     *
     *   - A zero-render skip (optics_window_request_frame_skip_render) advances the
     *     cadence exactly like a paint. The pulse train, not an arithmetic
     *     deadline derived from the last *paint*, is the schedule, so the
     *     deadline can never land in the past and spin a core.
     *   - Animations are evaluated against the compositor's pulse timestamp
     *     (`sim_ns`), not against the wall clock when the frame was built.
     *
     * A ui-only host reaches full quiescence (no pending frame at all, the
     * loop blocking in poll()); a host with cfg->record keeps at least the low
     * idle tick so its cfg->build can observe state it owns. */
    optics_window_pacer pacer;
    optics_window_pacer_init(&pacer);

    int frame_no = 0;
    /* Hosts with a canvas callback own opaque content: only they can say
     * whether it moved, so they never reach full quiescence (the pacer keeps
     * at least the low idle tick running cfg->build). Constant for the run. */
    const bool has_host_content = (cfg->prepare != nullptr || cfg->record != nullptr);
    /* Sticky until a frame containing the latest ui build is actually
     * presented. Layout/draw hashes compare consecutive builds; without this
     * host-side latch an acquire timeout could let the next identical build
     * look clean and permanently skip content that never reached screen. */
    bool surface_needs_paint = true;
    bool has_presented_clear = false;
    optics_gfx_color last_presented_clear = {};
    /* No frame pending: block in poll() until something external happens.
     * Seeded false so the first iteration always runs the build. */
    bool quiesced = false;
    /* Poll budget for the next iteration (ns). 0 = "no deadline, use the cap".
     * optics_window_pacer_tick guarantees this is `>= 1` whenever it is not quiescing,
     * which is what makes a 0 ms poll — and the 100% CPU spin it caused —
     * unreachable. */
    long long wait_ns = 0;
    long long last_sim_ns = 0;
    double prev_cx = pl.acc.cx, prev_cy = pl.acc.cy;

    pl.ui = ui;

    /* Live colour-scheme watching: only when not forcing dark. The watcher
     * pumps the portal on its own thread and posts through the wakeup seam;
     * the callback runs on this thread (via optics_window_platform_wakeup_drain in
     * pump_events) and updates the ui theme in place — the next frame
     * renders with the new palette. -1 means the feature is unavailable
     * (no libsystemd at build time, or portal unreachable) — silently
     * degrade to the startup-only query. The backend uses its reserved
     * internal slot (theme_watch_internal.h), never the host's public
     * optics_window_color_scheme_watch registration. */
    pl.theme_watching = false;
    pl.a11y_prefs_watching = false;
    pl.a11y_fd = -1;
    if (!cfg->dark)
        pl.theme_watching =
            (optics_window_theme__watch_backend(wp_on_color_scheme_changed, &pl) == 0);

    /* Accessibility preferences (ADR-0075): apply the OS's
     * reduced-motion / high-contrast / text-scale preferences to ui at
     * startup, then watch for live changes through the same shared portal
     * pump as the theme (backend slot, a11y_prefs_internal.h). Applied
     * unconditionally — accessibility is not opt-in. */
    {
        optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
        optics_window__ui_set_a11y_prefs(ui, &prefs);
    }
    pl.a11y_prefs_watching = (optics_window_a11y_prefs__watch_backend(wp_on_a11y_prefs, &pl) == 0);

    /* Accessibility bridge: connect to the host a11y subsystem. Fail-soft:
     * if the bridge is unavailable we silently skip — the app still runs.
     * The bus fd (Linux) joins the pump_events poll set (internal integration
     * point, src/a11y_internal.h), so method calls are answered on this thread. */
    pl.a11y_running = (optics_window_a11y_init() == 0);
    if (pl.a11y_running)
        pl.a11y_fd = optics_window_a11y__fd();

    const bool trace_pace = pl.pace_trace != nullptr;
    uint32_t coalesced_motions = 0;
    bool pulse_from_paint = false;

    while (pl.running) {
        /* --- 1. Sleep until the display grants a frame, or something -----
         * external needs us (input, a wakeup-seam callback, an a11y event).
         * The budget comes straight from the pacer; it is never re-derived
         * here from render timestamps, and never 0 while a frame is pending.
         * The cap keeps the sd-bus fd's poll mask fresh while we wait on a
         * pulse that arrives on the display fd anyway. */
        /* Quiescent polling refreshes the sd-bus mask. Host timers and the
         * outstanding grant have independent deadlines. A host timer or an
         * interrupted poll cannot expire a grant early. */
        int64_t budget_ns = quiesced ? pacer.poll_cap_ns : wait_ns;
        if (pl.frame_cb_deadline_ns > 0 || pl.wake_deadline_ns > 0) {
            const int64_t poll_start = optics_window_now_ns();
            budget_ns = optics_window_wake_clamp(pl.frame_cb_deadline_ns, poll_start, budget_ns);
            budget_ns = optics_window_wake_clamp(pl.wake_deadline_ns, poll_start, budget_ns);
        }
        const int timeout_ms = (int)optics_window_wake_ns_to_ms_ceil(budget_ns);
        bool woke_on_event = pump_events(&pl, timeout_ms);
        if (wl_display_get_error(pl.display) != 0 ||
            (pl.has_presenter_thread &&
             atomic_load_explicit(&pl.presenter_error, memory_order_acquire) != OPTICS_GFX_OK))
            goto fail;
        if (!pl.running)
            break;
        if (pl.has_presenter_thread &&
            atomic_exchange_explicit(&pl.presenter_retry, false, memory_order_acquire)) {
            wp_presenter_on_present_aborted(&pl);
            surface_needs_paint = true;
            quiesced = false;
            if (!pl.frame_cb_pending)
                pulse_from_paint = false;
        }
        /* --- 2. Classify what woke us ---------------------------------- */
        bool pulse_fired = pl.frame_cb_fired;
        long long pulse_time = pl.frame_cb_time_ns;
        pl.frame_cb_fired = false;
        if (pulse_fired)
            pulse_from_paint = false;

        long long now = optics_window_now_ns();
        const bool host_wake_due = optics_window_wake_take_due(&pl.wake_deadline_ns, now);

        /* An unacknowledged request can survive early wakes. Cancel only
         * when this request's own watchdog expires. */
        if (optics_window_wake_take_due(&pl.frame_cb_deadline_ns, now)) {
            if (trace_pace)
                wp_pace_trace_add(pl.pace_trace, (wp_pace_trace_sample){
                                                     .event = WP_PACE_TRACE_TIMEOUT,
                                                     .now_ns = now,
                                                     .pulse_token = pl.pulse_token,
                                                     .timeout_ms = WP_FRAME_CALLBACK_TIMEOUT_MS,
                                                 });
            wp_cancel_pulse(&pl);
            pulse_from_paint = false;
        }

        /* Coalesce continuous pointer motion (including during drags) while a
         * compositor pulse is already in flight: keep the latest coordinates in
         * pl.acc and wait for the vsync pulse instead of burning 500-1000 Hz
         * mid-frame UI rebuilds that the pacer would immediately skip. */
        const bool geometry_changed =
            pl.resized || (pl.pending_scale > 0.0f && pl.pending_scale != pl.scale);
        if (optics_window_pace_coalesce_motion(pl.frame_cb_pending, pulse_fired, woke_on_event,
                                               acc_has_discrete_input(&pl), geometry_changed,
                                               host_wake_due, pl.animation_frame_requested)) {
            if (trace_pace)
                coalesced_motions++;
            continue;
        }

        bool input_active = acc_has_user_input(&pl, &prev_cx, &prev_cy);

        /* --- 3. Anything to do this iteration? -------------------------
         * Fully quiesced with no wake reason: no build, no GPU, straight back
         * to poll(). A non-input event (theme change, a11y, configure/scale)
         * or a due host deadline runs one build so ui/host see the new state. */
        if (quiesced && !input_active && !pulse_fired && !woke_on_event && !host_wake_due &&
            !pl.animation_frame_requested) {
            optics_window_pace_inputs idle_in = {
                .now_ns = now,
                .refresh_ns = pl.refresh_ns,
                .have_pulse_source = true,
                .time_source = OPTICS_WINDOW_TIME_COMPOSITOR,
                .has_host_content = has_host_content,
                .pulse_pending = pl.frame_cb_pending,
                .pulse_without_buffer = pl.frame_cb_pending && !pulse_from_paint,
            };
            optics_window_pace_decision idle_d = optics_window_pacer_tick(&pacer, &idle_in);
            if (trace_pace)
                wp_trace_decision(pl.pace_trace, pl.pulse_token, &idle_in, &idle_d, 0);
            quiesced = idle_d.action == OPTICS_WINDOW_PACE_QUIESCE;
            wait_ns = idle_d.wait_timeout_ns;
            if (quiesced)
                wp_cancel_pulse(&pl);
            continue;
        }

        /* --- 4. Sample the host's per-frame declarations --------------- */
        bool host_animating = pl.animation_frame_requested;
        pl.animation_frame_requested = false;

        /* Scale change (e.g. surface dragged to a HiDPI output): apply
         * the new buffer scale, resize the swapchain in device pixels,
         * and tell ui so its replay transform matches. The first frame
         * after a resize/scale must always paint (the swapchain contents
         * were discarded), so remember it for the skip decision below. */
        bool resized_this_frame = false;
        /* Only the loop's own state changes here. The surface's buffer scale,
         * viewport destination and opaque region are NOT touched: they are
         * double-buffered state the next commit applies to whatever buffer it
         * carries, and the buffer on screen (or in flight on the presenter)
         * was rendered at the old size and scale. Staging early showed that
         * buffer stretched for a frame and, with an integer scale it is not a
         * multiple of, is a fatal wl_surface `invalid_size` error. The new
         * geometry travels with the first frame rendered for it. */
        if (pl.pending_scale > 0.0f && pl.pending_scale != pl.scale) {
            pl.scale = pl.pending_scale;
            wp_emit_scale(pl.scale);
            optics_window__ui_set_scale(ui, pl.scale);
            pl.resized = true;
        }
        if (pl.resized) {
            /* In decoupled presenter mode (ADR-0124), swapchain recreation belongs
             * strictly to the presentation worker thread (INV-THREAD-03). In single-thread
             * fallback, resize synchronously on the main thread. */
            if (!pl.has_presenter_thread) {
                const optics_window_surface_geometry g = wp_current_geometry(&pl);
                if (optics_gfx_surface_resize(surface, g.buffer_w, g.buffer_h) != OPTICS_GFX_OK)
                    goto fail;
            }
            pl.resized = false;
            resized_this_frame = true;
        }

        /* --- 5. Simulation clock (INV-PACE-04) -------------------------
         * Time-based UI advances on the compositor's pulse timestamp when a
         * grant was delivered, not on the wall clock at build time. That is
         * what makes an eased value land where the display will actually show
         * it, instead of one frame early or late depending on how long the
         * build happened to take. */
        long long sim_ns = pulse_fired ? pulse_time : now;
        if (sim_ns <= 0)
            sim_ns = now;
        /* Fallback step for the first frame and for a pulse that did not
         * advance: one display period, so an animation started at startup is
         * not implicitly assumed to run at 60 Hz on a 120 Hz panel
         * (INV-PACE-02). */
        float dt = (float)((double)(pl.refresh_ns > 0 ? pl.refresh_ns
                                                      : OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS) *
                           1e-9);
        if (last_sim_ns > 0 && sim_ns > last_sim_ns) {
            dt = (float)((double)(sim_ns - last_sim_ns) * 1e-9);
            /* A long stall (window hidden, compositor pause) must not fast
             * -forward an animation in one jump; clamp like the old loop. */
            if (dt > 0.25f)
                dt = 0.25f;
        }
        last_sim_ns = sim_ns;

        optics_window_input in;

        drain_input(&pl, &in, dt);
        if (cfg->log_raw)
            log_raw(&in);

        const int64_t build_t0 = trace_pace ? optics_window_now_ns() : 0;
        optics_window__ui_frame(ui, &in, &pl.ui_frame);
        const int64_t build_ns = trace_pace ? (optics_window_now_ns() - build_t0) : 0;

        /* Push the live semantic tree to the accessibility bridge only when the
         * UI tree actually changed (ADR-0103). No-op when inactive. */
        if (pl.a11y_running && ui && (pl.ui_frame.damaged || resized_this_frame))
            (void)optics_window_a11y_update(ui);

        /* Cursor: an explicit host optics_window_set_cursor pins the cursor; while
         * it is DEFAULT, follow the semantic hint of the ui widget under
         * the pointer (I-beam over text fields, hand over clickable
         * elements, …) — same policy as the Win32/Cocoa backends. */
        if (cursor_follow_hint(&pl))
            cursor_apply(&pl);

        /* IM: per-widget enable/disable, surrounding-text reports, and the
         * IME candidate-window rectangle (owns every text-input-v3 request;
         * see im_frame_update). */
        im_frame_update(&pl);

        /* --- 6. Pace ---------------------------------------------------
         * The pacer decides paint / skip / quiesce and the next budget. The
         * paint/skip precedence is unchanged from the previous loop; only the
         * schedule moved into the pacer. Note that optics_window_request_frame_skip_render
         * is the more specific promise and outranks a stale animation request,
         * while chrome damage, a resize, and the not-yet-presented latch still
         * force a real paint because they change what is on screen. */
        bool chrome_damaged = pl.ui_frame.damaged;
        bool surface_forced = resized_this_frame || surface_needs_paint;
        /* A caret asks for a frame only when its phase flipped, and ui is
         * the single authority for that comparison (ADR-0151): it is the only
         * component that knows which phase reached the display. The host
         * never models a blink. */
        const bool caret_ticking = pl.ui_frame.caret_ticking;

        /* Include any request_animation_frame() raised inside build() so the
         * pacer never quiesces on the very frame the host asked to stay active. */
        if (pl.animation_frame_requested) {
            host_animating = true;
            pl.animation_frame_requested = false;
        }

        optics_window_pace_inputs pace_in = {
            .now_ns = now,
            .pulse_time_ns = pulse_time,
            .refresh_ns = pl.refresh_ns,
            .pulse_fired = pulse_fired,
            .pulse_pending = pl.frame_cb_pending,
            .pulse_without_buffer = pl.frame_cb_pending && !pulse_from_paint,
            .have_pulse_source = true,
            .time_source = OPTICS_WINDOW_TIME_COMPOSITOR,
            .input_active = input_active,
            .host_animating = host_animating,
            .host_skip_render = pl.frame_skip_render,
            .host_static = pl.record_static,
            .has_host_content = has_host_content,
            .chrome_damaged = chrome_damaged,
            .caret_ticking = caret_ticking,
            .surface_needs_paint = surface_forced,
            .ui_animating = pl.ui_frame.animating,
        };
        /* The declarations are consumed here and must be re-issued every
         * frame, so a stale flag can never skip a frame the host wanted
         * painted. */
        pl.frame_skip_render = false;
        pl.record_static = false;

        optics_window_pace_decision d = optics_window_pacer_tick(&pacer, &pace_in);
        if (trace_pace)
            wp_trace_decision(pl.pace_trace, pl.pulse_token, &pace_in, &d, build_ns);
        quiesced = d.action == OPTICS_WINDOW_PACE_QUIESCE;
        wait_ns = d.wait_timeout_ns;

        /* --- 7. Act ---------------------------------------------------- */
        if (d.action == OPTICS_WINDOW_PACE_PAINT) {
            if (trace_pace) {
                wp_pace_trace_add(pl.pace_trace, (wp_pace_trace_sample){
                                                     .event = WP_PACE_TRACE_PAINT,
                                                     .now_ns = optics_window_now_ns(),
                                                     .pulse_token = pl.pulse_token,
                                                     .paint =
                                                         {
                                                             .build_ns = build_ns,
                                                             .refresh_ns = pl.refresh_ns,
                                                             .coalesced = coalesced_motions,
                                                             .callback = pulse_fired,
                                                         },
                                                 });
                coalesced_motions = 0;
            }
            surface_needs_paint = true;

            if (pl.has_presenter_thread) {
                /* Decoupled Presentation Engine (ADR-0124 & ADR-0127): hand off immutable snapshot
                 * and optional host recorded display list to dedicated presentation worker thread.
                 */
                int64_t host_record_ns;
                optics_gfx_display_list *host_list =
                    wp_record_host(cfg, pl.scale, trace_pace, &host_record_ns);

                optics_window_ui_snapshot *snapshot = nullptr;
                if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK ||
                    host_list != nullptr) {
                    optics_window_frame_packet *pkt = optics_window_mailbox_acquire(&pl.mailbox);
                    if (pkt) {
                        pkt->snapshot = snapshot;
                        pkt->host_list = host_list;
                        pkt->host_record_ns = host_record_ns;
                        /* Resolve the frame's damage set on the UI thread: the
                         * presentation thread must not re-query ui, and the set
                         * has to travel with the snapshot it describes. Hosts
                         * with opaque canvas content cannot be localised by
                         * ui's damage set alone. */
                        pkt->force_paint = surface_forced || has_host_content;
                        pkt->damage_count =
                            pkt->force_paint
                                ? 0
                                : optics_window__ui_damage_rects(
                                      ui, pkt->damage, OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);
                        pkt->has_clear = !cfg->no_clear;
                        pkt->clear_color = pl.ui_frame.clear_color;
                        pkt->scale = pl.scale;
                        pkt->width = pl.width;
                        pkt->height = pl.height;
                        pkt->fractional_viewport = wp_fractional_viewport(&pl);
                        /* Arm the next frame callback on the UI thread BEFORE
                         * waking the presenter so wl_callback_add_listener
                         * stays strictly on the event-loop thread, and DO NOT
                         * call wl_surface_commit here: the presenter's
                         * optics_gfx_frame_present commits buffer + damage +
                         * frame callback atomically in one compositor commit. */
                        pthread_mutex_lock(&pl.surface_mutex);
                        if (d.request_pulse)
                            wp_arm_paint_pulse(&pl, &pulse_from_paint);
                        /* The commit of this packet delivers whichever grant is
                         * outstanding, including one an earlier, coalesced or
                         * failed packet requested. */
                        pkt->pulse_token = pl.frame_cb_pending ? pl.pulse_token : 0;
                        pthread_mutex_unlock(&pl.surface_mutex);
                        optics_window_mailbox_publish(&pl.mailbox, pkt);
                        sem_post(&pl.present_sem);
                        /* Without a UI layer there is nothing to activate: the
                         * published host content is the whole frame. */
                        if (!ui ||
                            optics_window__ui_snapshot_activate(ui, snapshot) == OPTICS_GFX_OK) {
                            surface_needs_paint = false;
                        }
                        if (++frame_no == 1) {
                            const optics_window_surface_geometry g = wp_current_geometry(&pl);
                            fprintf(
                                stderr,
                                "first frame presented: %dx%d logical, %ux%u device (scale=%.2f)\n",
                                pl.width, pl.height, g.buffer_w, g.buffer_h, pl.scale);
                        }
                    }
                    optics_window__ui_snapshot_release(ui, snapshot);
                    if (host_list) {
                        optics_gfx_display_list_release(host_list);
                    }
                }

                continue;
            }

            /* Unified Single Surface Pass: all content (custom canvas & UI) rendered
             * atomically */

            /* Single Surface Pass (for pure UI applications or fallback) */
            optics_gfx_surface_info info;
            optics_gfx_surface_get_info(surface, &info);

            /* Clear to the current theme's body background so empty areas
             * (e.g. short content in a tall window) don't show a hard-coded
             * dark color in light mode. */
            optics_gfx_color clear = pl.ui_frame.clear_color;
            optics_gfx_color *pass_clear = cfg->no_clear ? nullptr : &clear;

            /* Damage for this frame, recorded in the surface's ledger at begin
             * (ADR-0205). A host with opaque canvas content (or a forced
             * repaint) records the full extent, because its own content is not
             * something ui can localise. */
            optics_window_frame_damage dmg = {.full = true};
            const bool clear_changed =
                !cfg->no_clear && (!has_presented_clear || clear != last_presented_clear);
            if (!surface_forced && !has_host_content && !clear_changed)
                dmg = optics_window_frame_ui_damage(ui, pl.scale, (int32_t)info.width,
                                                    (int32_t)info.height, /*force_full=*/false);

            const int64_t pt0 = trace_pace ? optics_window_now_ns() : 0;
            if (trace_pace)
                wp_pace_trace_add(pl.pace_trace,
                                  (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE,
                                                         .now_ns = pt0,
                                                         .pulse_token = pl.pulse_token});
            optics_gfx_frame *frame = nullptr;
            optics_gfx_result r = optics_window_frame_begin(surface, &dmg, &frame);
            if (trace_pace && r != OPTICS_GFX_OK) {
                const int64_t finished = optics_window_now_ns();
                wp_trace_present(pl.pace_trace, pl.pulse_token, pt0, finished, finished, finished,
                                 r, 0, (wp_present_times){});
            }
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                const optics_window_surface_geometry g = wp_current_geometry(&pl);
                if (optics_gfx_surface_resize(surface, g.buffer_w, g.buffer_h) != OPTICS_GFX_OK)
                    goto fail;
                continue;
            }
            if (r == OPTICS_GFX_ERROR_INVALID_STATE && (info.width == 0 || info.height == 0))
                continue;
            /* Acquire timeout (display asleep or surface occluded): not an
             * error — no swapchain image was consumed, so skip this frame and
             * retry on the next deadline instead of exiting the loop. */
            if (r == OPTICS_GFX_ERROR_TIMEOUT)
                continue;
            if (r != OPTICS_GFX_OK)
                goto fail;

            const int64_t pt_begin = trace_pace ? optics_window_now_ns() : 0;
            if (cfg->prepare)
                cfg->prepare(frame, canvas, device, pl.scale, cfg->user);

            /* Recorded host content draws *under* ui's chrome: the display list
             * is submitted before snapshot publication so the host's document
             * surface lands first and ui's widget layer composites on top. */
            bool drew = false;
            optics_window_ui_snapshot *snapshot = nullptr;
            int64_t host_record_ns;
            optics_gfx_display_list *host_list =
                wp_record_host(cfg, pl.scale, trace_pace, &host_record_ns);

            /* The set travels to the pass as a set (ADR-0149). */
            const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
            optics_gfx_canvas_pass_desc pass_desc = {
                .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                .frame = frame,
                .clear_color = pass_clear,
                .damage = {.rects = scope.rects, .count = scope.count},
                .clear_extent = scope.full,
            };

            if (optics_gfx_canvas_begin(canvas, &pass_desc) == OPTICS_GFX_OK) {
                if (host_list) {
                    drew = optics_gfx_canvas_submit_display_list(
                               canvas, &(optics_gfx_canvas_submit_display_list_opts){
                                           .list = host_list}) == OPTICS_GFX_OK;
                }
                if (!ui) {
                    /* Canvas-only host: the cleared pass plus whatever the host
                     * recorded is the frame. */
                    drew = true;
                } else if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK) {
                    drew = (optics_window__ui_snapshot_submit(ui, snapshot, canvas) ==
                            OPTICS_GFX_OK) ||
                           drew;
                }
                if (optics_gfx_canvas_end(canvas) != OPTICS_GFX_OK)
                    drew = false;
            }
            optics_gfx_display_list_release(host_list);

            if (!drew) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            }
            optics_window__capture_job capture_job = {};
            optics_window__capture_arm(surface, frame, &capture_job);
            const int64_t pt_draw = trace_pace ? optics_window_now_ns() : 0;
            if (optics_gfx_frame_submit(frame) != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            }
            /* Arm the grant before the commit it is meant to pace: the
             * compositor only answers wl_surface.frame once the surface has
             * been committed, and gfx commits inside optics_gfx_frame_present.
             * By this point every abort path above is behind us, so a
             * subscription can never be stranded without its commit. */
            if (d.request_pulse)
                wp_arm_paint_pulse(&pl, &pulse_from_paint);
            /* Buffer, its surface geometry, and the damage the WSI derives
             * from the frame's ledger land in one commit. */
            const optics_window_surface_geometry frame_geometry = wp_current_geometry(&pl);
            const int64_t pt_submit = trace_pace ? optics_window_now_ns() : 0;
            wp_present_times times = {};
            r = wp_present_frame(&pl, surface, frame, frame_geometry,
                                 trace_pace ? &times : nullptr);
            if (trace_pace)
                wp_trace_present(pl.pace_trace, pl.frame_cb_pending ? pl.pulse_token : 0, pt0,
                                 pt_begin, pt_draw, pt_submit, r, host_record_ns, times);
            if (r == OPTICS_GFX_OK)
                optics_window__capture_write(surface, &capture_job);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                /* No commit reached the compositor, so the grant armed above
                 * will never be answered: drop it or the loop would wait for
                 * a pulse forever. */
                wp_cancel_pulse(&pl);
                const optics_gfx_result resized = optics_gfx_surface_resize(
                    surface, frame_geometry.buffer_w, frame_geometry.buffer_h);
                if (resized != OPTICS_GFX_OK) {
                    optics_window__ui_snapshot_release(ui, snapshot);
                    goto fail;
                }
                has_presented_clear = false;
            } else if (r != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            } else if (drew) {
                if (ui && optics_window__ui_snapshot_activate(ui, snapshot) != OPTICS_GFX_OK) {
                    optics_window__ui_snapshot_release(ui, snapshot);
                    goto fail;
                }
                surface_needs_paint = false;
                if (!cfg->no_clear) {
                    last_presented_clear = clear;
                    has_presented_clear = true;
                } else {
                    has_presented_clear = false;
                }
            }
            optics_window__ui_snapshot_release(ui, snapshot);

            if (++frame_no == 1) {
                /* Re-read: begin may have recreated the swapchain. */
                optics_gfx_surface_get_info(surface, &info);
                fprintf(stderr, "first frame presented: %dx%d logical, %ux%u device (scale=%.2f)\n",
                        pl.width, pl.height, info.width, info.height, pl.scale);
            }
        } else if (d.request_pulse && !pl.frame_cb_pending) {
            /* Render-less cycle that must nevertheless keep the display
             * cadence alive (zero-render skip / static host): arm the next
             * grant and commit so the compositor answers it. The commit
             * carries no new buffer — the previously presented frame stays on
             * screen — but it is what keeps the pulse train running, which is
             * precisely what "keep the cadence, skip the GPU" means. No
             * swapchain image is acquired and no pixels are touched. */
            if (pl.has_surface_mutex)
                pthread_mutex_lock(&pl.surface_mutex);
            wp_request_pulse(&pl);
            pulse_from_paint = false;
            wp_commit_without_buffer(&pl);
            wl_display_flush(pl.display);
            if (pl.has_surface_mutex)
                pthread_mutex_unlock(&pl.surface_mutex);
        }
        if (d.action != OPTICS_WINDOW_PACE_PAINT)
            coalesced_motions = 0;

        /* Fully quiescent now: release the pulse subscription and let the
         * next iteration block in poll() until real input wakes it. The text
         * engine's high-water scratch from an earlier one-off huge paste can
         * also go home (ADR-0072 item 5) — cheap and null-safe; the next
         * shape reallocates what it needs. */
        if (quiesced) {
            wp_cancel_pulse(&pl);
            pulse_from_paint = false;
            optics_window__ui_quiesce(ui);
        }
    }

    rc = 0; /* success — fall through to the unified cleanup below */

    /* --- Cleanup (shared by the success path and every `goto fail`) --- */
fail:
    /* Finish using the host and wakeup fd before their owners tear down. */
    if (pl.has_presenter_thread) {
        atomic_store_explicit(&pl.presenter_running, false, memory_order_release);
        sem_post(&pl.present_sem);
        pthread_join(pl.present_thread, nullptr);
        if (atomic_load_explicit(&pl.presenter_error, memory_order_acquire) != OPTICS_GFX_OK)
            rc = 1;
        sem_destroy(&pl.present_sem);
        optics_window_mailbox_destroy(&pl.mailbox);
        pl.has_presenter_thread = false;
    }
    if (pl.has_surface_mutex) {
        pthread_mutex_destroy(&pl.surface_mutex);
        pl.has_surface_mutex = false;
    }

    /* Let the host release every resource created from window's borrowed
     * device before that device, the ui context, or the canvas disappears.
     * Keep the active platform published during the callback so thread-affine
     * window helpers remain valid through the host's teardown. */
    if (host_started && cfg->stop)
        cfg->stop(device, cfg->user);
    if (ui_started)
        optics_window__ui_stop(cfg->ui);

    /* Stop publishing this wp_platform to optics_window_set_cursor() — any host
     * call after this returns is a no-op rather than a use-after-free.
     * The tablet bridge borrows `pl` too; clearing both here (instead
     * of relying on the success path alone) keeps the stack address
     * from escaping every return path. */
    g_active_pl = nullptr;
    tablet_host_bridge.user = nullptr;

    /* GPU side first: let in-flight work finish before tearing down objects.
     * gfx/ui calls are guarded so an early failure (before a resource
     * existed) doesn't dereference NULL. */
    if (device)
        optics_gfx_device_wait_idle(device);
    if (ui_started)
        optics_window__ui_destroy(cfg->ui);
    pl.ui = nullptr; /* after this, queued main-thread callbacks must not touch ui */
    if (pl.theme_watching)
        optics_window_theme__unwatch_backend();
    if (pl.a11y_prefs_watching)
        optics_window_a11y_prefs__unwatch_backend();
    if (pl.a11y_running) {
        optics_window_a11y_shutdown();
        pl.a11y_running = false;
        pl.a11y_fd = -1;
    }
    /* Wakeup seam teardown: unregister the kick FIRST so a detached
     * subsystem thread (async paste, theme watcher) posting late fails
     * cleanly instead of queueing a job nothing would drain; then drain
     * whatever was legitimately queued (deliveries see pl.ui == NULL and
     * no-op), and close the eventfd. */
    if (pl.wakeup_fd >= 0) {
        optics_window_platform_wakeup_set_kick(nullptr, nullptr);
        optics_window_platform_wakeup_drain();
        optics_window_fd_close_record(pl.wakeup_fd, "fd_wakeup");
        pl.wakeup_fd = -1;
    }
    /* Key-repeat timer: disarmed by the loop exit already (no key events
     * arrive anymore); just close the fd. */
    if (pl.repeat_fd >= 0) {
        optics_window_fd_close_record(pl.repeat_fd, "fd_repeat");
        pl.repeat_fd = -1;
    }
    if (canvas)
        optics_gfx_canvas_release(canvas);
    if (surface)
        optics_gfx_surface_release(surface);
    if (vk_surface)
        wp_destroy_vk_surface(device, vk_surface);
    if (device)
        optics_gfx_device_release(device);

    /* Cursor: cursor-shape-v1 devices + manager. */
    tablet_cursor_release(&pl);
    optics_window_wayland__tablet_reset();
    if (pl.cursor_shape_device)
        wp_cursor_shape_device_v1_destroy(pl.cursor_shape_device);
    if (pl.cursor_shape_mgr)
        wp_cursor_shape_manager_v1_destroy(pl.cursor_shape_mgr);

    /* Clipboard buffers we own (wp_clip_set_text mallocs copy_buf; the data
     * offer / source are normally released by the compositor, but free the
     * heap buffer and any still-live offer so teardown doesn't leak). A
     * drop read still in flight owns its offer via dnd_job_offer (the
     * helper thread only reads the pipe fd; finishing here is safe — the
     * late delivery will find the slot NULL and skip the offer). */
    free(pl.copy_buf);
    free(pl.im_surr);
    if (pl.dnd_job_offer) {
        wl_data_offer_finish(pl.dnd_job_offer);
        wl_data_offer_destroy(pl.dnd_job_offer);
        pl.dnd_job_offer = nullptr;
    }
    if (pl.copy_source)
        wl_data_source_destroy(pl.copy_source);
    if (pl.drag_source)
        wl_data_source_destroy(pl.drag_source);
    free(pl.drag_text_buf);
    if (pl.selection_offer)
        wl_data_offer_destroy(pl.selection_offer);
    if (pl.dnd_offer && pl.dnd_offer != pl.selection_offer)
        wl_data_offer_destroy(pl.dnd_offer);
    if (pl.pending_offer_mimes.offer && pl.pending_offer_mimes.offer != pl.selection_offer &&
        pl.pending_offer_mimes.offer != pl.dnd_offer)
        wl_data_offer_destroy(pl.pending_offer_mimes.offer);

    /* Primary selection: our source (if still live), the current offer,
     * any unbound pending offer, the per-seat device, and the manager. */
    if (pl.primsel_source)
        zwp_primary_selection_source_v1_destroy(pl.primsel_source);
    if (pl.primsel_offer)
        zwp_primary_selection_offer_v1_destroy(pl.primsel_offer);
    if (pl.primsel_pending_mimes.offer)
        zwp_primary_selection_offer_v1_destroy(
            (struct zwp_primary_selection_offer_v1 *)pl.primsel_pending_mimes.offer);
    if (pl.primsel_device)
        zwp_primary_selection_device_v1_destroy(pl.primsel_device);
    if (pl.primsel_mgr)
        zwp_primary_selection_device_manager_v1_destroy(pl.primsel_mgr);

    if (pl.foreign_exported)
        zxdg_exported_v2_destroy(pl.foreign_exported);
    if (pl.foreign_exporter)
        zxdg_exporter_v2_destroy(pl.foreign_exporter);
    if (pl.activation)
        xdg_activation_v1_destroy(pl.activation);

    if (pl.deco)
        zxdg_toplevel_decoration_v1_destroy(pl.deco);
    if (pl.toplevel)
        xdg_toplevel_destroy(pl.toplevel);
    if (pl.xdg_surface)
        xdg_surface_destroy(pl.xdg_surface);
    if (pl.fractional_scale_obj)
        wp_fractional_scale_v1_destroy(pl.fractional_scale_obj);
    if (pl.viewport)
        wp_viewport_destroy(pl.viewport);
    /* Display pacing (ADR-0122): drop any grant we are still waiting on
     * before the surface goes away, and release the presentation-time proxy.
     * An unanswered wl_surface.frame is simply never answered. */
    wp_cancel_pulse(&pl);
    for (size_t i = 0; i < WP_MAX_PENDING_PRESENTATION_FEEDBACK; ++i)
        if (pl.pending_feedback[i])
            wp_presentation_feedback_destroy(pl.pending_feedback[i]);
    if (pl.presentation)
        wp_presentation_destroy(pl.presentation);
    if (pl.surface) {
        wl_surface_destroy(pl.surface);
        optics_window_process_release("wl_surface");
    }
    for (int i = 0; i < pl.n_outputs; i++)
        if (pl.outputs[i].wl)
            wl_output_destroy(pl.outputs[i].wl);
    if (pl.xkb_state)
        xkb_state_unref(pl.xkb_state);
    if (pl.xkb_keymap)
        xkb_keymap_unref(pl.xkb_keymap);
    if (pl.compose_state)
        xkb_compose_state_unref(pl.compose_state);
    if (pl.compose_table)
        xkb_compose_table_unref(pl.compose_table);
    if (pl.xkb_ctx)
        xkb_context_unref(pl.xkb_ctx);
    if (pl.pointer)
        wp_pointer_release(pl.pointer);
    if (pl.keyboard)
        wp_keyboard_release(pl.keyboard);
    if (pl.touch)
        wp_touch_release(pl.touch);
    if (pl.text_input)
        zwp_text_input_v3_destroy(pl.text_input);
    if (pl.data_device)
        wp_data_device_release(pl.data_device);
    if (pl.text_input_mgr)
        zwp_text_input_manager_v3_destroy(pl.text_input_mgr);
    if (pl.fractional_scale_mgr)
        wp_fractional_scale_manager_v1_destroy(pl.fractional_scale_mgr);
    if (pl.viewporter)
        wp_viewporter_destroy(pl.viewporter);
    if (pl.deco_mgr)
        zxdg_decoration_manager_v1_destroy(pl.deco_mgr);
    if (pl.data_device_mgr)
        wl_data_device_manager_destroy(pl.data_device_mgr);
    if (pl.seat)
        wp_seat_release(pl.seat);
    if (pl.wm_base)
        xdg_wm_base_destroy(pl.wm_base);
    if (pl.subcompositor)
        wl_subcompositor_destroy(pl.subcompositor);
    if (pl.compositor)
        wl_compositor_destroy(pl.compositor);
    if (pl.registry)
        wl_registry_destroy(pl.registry);
    if (pl.display) {
        /* A disconnected or stalled compositor must not hold shutdown open. */
        (void)wl_display_flush(pl.display);
        /* wl_display_disconnect closes the fd it owns; record the release
         * first so the row balances rather than leaking a permanent +1. */
        optics_window_fd_release_record("fd_display"); /* wl_display_disconnect owns the fd */
        wl_display_disconnect(pl.display);
    }

    /* Process-scope drain point (ADR-0129). Every fd and protocol object
     * this backend minted has been through the wrappers by now, so this
     * report is where an fd or wl_* leak becomes a named row instead of a
     * prose comment about "or it leaks". Emitted last: the device is already
     * gone, and the process ledger is the only ledger that survives it. */
    optics_gfx_observe_report_emit_process();
    wp_pace_trace_dump(trace_path, pl.pace_trace, present_trace, pl.presentation_clock_id);
    if (trace_fd >= 0)
        close(trace_fd);
    free(present_trace);
    free(pl.pace_trace);
    return rc;
}
