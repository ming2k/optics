/* Wayland seat, native input and per-frame accumulation. */
#include "wayland/internal.h"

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

/* Several native devices share one UI cursor. Keep each chord with the
 * device that started it, including when the host consumes a press. */
static bool can_drive_pointer(const wp_platform *pl, wp_button_source source) {
    for (unsigned i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; ++i)
        if (pl->held_by[i] != WP_SOURCE_NONE && pl->held_by[i] != source)
            return false;
    return true;
}

static bool button_transition(wp_platform *pl, wp_button_source source, int button, bool down) {
    if (down) {
        if (pl->held_by[button] != WP_SOURCE_NONE || !can_drive_pointer(pl, source))
            return false;
    } else if (pl->held_by[button] != source) {
        return false;
    }
    pl->held_by[button] = down ? source : WP_SOURCE_NONE;
    return true;
}

static void cancel_buttons(wp_platform *pl, wp_button_source source) {
    for (unsigned i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; ++i) {
        if (pl->held_by[i] != source)
            continue;
        pl->held_by[i] = WP_SOURCE_NONE;
        pl->acc.down[i] = false;
        pl->acc.pressed[i] = false;
    }
}

/* Pointer and tablet button events carry no position. Retain native motion
 * even while another device owns the shared cursor. */
static void mouse_position(wp_platform *pl, optics_window_event_type type, wl_fixed_t x,
                           wl_fixed_t y) {
    pl->mouse.position =
        (optics_gfx_point){(float)wl_fixed_to_double(x), (float)wl_fixed_to_double(y)};
    if (can_drive_pointer(pl, WP_SOURCE_POINTER))
        optics_window_emit_pointer(&pl->acc, type, pl->mouse.position.x, pl->mouse.position.y);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf,
                      wl_fixed_t x, wl_fixed_t y) {
    (void)p;
    (void)surf;
    wp_platform *pl = data;
    wp_cursor_focus(pl, nullptr, serial, true);
    mouse_position(pl, OPTICS_WINDOW_EVENT_POINTER_ENTER, x, y);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf) {
    (void)p;
    (void)surf;
    wp_platform *pl = data;
    wp_cursor_focus(pl, nullptr, serial, false);
    if (!can_drive_pointer(pl, WP_SOURCE_POINTER))
        return;
    cancel_buttons(pl, WP_SOURCE_POINTER);
    /* Off-window sentinel clears hover. */
    optics_window_emit_pointer(&pl->acc, OPTICS_WINDOW_EVENT_POINTER_LEAVE, -100000.0, -100000.0);
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    mouse_position(pl, OPTICS_WINDOW_EVENT_POINTER_MOVE, x, y);
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t t,
                       uint32_t button, uint32_t state) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    int i = mouse_index(button);
    if (i < 0)
        return;
    bool down = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    if (!button_transition(pl, WP_SOURCE_POINTER, i, down))
        return;
    pl->last_serial = serial;
    if (down && button == BTN_LEFT)
        pl->press_serial = serial;
    pl->menu_press = down && button == BTN_RIGHT;
    pl->menu_serial = serial;
    optics_window_emit_button(&pl->acc, (optics_window_event_button){.x = pl->mouse.position.x,
                                                                     .y = pl->mouse.position.y,
                                                                     .button = i,
                                                                     .pressed = down});
    pl->menu_press = false;
    if (down && button == BTN_MIDDLE)
        wp_primsel_paste(pl);
}
static_assert(WL_POINTER_AXIS_VERTICAL_SCROLL == 0 && WL_POINTER_AXIS_HORIZONTAL_SCROLL == 1,
              "Scroll axes must match platform_input.h");
static_assert(WL_POINTER_AXIS_SOURCE_FINGER == 1 && WL_POINTER_AXIS_SOURCE_CONTINUOUS == 2,
              "Continuous scroll sources must match platform_input.h");

static void ptr_frame(void *data, struct wl_pointer *p) {
    (void)p;
    wp_platform *pl = data;
    pl->scroll_frame = (wp_scroll_frame){};
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t axis,
                     wl_fixed_t value) {
    (void)p;
    (void)t;
    wp_platform *pl = data;
    if (axis > WL_POINTER_AXIS_HORIZONTAL_SCROLL)
        return;
    bool continuous = optics_window_scroll_source_is_continuous(pl->scroll_frame.source);
    double delta = wp_scroll_take(&pl->scroll_frame, axis, wl_fixed_to_double(value), continuous);
    double ui = optics_window_scroll_delta(delta);
    optics_window_emit_scroll(&pl->acc, axis == 1 ? ui : 0, axis == 0 ? ui : 0, continuous);
}

