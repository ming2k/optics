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

/* wl_pointer v5 pairs each optional axis_discrete with the next axis
 * event of that orientation. The two orientations may interleave. */
typedef struct wp_scroll_frame {
    uint32_t source;
    int32_t steps[2];
    bool has_steps[2];
} wp_scroll_frame;

static inline void wp_scroll_discrete(wp_scroll_frame *frame, uint32_t axis, int32_t steps) {
    if (axis < 2) {
        frame->steps[axis] = steps;
        frame->has_steps[axis] = true;
    }
}

static inline double wp_scroll_take(wp_scroll_frame *frame, uint32_t axis, double distance,
                                    bool continuous) {
    if (axis >= 2)
        return 0.0;
    bool discrete = frame->has_steps[axis];
    frame->has_steps[axis] = false;
    if (continuous)
        return distance;
    /* Without explicit steps, wheels typically send 10 units per notch. */
    return discrete ? frame->steps[axis] : distance / 10.0;
}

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

/* Invert Wayland's positive-down delta once before the host event seam.
 * Win32 vertical and Cocoa already use the UI sign convention. */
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

#endif /* OPTICS_WINDOW_PLATFORM_INPUT_H */
