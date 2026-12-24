/* platform_input.h — platform-neutral pointer button mapping.
 *
 * ui's input contract is indexed by OPTICS_WINDOW_BUTTON_LEFT / OPTICS_WINDOW_BUTTON_RIGHT /
 * OPTICS_WINDOW_BUTTON_MIDDLE (see ui/ui.h). Each backend receives native button
 * codes — Linux evdev BTN_* (linux/input-event-codes.h), Win32
 * WM_xBUTTONDOWN / WM_xBUTTONUP messages, Cocoa NSEvent buttonNumber — and
 * must map them onto that contract. This header is the shared mapping
 * layer so no backend ever includes another platform's headers:
 *
 *   1. Translate the native code to optics_window_pointer_button (per-backend switch;
 *      the only place linux/input-event-codes.h, windows.h button codes,
 *      or NSEvent constants may appear).
 *   2. Convert with optics_window_pointer_button_index() to the ui index.
 *
 * Unknown/native-only buttons (X1/X2, buttonNumber ≥ 3, …) translate to
 * OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN and map to -1; backends must ignore those
 * events, as app_wayland.c does today.
 *
 * It is also the shared home for the scroll-channel classification
 * (below): pure, dependency-free, unit-testable headlessly
 * (tests/window/test_platform_input.c).
 */
#ifndef OPTICS_WINDOW_PLATFORM_INPUT_H
#define OPTICS_WINDOW_PLATFORM_INPUT_H

#include <optics/window/host.h>
#include <stdint.h>

/* Focus snapshots update levels without replaying shortcut presses. */
static inline void optics_window_set_key_level(optics_window_key_state *state, int key, bool down) {
    if (key <= 0 || key > OPTICS_WINDOW_KEY_F12)
        return;
    uint32_t *word = &state->down[key / 32];
    uint32_t bit = UINT32_C(1) << (key % 32);
    if (down)
        *word |= bit;
    else
        *word &= ~bit;
}

/* The event callback sees every edge before folding. At capacity keep
 * physical transitions ahead of repeats and releases ahead of presses.
 * Preserve the relative order of all surviving events. */
static inline void optics_window_fold_key(optics_window_key_event *keys, uint32_t *count,
                                          optics_window_key_state *state,
                                          optics_window_event_keyboard edge) {
    if (!edge.repeat)
        optics_window_set_key_level(state, edge.key, edge.pressed);
    if (*count == OPTICS_WINDOW_INPUT_MAX_KEYS) {
        state->overflowed = true;
        if (edge.repeat)
            return;
        uint32_t drop = *count;
        for (uint32_t i = 0; i < *count; ++i) {
            if (keys[i].repeat) {
                drop = i;
                break;
            }
            if (!edge.pressed && keys[i].pressed && (drop == *count || keys[i].key == edge.key))
                drop = i;
        }
        if (drop == *count)
            return;
        for (uint32_t i = drop + 1; i < *count; ++i)
            keys[i - 1] = keys[i];
        --*count;
    }
    keys[(*count)++] =
        (optics_window_key_event){.key = edge.key, .pressed = edge.pressed, .repeat = edge.repeat};
}

static inline void optics_window_clear_held_keys(optics_window_key_state *state, uint32_t *mods) {
    *state = (optics_window_key_state){.overflowed = state->overflowed};
    *mods = 0;
}

typedef enum optics_window_pointer_button : int32_t {
    OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN = -1,
    OPTICS_WINDOW_POINTER_BUTTON_LEFT = 0,
    OPTICS_WINDOW_POINTER_BUTTON_RIGHT,
    OPTICS_WINDOW_POINTER_BUTTON_MIDDLE,
} optics_window_pointer_button;

/* optics_window_input mouse index for `button`, or -1 when the button has no ui
 * slot (caller must drop the event). */
static inline int optics_window_pointer_button_index(optics_window_pointer_button button) {
    switch (button) {
    case OPTICS_WINDOW_POINTER_BUTTON_LEFT:
        return OPTICS_WINDOW_BUTTON_LEFT;
    case OPTICS_WINDOW_POINTER_BUTTON_RIGHT:
        return OPTICS_WINDOW_BUTTON_RIGHT;
    case OPTICS_WINDOW_POINTER_BUTTON_MIDDLE:
        return OPTICS_WINDOW_BUTTON_MIDDLE;
    case OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN:
    default:
        return -1;
    }
}

/* ------------------------------------------------------------------ */
/*  Scroll-channel classification                                      */
/* ------------------------------------------------------------------ */