static void ptr_axis_source(void *data, struct wl_pointer *p, uint32_t source) {
    (void)p;
    wp_platform *pl = data;
    pl->scroll_frame.source = source;
}

static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {
    (void)d;
    (void)p;
    (void)t;
    (void)a;
}
static void ptr_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t steps) {
    (void)p;
    wp_platform *pl = data;
    wp_scroll_discrete(&pl->scroll_frame, axis, steps);
}

/* The seat binds at v5. Keep newer listener slots populated (ADR-0145). */
static void ptr_axis_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t value) {
    (void)data;
    (void)p;
    (void)axis;
    (void)value;
}

static void ptr_axis_relative_direction(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir) {
    (void)d;
    (void)p;
    (void)a;
    (void)dir;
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

/* The first finger or mouse press owns the shared primary button until
 * release or cancellation. Never substitute a different contact's serial. */
static void touch_down(void *data, struct wl_touch *t, uint32_t serial, uint32_t time,
                       struct wl_surface *surf, int32_t id, wl_fixed_t x, wl_fixed_t y) {
    (void)t;
    (void)time;
    (void)surf;
    wp_platform *pl = data;
    if (!button_transition(pl, WP_SOURCE_TOUCH, OPTICS_WINDOW_BUTTON_LEFT, true))
        return;
    pl->touch_active_id = id;
    pl->press_serial = serial;
    optics_window_emit_button_with_kind(&pl->acc,
                                        (optics_window_event_button){
                                            .x = (float)wl_fixed_to_double(x),
                                            .y = (float)wl_fixed_to_double(y),
                                            .button = OPTICS_WINDOW_BUTTON_LEFT,
                                            .pressed = true,
                                        },
                                        OPTICS_WINDOW_POINTER_TOUCH);
}
static void touch_up(void *data, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id) {
    (void)t;
    (void)serial;
    (void)time;
    wp_platform *pl = data;
    if (pl->touch_active_id != id ||
        !button_transition(pl, WP_SOURCE_TOUCH, OPTICS_WINDOW_BUTTON_LEFT, false))
        return;
    if (pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT]) {
        optics_window_emit_button_with_kind(&pl->acc,
                                            (optics_window_event_button){
                                                .x = (float)pl->acc.cx,
                                                .y = (float)pl->acc.cy,
                                                .button = OPTICS_WINDOW_BUTTON_LEFT,
                                                .pressed = false,
                                            },
                                            OPTICS_WINDOW_POINTER_TOUCH);
    }
}
static void touch_motion(void *data, struct wl_touch *t, uint32_t time, int32_t id, wl_fixed_t x,
                         wl_fixed_t y) {
    (void)t;
    (void)time;
    wp_platform *pl = data;
    if (pl->held_by[OPTICS_WINDOW_BUTTON_LEFT] == WP_SOURCE_TOUCH && pl->touch_active_id == id) {
        optics_window_emit_pointer_with_kind(&pl->acc, OPTICS_WINDOW_EVENT_POINTER_MOVE,
                                             wl_fixed_to_double(x), wl_fixed_to_double(y),
                                             OPTICS_WINDOW_POINTER_TOUCH);
    }
}
static void touch_frame(void *d, struct wl_touch *t) {
    (void)d;
    (void)t;
}
static void touch_cancel(void *data, struct wl_touch *t) {
    (void)t;
    wp_platform *pl = data;
    if (pl->held_by[OPTICS_WINDOW_BUTTON_LEFT] == WP_SOURCE_TOUCH) {
        pl->acc.cx = pl->acc.cy = -1e9;
        pl->acc.pointer_kind = OPTICS_WINDOW_POINTER_TOUCH;
        pl->acc.released[OPTICS_WINDOW_BUTTON_LEFT] |= pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT];
    }
    cancel_buttons(pl, WP_SOURCE_TOUCH);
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
 * wp_pump_events' poll set fires after `delay` ms and then every 1000/rate ms,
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
        optics_window_emit_text(&pl->acc, buf, (size_t)n);
}

/* One repeat tick: the key event (repeat=true) plus its text. Repeats
 * deliberately bypass the compose state — a composed sequence completes on
 * the original press; the held key repeats its own character. */
