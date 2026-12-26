/* test_platform_input.c — platform-neutral input mapping policy.
 *
 * Headless: the shared input-layer policy (platform_input.h) decides
 * things every backend must agree on.
 *
 *   - pointer button mapping (native code → ui mouse index)
 *   - scroll-channel classification: which optics_window_input field a scroll
 *     delta belongs on. A two-finger touchpad scroll and a notched wheel
 *     deliver byte-identical wl_pointer.axis events on Wayland — only
 *     the axis source distinguishes them — so the routing decision is
 *     pinned down here once, for every backend, instead of being
 *     re-derived (and re-broken) per platform.
 */

#include "input/event_internal.h"
#include "input/platform_input.h"

#include "optics_test.h"

#include <optics/window/host.h>
#include <string.h>

static optics_window_event_disposition rewrite_input(optics_window_event *ev, void *user) {
    unsigned *events = user;
    ++*events;
    OT_EXPECT(ev->sequence == *events);
    switch (ev->type) {
    case OPTICS_WINDOW_EVENT_POINTER_MOVE:
        return OPTICS_WINDOW_EVENT_DROP;
    case OPTICS_WINDOW_EVENT_POINTER_BUTTON:
        ev->button.button = OPTICS_WINDOW_BUTTON_RIGHT;
        ev->button.x = 12;
        break;
    case OPTICS_WINDOW_EVENT_SCROLL:
        ev->scroll = (optics_window_event_scroll){.dx = 2, .dy = -4, .continuous = true};
        break;
    case OPTICS_WINDOW_EVENT_KEY:
        OT_EXPECT(ev->keyboard.mods == OPTICS_WINDOW_MOD_SHIFT);
        ev->keyboard.key = 'b';
        break;
    default:
        break;
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

/* All three native backends apply the host's edits before accumulating
 * input. Edges clear once per frame. Held states and composition persist. */
static void test_native_input(void) {
    optics_window_accum acc = {};
    optics_window_input in = {};
    const optics_gfx_point size = {800, 600};
    double x = 0, y = 0;
    unsigned events = 0;
    optics_window__event_seam_configure(rewrite_input, &events);
    optics_window_emit_pointer(&acc, OPTICS_WINDOW_EVENT_POINTER_MOVE, 8, 9);
    OT_EXPECT(!optics_window_input_active(&acc, &x, &y));
    optics_window_emit_button(
        &acc, (optics_window_event_button){
                  .button = OPTICS_WINDOW_BUTTON_LEFT, .pressed = true, .x = 6, .y = 7});
    optics_window_emit_scroll(&acc, 0, 1, false);
    optics_window_emit_modifiers(&acc, OPTICS_WINDOW_MOD_SHIFT);
    optics_window_emit_key(&acc, 'a', true, false);
    optics_window_emit_text(&acc, "A", 1);
    optics_window_emit_preedit(
        &acc, (optics_window_event_preedit){.utf8 = "ime", .cursor = 5, .sel_lo = 1, .sel_hi = 7});
    optics_window__event_seam_clear();
    OT_EXPECT(events == 7);
    OT_EXPECT(optics_window_input_active(&acc, &x, &y) && x == 12 && y == 7);

    optics_window_input_drain(&acc, &in, size, 0.25f);
    OT_EXPECT(in.display_size.x == 800 && in.display_size.y == 600 && in.dt_seconds == 0.25f);
    OT_EXPECT(!in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] &&
              in.mouse_pressed[OPTICS_WINDOW_BUTTON_RIGHT]);
    OT_EXPECT(in.scroll_x == 0 && in.scroll_y == 0);
    OT_EXPECT(in.scroll_pixels_x == 2 && in.scroll_pixels_y == -4);
    OT_EXPECT(in.key_count == 1 && in.keys[0].key == 'b' && strcmp(in.text_utf8, "A") == 0);
    OT_EXPECT(in.preedit_cursor == 3 && in.preedit_sel_lo == 1 && in.preedit_sel_hi == 3);

    optics_window_input_drain(&acc, &in, size, 0.5f);
    OT_EXPECT(!in.mouse_pressed[OPTICS_WINDOW_BUTTON_RIGHT] &&
              in.mouse_down[OPTICS_WINDOW_BUTTON_RIGHT]);
    OT_EXPECT(in.cursor.x == 12 && in.cursor.y == 7);
    OT_EXPECT(in.scroll_pixels_x == 0 && in.scroll_pixels_y == 0);
    OT_EXPECT(in.key_count == 0 && optics_window_input_key_down(&in, 'b'));
    OT_EXPECT(in.text_utf8[0] == '\0' && strcmp(in.preedit_utf8, "ime") == 0);
    optics_window_emit_preedit(&acc, (optics_window_event_preedit){.utf8 = ""});
    OT_EXPECT(!optics_window_input_discrete(&acc));
    OT_EXPECT(optics_window_input_active(&acc, &x, &y));
}

/* Compare the bounded history against an independent, unbounded level model. */
static bool key_levels_match_model(void) {
    optics_window_input in = {};
    bool held[26] = {};
    uint32_t events = 0;
    uint32_t seed = 42;
    for (int step = 0; step < 100000; ++step) {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        unsigned op = seed >> 26;
        if (op < 2) {
            events = in.key_count = 0;
            in.key_state.overflowed = false;
        } else if (op == 2) {
            optics_window_clear_held_keys(&in.key_state, &in.mods);
            for (int i = 0; i < 26; ++i)
                held[i] = false;
        } else {
            int index = (int)((seed >> 8) % 26);
            bool repeat = op < 12;
            bool pressed = repeat || op >= 38;
            if (!repeat)
                held[index] = pressed;
            ++events;
            optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                                   (optics_window_event_keyboard){
                                       .key = 'a' + index, .pressed = pressed, .repeat = repeat});
        }
        if (in.key_count > OPTICS_WINDOW_INPUT_MAX_KEYS ||
            in.key_state.overflowed != (events > OPTICS_WINDOW_INPUT_MAX_KEYS))
            return false;
        for (int i = 0; i < 26; ++i)
            if (held[i] != optics_window_input_key_down(&in, 'a' + i))
                return false;
    }
    return true;
}

