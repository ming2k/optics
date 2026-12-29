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

#include "android/ime_edit.h"
#include "android/touch.h"
#include "input/event_internal.h"
#include "input/platform_input.h"

#include "optics_test.h"

#include <optics/window/host.h>
#include <stdlib.h>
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

typedef struct observed_contacts {
    unsigned touches, cancels, buttons, moves;
    bool drop, intercept_release;
    optics_window_event_touch last;
} observed_contacts;

static optics_window_event_disposition capture_contact(optics_window_event *ev, void *user) {
    observed_contacts *tracking = user;
    if (ev->type == OPTICS_WINDOW_EVENT_TOUCH) {
        ++tracking->touches;
        tracking->last = ev->touch;
        tracking->cancels += ev->touch.phase == OPTICS_WINDOW_TOUCH_CANCEL;
        if (tracking->drop)
            return OPTICS_WINDOW_EVENT_DROP;
        ev->touch.x += 10;
    }
    tracking->buttons += ev->type == OPTICS_WINDOW_EVENT_POINTER_BUTTON;
    tracking->moves += ev->type == OPTICS_WINDOW_EVENT_POINTER_MOVE;
    if (tracking->intercept_release && ev->type == OPTICS_WINDOW_EVENT_POINTER_BUTTON &&
        !ev->button.pressed)
        return OPTICS_WINDOW_EVENT_DROP;
    return OPTICS_WINDOW_EVENT_PASS;
}

static void test_touch_contacts(void) {
    observed_contacts seen = {};
    optics_window__event_seam_configure(capture_contact, &seen);
    optics_window_accum acc = {};
    android_contacts contacts = {};
    optics_window_event_touch first = {.id = 4,
                                       .phase = OPTICS_WINDOW_TOUCH_DOWN,
                                       .x = 100,
                                       .y = 60,
                                       .pressure = 0.75f,
                                       .primary = true};
    optics_window_event_touch second = {
        .id = 9, .phase = OPTICS_WINDOW_TOUCH_DOWN, .x = 240, .y = 80, .pressure = 0.60f};
    android_touch(&contacts, &acc, first);
    OT_EXPECT(seen.last.id == 4 && seen.last.pressure == 0.75f && seen.last.primary);
    OT_EXPECT(acc.cx == 110 && acc.cy == 60 && acc.down[OPTICS_WINDOW_BUTTON_LEFT]);
    android_touch(&contacts, &acc, second);
    OT_EXPECT(contacts.count == 2 && !seen.last.primary && seen.buttons == 1);
    first.primary = false; /* Only the initial contact declares itself primary. */
    first.phase = second.phase = OPTICS_WINDOW_TOUCH_MOVE;
    android_touch(&contacts, &acc, second);
    android_touch(&contacts, &acc, first);
    OT_EXPECT(seen.moves == 1 && seen.touches == 4 && seen.last.primary);
    first.phase = OPTICS_WINDOW_TOUCH_UP;
    android_touch(&contacts, &acc, first);
    android_touch(&contacts, &acc, second);
    OT_EXPECT(!seen.last.primary && seen.last.id == 9);
    OT_EXPECT(!acc.down[OPTICS_WINDOW_BUTTON_LEFT] && seen.buttons == 2 && seen.moves == 1);
    android_cancel_contacts(&contacts, &acc);
    OT_EXPECT(!contacts.count && seen.cancels == 1 && seen.buttons == 2);

    first.phase = OPTICS_WINDOW_TOUCH_DOWN;
    first.primary = true;
    android_touch(&contacts, &acc, first);
    android_cancel_contacts(&contacts, &acc);
    OT_EXPECT(!acc.down[OPTICS_WINDOW_BUTTON_LEFT] && acc.cx < 0 && acc.cy < 0);
    OT_EXPECT(seen.cancels == 2 && seen.buttons == 4);

    seen.drop = true;
    android_touch(&contacts, &acc, first);
    seen.drop = false;
    first.phase = OPTICS_WINDOW_TOUCH_UP;
    android_touch(&contacts, &acc, first);
    OT_EXPECT(!contacts.count && seen.buttons == 4);
    optics_window__event_seam_clear();
}