static void repeat_emit_one(wp_platform *pl) {
    if (pl->rep_ui_key)
        optics_window_emit_key(&pl->acc, pl->rep_ui_key, true, true);
    kb_emit_text(pl, pl->rep_key + 8); /* evdev -> xkb */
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
static int kb_id(wp_platform *pl, xkb_keycode_t code) {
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

    return optics_window_key_from_xkb(sym, effective);
}

/* Window-level keyboard focus. kb_enter deliberately does NOT enable the
 * text input: the wl_keyboard enter arrives before any frame has rendered,
 * so which ui text widget (if any) holds focus is unknowable here —
 * wp_ime_update's per-frame evaluation is the single owner of
 * enable/disable and picks the state up on the next frame. kb_leave ends
 * the IM session immediately (and cancels key repeat) rather than waiting
 * for a frame, so an abandoned composition can never linger. */
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf,
                     struct wl_array *keys) {
    (void)k;
    (void)s;
    (void)surf;
    wp_platform *pl = d;
    /* The modifiers event following enter supplies the layout and Num Lock.
     * Store the evdev ids until then. No text, repeat or press is generated. */
    memset(pl->key_ids, 0, sizeof pl->key_ids);
    optics_window_clear_held_keys(&pl->acc.key_state, &pl->acc.mods);
    const uint32_t *held = keys->data;
    for (size_t i = 0; i < keys->size / sizeof *held; ++i)
        if (held[i] < KEY_CNT)
            pl->key_ids[held[i]] = -1;
    pl->enter_keys_pending = keys->size != 0;
    pl->kb_focused = true;
    optics_window_emit_focus(true);
}
static void kb_lost_focus(wp_platform *pl) {
    bool focused = pl->kb_focused;
    pl->kb_focused = false;
    pl->enter_keys_pending = false;
    memset(pl->key_ids, 0, sizeof pl->key_ids);
    wp_repeat_cancel(pl);
    if (pl->compose_state)
        xkb_compose_state_reset(pl->compose_state);
    if (pl->acc.mods)
        optics_window_emit_modifiers(&pl->acc, 0);
    optics_window_clear_held_keys(&pl->acc.key_state, &pl->acc.mods);
    wp_ime_lost_focus(pl);
    if (focused)
        optics_window_emit_focus(false);
}

static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *surf) {
    (void)k;
    (void)s;
    (void)surf;
    kb_lost_focus(d);
}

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

    int fk = !pressed && key < KEY_CNT && pl->key_ids[key] > 0 ? pl->key_ids[key] : kb_id(pl, code);
    if (key < KEY_CNT)
        pl->key_ids[key] = pressed ? fk : 0;
    if (fk)
        optics_window_emit_key(&pl->acc, fk, pressed, false);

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
                        optics_window_emit_text(&pl->acc, buf, (size_t)n);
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
    if (pl->enter_keys_pending) {
        pl->enter_keys_pending = false;
        for (uint32_t key = 0; key < KEY_CNT; ++key) {
            if (pl->key_ids[key] < 0) {
                pl->key_ids[key] = kb_id(pl, key + 8);
                optics_window_set_key_level(&pl->acc.key_state, pl->key_ids[key], true);
            }
        }
    }
    bool mods_changed = (new_mods != pl->acc.mods);
    optics_window_emit_modifiers(&pl->acc, new_mods);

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
void wp_seat_release(struct wl_seat *s) {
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

/* Tablet bridge (wayland/tablet.c): pen events land in the same
 * accumulator the mouse uses — motion → cursor, tip → LEFT, barrel →
 * RIGHT/MIDDLE — so every existing widget works with a pen unchanged. */
static void tablet_motion(void *user, double x, double y) {
    wp_platform *pl = user;
    pl->pen.position = (optics_gfx_point){(float)x, (float)y};
    if (can_drive_pointer(pl, WP_SOURCE_TABLET))
        optics_window_emit_pointer(&pl->acc, OPTICS_WINDOW_EVENT_POINTER_MOVE, x, y);
}
static void tablet_button(void *user, int i, bool down) {
    wp_platform *pl = user;
    if (!button_transition(pl, WP_SOURCE_TABLET, i, down))
        return;
    optics_window_emit_button(&pl->acc, (optics_window_event_button){.x = pl->pen.position.x,
                                                                     .y = pl->pen.position.y,
                                                                     .button = i,
                                                                     .pressed = down});
}
static void tablet_proximity(void *user, struct zwp_tablet_tool_v2 *tool, uint32_t serial,
                             bool in) {
    if (!in)
        cancel_buttons(user, WP_SOURCE_TABLET);
    wp_cursor_focus(user, tool, serial, in);
}
static void tablet_serial(void *user, uint32_t serial) {
    wp_platform *pl = user;
    if (can_drive_pointer(pl, WP_SOURCE_TABLET))
        pl->last_serial = serial;
}
void wp_bind_tablet_manager(wp_platform *pl, uint32_t name, uint32_t version) {
    const optics_window_tablet_host host = {
        .user = pl,
        .motion = tablet_motion,
        .button = tablet_button,
        .serial = tablet_serial,
        .tool_proximity = tablet_proximity,
    };
    optics_window_wayland__tablet_bind_manager(pl->registry, name, version, &host);
}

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
        wp_cursor_reset(&pl->mouse);
        wp_pointer_release(pl->pointer);
        pl->pointer = nullptr;
        cancel_buttons(pl, WP_SOURCE_POINTER);
        pl->scroll_frame = (wp_scroll_frame){};
    }
    if (has_kb && !pl->keyboard) {
        pl->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(pl->keyboard, &keyboard_listener, pl);
    } else if (!has_kb && pl->keyboard) {
        kb_lost_focus(pl);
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
        cancel_buttons(pl, WP_SOURCE_TOUCH);
    }

    wp_maybe_create_data_device(pl);
    wp_maybe_create_primsel_device(pl);
    wp_ime_attach(pl);
}