int main(void) {
    test_native_input();
    OT_EXPECT(key_levels_match_model());
    {
        optics_window_input in = {};
        for (int i = 0; i < OPTICS_WINDOW_INPUT_MAX_KEYS; ++i)
            optics_window_fold_key(
                in.keys, &in.key_count, &in.key_state,
                (optics_window_event_keyboard){.key = 'a' + i, .pressed = true, .repeat = i == 1});
        optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                               (optics_window_event_keyboard){.key = 'a'});
        OT_EXPECT(in.key_count == OPTICS_WINDOW_INPUT_MAX_KEYS);
        OT_EXPECT(in.keys[0].key == 'a' && in.keys[1].key == 'c');
        OT_EXPECT(in.keys[in.key_count - 1].key == 'a' && !in.keys[in.key_count - 1].pressed);
        optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                               (optics_window_event_keyboard){.key = 'c'});
        OT_EXPECT(in.keys[1].key == 'd');
        OT_EXPECT(in.keys[in.key_count - 1].key == 'c' && !in.keys[in.key_count - 1].pressed);
        optics_window_fold_key(
            in.keys, &in.key_count, &in.key_state,
            (optics_window_event_keyboard){.key = 'z', .pressed = true, .repeat = true});
        OT_EXPECT(in.keys[in.key_count - 1].key == 'c');
    }

    {
        optics_window_input in = {};
        for (int key = 32; key < 127; ++key)
            optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                                   (optics_window_event_keyboard){.key = key, .pressed = true});
        OT_EXPECT(in.key_state.overflowed);
        OT_EXPECT(in.key_count == OPTICS_WINDOW_INPUT_MAX_KEYS);
        for (int key = 32; key < 127; ++key)
            OT_EXPECT(optics_window_input_key_down(&in, key));
        in.key_count = 0;
        in.key_state.overflowed = false;
        for (int key = 32; key < 127; ++key)
            optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                                   (optics_window_event_keyboard){.key = key});
        OT_EXPECT(in.key_state.overflowed);
        for (int key = 32; key < 127; ++key)
            OT_EXPECT(!optics_window_input_key_down(&in, key));
        optics_window_fold_key(
            in.keys, &in.key_count, &in.key_state,
            (optics_window_event_keyboard){.key = OPTICS_WINDOW_KEY_F12, .pressed = true});
        OT_EXPECT(optics_window_input_key_down(&in, OPTICS_WINDOW_KEY_F12));
        in.mods = OPTICS_WINDOW_MOD_SUPER;
        optics_window_clear_held_keys(&in.key_state, &in.mods);
        OT_EXPECT(!optics_window_input_key_down(&in, OPTICS_WINDOW_KEY_F12));
        OT_EXPECT(in.mods == 0 && in.key_state.overflowed);
        OT_EXPECT(!optics_window_input_key_down(&in, -1));
        OT_EXPECT(!optics_window_input_key_down(&in, INT32_MAX));
        in = (optics_window_input){};
        optics_window_set_key_level(&in.key_state, 'a', true);
        OT_EXPECT(optics_window_input_key_down(&in, 'a') && in.key_count == 0);
        optics_window_fold_key(in.keys, &in.key_count, &in.key_state,
                               (optics_window_event_keyboard){.key = 'a'});
        OT_EXPECT(!optics_window_input_key_down(&in, 'a') && in.key_count == 1);
    }

    /* --- pointer button mapping -------------------------------------- */

    OT_EXPECT(optics_window_pointer_button_index(OPTICS_WINDOW_POINTER_BUTTON_LEFT) ==
              OPTICS_WINDOW_BUTTON_LEFT);
    OT_EXPECT(optics_window_pointer_button_index(OPTICS_WINDOW_POINTER_BUTTON_RIGHT) ==
              OPTICS_WINDOW_BUTTON_RIGHT);
    OT_EXPECT(optics_window_pointer_button_index(OPTICS_WINDOW_POINTER_BUTTON_MIDDLE) ==
              OPTICS_WINDOW_BUTTON_MIDDLE);
    /* Unknown / native-only buttons have no ui slot; backends drop. */
    OT_EXPECT(optics_window_pointer_button_index(OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN) == -1);

    /* --- scroll-channel classification ------------------------------- */

    /* WL_POINTER_AXIS_SOURCE_WHEEL (0): a notched wheel — wheel steps. */
    OT_EXPECT(!optics_window_scroll_source_is_continuous(0));
    /* WL_POINTER_AXIS_SOURCE_FINGER (1): touchpad two-finger scroll —
     * continuous pixel deltas. */
    OT_EXPECT(optics_window_scroll_source_is_continuous(1));
    /* WL_POINTER_AXIS_SOURCE_CONTINUOUS (2): e.g. high-resolution wheel
     * emulation — continuous. */
    OT_EXPECT(optics_window_scroll_source_is_continuous(2));
    /* WL_POINTER_AXIS_SOURCE_WHEEL_TILT (3): tilt is a wheel-style
     * discrete gesture — steps, and its axis is horizontal anyway. */
    OT_EXPECT(!optics_window_scroll_source_is_continuous(3));

    /* The notch equivalence on the continuous channel must match the
     * ui-side consumer convention (slider.c divides scroll_pixels_y
     * by 40), or consumers folding both channels double- or half-count
     * a notch. */
    OT_EXPECT(OPTICS_WINDOW_SCROLL_PIXELS_PER_NOTCH == 40.0);

    /* Paired wheel data counts once, independently on each axis. */
    {
        wp_scroll_frame frame = {};
        wp_scroll_discrete(&frame, 1, -2);
        wp_scroll_discrete(&frame, 0, 1);
        OT_EXPECT(wp_scroll_take(&frame, 0, 15.0, false) == 1.0);
        OT_EXPECT(wp_scroll_take(&frame, 1, -30.0, false) == -2.0);
        OT_EXPECT(wp_scroll_take(&frame, 0, 5.0, false) == 0.5);
        OT_EXPECT(wp_scroll_take(&frame, 1, -10.0, false) == -1.0);
        OT_EXPECT(wp_scroll_take(&frame, 0, 12.5, true) == 12.5);
    }

    /* Apply the sign conversion once before host interception (ADR-0107). */
    {
        double sy = 0, py = 0, sx = 0, px = 0;
        for (int i = 0; i < 5; ++i)
            optics_window_scroll_accum_delta(&sy, &py, &sx, &px, 0, optics_window_scroll_delta(1.0),
                                             false);
        OT_EXPECT(sy == -5.0 && py == 0.0 && sx == 0.0 && px == 0.0);
        optics_window_scroll_accum_delta(&sy, &py, &sx, &px, 0, optics_window_scroll_delta(-25.0),
                                         true);
        optics_window_scroll_accum_delta(&sy, &py, &sx, &px, 1, optics_window_scroll_delta(1.0),
                                         false);
        OT_EXPECT(sy == -5.0 && py == 25.0 && sx == -1.0 && px == 0.0);

        /* A host rewrite in ui space lands on the chosen channel. */
        double sy3 = 0, py3 = 0, sx3 = 0, px3 = 0;
        optics_window_scroll_accum_delta(&sy3, &py3, &sx3, &px3, 1, -25.0, true);
        OT_EXPECT(sx3 == 0.0 && px3 == -25.0);
    }

    return OT_REPORT();
}