/* A wheel notch, expressed on the continuous (scroll_pixels_*) channel,
 * matching the ui-side consumer convention (slider.c divides
 * scroll_pixels_y by 40; win32 routes sub-notch deltas at 40 px/notch).
 * Consumers that fold both channels into one distance can multiply wheel
 * steps by this constant. */
#define OPTICS_WINDOW_SCROLL_PIXELS_PER_NOTCH 40.0

/* Which optics_window_input channel a scroll delta belongs on (ADR-0036): wheel
 * steps (scroll_x/y — discrete notches, widgets scale them by their line
 * factor) or continuous pixels (scroll_pixels_x/y — touchpad finger
 * motion, widgets consume unscaled). */
typedef enum optics_window_scroll_channel : uint32_t {
    OPTICS_WINDOW_SCROLL_WHEEL_STEPS = 0,
    OPTICS_WINDOW_SCROLL_PIXELS,
} optics_window_scroll_channel;

/* True when `source` is a continuous/finger-driven axis source whose
 * deltas are pixel distances, not wheel notches. This is a policy
 * question every backend must answer the same way (Wayland axis_source,
 * Win32 high-resolution wheels, Cocoa hasPreciseScrollingDeltas), so it
 * lives here rather than being re-decided per backend. */
static inline bool optics_window_scroll_source_is_continuous(uint32_t source) {
    /* Mirrors the WL_POINTER_AXIS_SOURCE_* enum: 0 wheel, 1 finger, 2
     * continuous, 3 wheel tilt. Numeric on purpose — this header must
     * stay compilable where wayland-client headers are unavailable
     * (win32/cocoa backends, headless tests). */
    return source == 1     /* WL_POINTER_AXIS_SOURCE_FINGER      */
           || source == 2; /* WL_POINTER_AXIS_SOURCE_CONTINUOUS */
}

/* ------------------------------------------------------------------ */
/*  Scroll sign convention                                             */
/* ------------------------------------------------------------------ */

/* Direction contract for BOTH channels (ADR-0036 established the two
 * channels; this documents the sign they share): positive = the user's
 * gesture pushes content up (wheel rolled away from the palm / finger
 * moved up); negative = content moves up under a down gesture. ui
 * consumers pin the same convention (tests/ui/test_scroll.c,
 * test_slider.c): negative scroll_y scrolls the viewport DOWN the
 * document.
 *
 * Platform events arrive with the OPPOSITE sign on every backend this
 * wayland-first stack targets (wl_pointer.axis positive = physical
 * wheel-down; WM_MOUSEWHEEL positive = wheel rotated away = content
 * scrolls up — see each backend's caller for its exact note). The
 * inversion happens exactly once, at the platform boundary, through this
 * helper — never again downstream.
 *
 * `axis` is 0 for vertical, 1 for horizontal (the WL_POINTER_AXIS_*
 * values; passed numerically so the header stays wayland-free). */
/* Map one platform scroll delta to the ui convention (the sign contract
 * above). Used by backends whose platform sign differs from ui's
 * (Wayland inverts); backends whose deltas already match the ui
 * convention (Win32 vertical, Cocoa) pass their delta straight to
 * optics_window_scroll_accum_delta. */
static inline double optics_window_scroll_delta(double platform_delta) {
    return -platform_delta;
}

/* Apply an already-ui-space scroll delta to the accumulator channels
 * (axis 0 = vertical, 1 = horizontal). */
static inline void optics_window_scroll_accum_delta(double *steps_y, double *pixels_y,
                                                    double *steps_x, double *pixels_x,
                                                    uint32_t axis, double delta, bool continuous) {
    if (axis == 0) { /* WL_POINTER_AXIS_VERTICAL_SCROLL */
        if (continuous)
            *pixels_y += delta;
        else
            *steps_y += delta;
    } else { /* WL_POINTER_AXIS_HORIZONTAL_SCROLL */
        if (continuous)
            *pixels_x += delta;
        else
            *steps_x += delta;
    }
}

/* Platform-delta entry point: invert once, then apply. */
static inline void optics_window_scroll_accum(double *steps_y, double *pixels_y, double *steps_x,
                                              double *pixels_x, uint32_t axis, double delta,
                                              bool continuous) {
    optics_window_scroll_accum_delta(steps_y, pixels_y, steps_x, pixels_x, axis,
                                     optics_window_scroll_delta(delta), continuous);
}

#endif /* OPTICS_WINDOW_PLATFORM_INPUT_H */