static void test_android_focus_loss(void) {
    optics_window_accum acc = {};
    const optics_window_event_button down = {
        .x = 12, .y = 34, .button = OPTICS_WINDOW_BUTTON_LEFT, .pressed = true};
    optics_window_emit_button(&acc, down);
    optics_window_emit_modifiers(&acc, OPTICS_WINDOW_MOD_CTRL);
    optics_window_emit_key(&acc, 'v', true, false);
    optics_window_emit_text(&acc, "v", 1);
    optics_window_emit_preedit(&acc, (optics_window_event_preedit){.utf8 = "拼", .cursor = 3});
    optics_window_emit_scroll(&acc, 1, 2, true);
    OT_REQUIRE(acc.key_count && acc.text[0] && acc.down[OPTICS_WINDOW_BUTTON_LEFT]);

    android_discard_input(&acc); /* focus lost */
    android_discard_input(&acc); /* pause before the next frame */
    optics_window_input in;
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT(!in.mods && !in.key_count && !in.text_utf8[0]);
    OT_EXPECT(!optics_window_input_key_down(&in, 'v') && !in.preedit_utf8[0]);
    OT_EXPECT(!in.preedit_cursor && !in.scroll_pixels_x && !in.scroll_pixels_y);
    OT_EXPECT(!in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT]);
    OT_EXPECT(!in.mouse_down[OPTICS_WINDOW_BUTTON_LEFT]);
    OT_EXPECT(in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] && in.cursor.x < 0);
    OT_EXPECT(!android_input_gesture(&in));
    OT_EXPECT(!optics_window_input_discrete(&acc));

    optics_window_emit_button(&acc, down);
    optics_window_input_drain(&acc, &in, (optics_gfx_point){100, 100}, 0);
    OT_EXPECT(android_input_gesture(&in));
}

static void test_android_gesture(void) {
    const optics_gfx_point size = {200, 100};
    optics_window_accum acc = {};
    optics_window_input in;
    optics_window_emit_key(&acc, 'v', true, false);
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(android_input_gesture(&in));
    optics_window_emit_key(&acc, 'v', true, true);
    optics_window_emit_key(&acc, 'v', false, false);
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(!android_input_gesture(&in));

    observed_contacts seen = {.intercept_release = true};
    android_contacts contacts = {};
    optics_window__event_seam_configure(capture_contact, &seen);
    optics_window_event_touch first = {
        .id = 9, .phase = OPTICS_WINDOW_TOUCH_DOWN, .x = 20, .y = 30, .primary = true};
    android_touch(&contacts, &acc, first);
    android_touch(&contacts, &acc, first); /* duplicate ID */
    OT_EXPECT(contacts.count == 1 && seen.buttons == 1);
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(android_input_gesture(&in));
    /* Even if a host filters the synthesized button release, Android's
     * CANCEL ends the pointer capture and can never stand for a tap. */
    android_cancel_contacts(&contacts, &acc);
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(!contacts.count && !in.mouse_down[OPTICS_WINDOW_BUTTON_LEFT]);
    OT_EXPECT(in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] && in.cursor.x < 0);
    OT_EXPECT(!android_input_gesture(&in));
    seen.intercept_release = false;
    android_touch(&contacts, &acc, first); /* reuse after CANCEL */
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT]);
    first.phase = OPTICS_WINDOW_TOUCH_UP;
    first.x = size.x;
    android_touch(&contacts, &acc, first);
    optics_window_input_drain(&acc, &in, size, 0);
    OT_EXPECT(in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT]);
    OT_EXPECT(!android_input_gesture(&in)); /* finger lifted outside the window */
    optics_window__event_seam_clear();
}