/* Destroy every object created from pl->seat (capability objects, the data
 * and primary-selection devices, the text input) and then the seat itself.
 * Used when the seat's registry global goes away (hot-unplug). In-flight
 * async drop reads keep their offer via the dnd_job_offer slot, finished
 * on delivery or at app teardown. */
void wp_seat_removed(wp_platform *pl) {
    kb_lost_focus(pl);

    wp_cursor_reset(&pl->mouse);
    optics_window_wayland__tablet_set_seat(nullptr);
    if (pl->pointer) {
        wp_pointer_release(pl->pointer);
        pl->pointer = nullptr;
        cancel_buttons(pl, WP_SOURCE_POINTER);
        pl->scroll_frame = (wp_scroll_frame){};
    }
    if (pl->keyboard) {
        wp_keyboard_release(pl->keyboard);
        pl->keyboard = nullptr;
    }
    if (pl->touch) {
        wp_touch_release(pl->touch);
        pl->touch = nullptr;
        cancel_buttons(pl, WP_SOURCE_TOUCH);
    }
    wp_ime_detach(pl);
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

void wp_bind_seat(wp_platform *pl, uint32_t name, uint32_t version) {
    pl->seat = wl_registry_bind(pl->registry, name, &wl_seat_interface, version < 5 ? version : 5);
    pl->seat_name = name;
    wl_seat_add_listener(pl->seat, &seat_listener, pl);
    optics_window_wayland__tablet_set_seat(pl->seat);
}

bool wp_init_keyboard(wp_platform *pl) {
    pl->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!pl->xkb_ctx) {
        fprintf(stderr, "xkb_context_new failed\n");
        return false;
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
        pl->compose_table =
            xkb_compose_table_new_from_locale(pl->xkb_ctx, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
        if (pl->compose_table)
            pl->compose_state =
                xkb_compose_state_new(pl->compose_table, XKB_COMPOSE_STATE_NO_FLAGS);
    }

    /* Key-repeat timer: armed per held key from the compositor's
     * repeat_info; wp_pump_events polls it alongside the display fd. */
    pl->repeat_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    optics_window_fd_open_record(pl->repeat_fd, "fd_repeat");

    return true;
}

/* On final shutdown the UI host has stopped. Release proxies without
 * dispatching the focus changes that a live seat removal would produce. */
void wp_seat_shutdown(wp_platform *pl) {
    if (pl->xkb_state)
        xkb_state_unref(pl->xkb_state);
    if (pl->xkb_keymap)
        xkb_keymap_unref(pl->xkb_keymap);
    if (pl->compose_state)
        xkb_compose_state_unref(pl->compose_state);
    if (pl->compose_table)
        xkb_compose_table_unref(pl->compose_table);
    if (pl->xkb_ctx)
        xkb_context_unref(pl->xkb_ctx);
    if (pl->pointer)
        wp_pointer_release(pl->pointer);
    if (pl->keyboard)
        wp_keyboard_release(pl->keyboard);
    if (pl->touch)
        wp_touch_release(pl->touch);
    wp_ime_detach(pl);
    if (pl->data_device)
        wp_data_device_release(pl->data_device);
}

void wp_drain_repeats(wp_platform *pl) {
    uint64_t expirations = 0;
    if (read(pl->repeat_fd, &expirations, sizeof expirations) == (ssize_t)sizeof expirations &&
        pl->rep_active && pl->xkb_state) {
        if (expirations > 8)
            expirations = 8;
        for (uint64_t i = 0; i < expirations; i++)
            repeat_emit_one(pl);
    }
}