static void test_android_ime(void) {
    optics_window_accum acc = {};
    optics_window_input in = {};
    const size_t prefix = sizeof in.text_utf8 - 2;
    const char *suffix = "😀中";
    const char *composition = "拼音";
    const size_t length = prefix + strlen(suffix);
    android_ime_edit *edit = calloc(1, sizeof(*edit) + length + strlen(composition) + 2);
    OT_REQUIRE(edit);
    *edit = (android_ime_edit){.length = (uint32_t)length,
                               .before = 4,
                               .after = 3,
                               .cursor = 42,
                               .anchor = 41,
                               .selection = true,
                               .preedit_cursor = 3};
    memset(edit->bytes, 'x', prefix);
    memcpy(edit->bytes + prefix, suffix, strlen(suffix));
    memcpy(edit->bytes + length + 1, composition, strlen(composition));
    /* A simultaneous hardware commit keeps its own frame. */
    in.text_utf8[0] = 'a';
    OT_EXPECT(!android_ime_apply(edit, &acc, &in, 77));
    OT_EXPECT(edit->consumed == 0 && in.text_utf8[0] == 'a');
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT(!android_ime_apply(edit, &acc, &in, 77));
    OT_EXPECT(strlen(in.text_utf8) == prefix && in.ime_delete_before == 4 &&
              in.ime_delete_after == 3);
    OT_EXPECT(in.ime_field_id == 77 && !in.ime_selection && !in.preedit_utf8[0]);
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT(android_ime_apply(edit, &acc, &in, 77));
    OT_EXPECT_STR_EQ(in.text_utf8, suffix);
    OT_EXPECT_STR_EQ(in.preedit_utf8, composition);
    OT_EXPECT(in.preedit_cursor == 3 && in.preedit_sel_hi == 6);
    OT_EXPECT(in.ime_delete_before == 0 && in.ime_delete_after == 0);
    OT_EXPECT(in.ime_selection && in.ime_cursor == 42 && in.ime_anchor == 41);
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT_STR_EQ(in.preedit_utf8, composition);
    *edit = (android_ime_edit){.key = OPTICS_WINDOW_KEY_RETURN};
    edit->bytes[0] = edit->bytes[1] = '\0';
    OT_EXPECT(android_ime_apply(edit, &acc, &in, 77));
    OT_EXPECT(!in.preedit_utf8[0] && !acc.preedit[0]);
    OT_EXPECT(in.key_count == 2 && in.keys[0].pressed && !in.keys[1].pressed);
    OT_EXPECT(in.keys[0].key == OPTICS_WINDOW_KEY_RETURN);
    free(edit);
}

int main(void) {
    test_android_ime();
    test_touch_contacts();
    test_android_focus_loss();
    test_android_gesture();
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

    /* Touch drain delivers release at contact position and parks cursor
     * off-screen for the following frame (ADR-0230). */
    {
        optics_window_accum acc = {};
        optics_window_input in = {};
        const optics_gfx_point disp = {392.0f, 872.0f};
        optics_window_emit_button_with_kind(&acc,
                                            (optics_window_event_button){
                                                .x = 120.0f,
                                                .y = 240.0f,
                                                .button = OPTICS_WINDOW_BUTTON_LEFT,
                                                .pressed = true,
                                            },
                                            OPTICS_WINDOW_POINTER_TOUCH);
        optics_window_input_drain(&acc, &in, disp, 0.016f);
        OT_EXPECT(in.pointer_kind == OPTICS_WINDOW_POINTER_TOUCH);
        OT_EXPECT(in.cursor.x == 120.0f && in.cursor.y == 240.0f);
        OT_EXPECT(in.mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] &&
                  in.mouse_down[OPTICS_WINDOW_BUTTON_LEFT]);

        optics_window_emit_button_with_kind(&acc,
                                            (optics_window_event_button){
                                                .x = 120.0f,
                                                .y = 240.0f,
                                                .button = OPTICS_WINDOW_BUTTON_LEFT,
                                                .pressed = false,
                                            },
                                            OPTICS_WINDOW_POINTER_TOUCH);
        optics_window_input_drain(&acc, &in, disp, 0.016f);
        OT_EXPECT(in.pointer_kind == OPTICS_WINDOW_POINTER_TOUCH);
        OT_EXPECT(in.cursor.x == 120.0f && in.cursor.y == 240.0f);
        OT_EXPECT(in.mouse_released[OPTICS_WINDOW_BUTTON_LEFT] &&
                  !in.mouse_down[OPTICS_WINDOW_BUTTON_LEFT]);

        /* Following idle frame: touch pointer parked off-screen. */
        optics_window_input_drain(&acc, &in, disp, 0.016f);
        OT_EXPECT(in.cursor.x < -1e6f && in.cursor.y < -1e6f);

        /* Pen modality does not park off-screen after release. */
        optics_window_emit_pointer_with_kind(&acc, OPTICS_WINDOW_EVENT_POINTER_MOVE, 50.0, 60.0,
                                             OPTICS_WINDOW_POINTER_PEN);
        optics_window_input_drain(&acc, &in, disp, 0.016f);
        OT_EXPECT(in.pointer_kind == OPTICS_WINDOW_POINTER_PEN);
        OT_EXPECT(in.cursor.x == 50.0f && in.cursor.y == 60.0f);
        optics_window_input_drain(&acc, &in, disp, 0.016f);
        OT_EXPECT(in.cursor.x == 50.0f && in.cursor.y == 60.0f);
    }

    return OT_REPORT();
}
