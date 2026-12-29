/* platform_input.h — platform-neutral input mapping and accumulation.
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
 * events.
 *
 * It is also the shared home for the scroll-channel classification
 * (below): pure, dependency-free, unit-testable headlessly
 * (libs/window/tests/input/test_platform_input.c).
 */
#ifndef OPTICS_WINDOW_PLATFORM_INPUT_H
#define OPTICS_WINDOW_PLATFORM_INPUT_H

#include <optics/window/host.h>
#include <stdint.h>

typedef struct optics_window_accum {
    double cx, cy; /* latest cursor, surface-local   */
    optics_window_pointer_kind pointer_kind;
    bool down[OPTICS_WINDOW_BUTTON_COUNT];    /* held state (persists)          */
    bool pressed[OPTICS_WINDOW_BUTTON_COUNT]; /* edges this frame               */
    bool released[OPTICS_WINDOW_BUTTON_COUNT];
    double scroll_x, scroll_y;               /* wheel steps (notches) this frame */
    double scroll_px_x, scroll_px_y;         /* continuous (touchpad) distance,
                                                logical px (see ADR-0036)      */
    uint32_t mods;                           /* level state (persists)         */
    char text[OPTICS_WINDOW_TEXT_MAX];       /* committed text this frame */
    char preedit[OPTICS_WINDOW_PREEDIT_MAX]; /* IME preedit string             */
    uint32_t preedit_cursor;                 /* caret byte offset in preedit   */
    uint32_t preedit_sel_lo;                 /* active clause, byte range      */
    uint32_t preedit_sel_hi;
    optics_window_key_event keys[OPTICS_WINDOW_INPUT_MAX_KEYS];
    uint32_t key_count;
    optics_window_key_state key_state;
} optics_window_accum;

/* The staging buffers feed optics_window_input by whole-buffer memcpy in
 * optics_window_input_drain; pin the sizes so a ui-side change fails at compile time
 * instead of over-reading the accumulator. */
static_assert(sizeof((optics_window_accum *)nullptr)->text ==
                  sizeof((optics_window_input *)nullptr)->text_utf8,
              "optics_window_accum.text must match optics_window_input.text_utf8");
static_assert(sizeof((optics_window_accum *)nullptr)->preedit ==
                  sizeof((optics_window_input *)nullptr)->preedit_utf8,
              "optics_window_accum.preedit must match optics_window_input.preedit_utf8");

/* Native callbacks deliver events in arrival order. Only values surviving
 * the host callback can enter the accumulator (ADR-0107). */
void optics_window_emit_pointer(optics_window_accum *acc, optics_window_event_type type, double x,
                                double y);
void optics_window_emit_pointer_with_kind(optics_window_accum *acc, optics_window_event_type type,
                                          double x, double y, optics_window_pointer_kind kind);
void optics_window_emit_button(optics_window_accum *acc, optics_window_event_button button);
void optics_window_emit_button_with_kind(optics_window_accum *acc,
                                         optics_window_event_button button,
                                         optics_window_pointer_kind kind);
void optics_window_emit_scroll(optics_window_accum *acc, double dx, double dy, bool continuous);
void optics_window_emit_key(optics_window_accum *acc, int key, bool pressed, bool repeat);
void optics_window_emit_modifiers(optics_window_accum *acc, uint32_t mods);
void optics_window_emit_text(optics_window_accum *acc, const char *utf8, size_t len);
void optics_window_emit_preedit(optics_window_accum *acc, optics_window_event_preedit preedit);

/* Motion coalescing distinguishes discrete input from a held button or a
 * change of pointer position. The activity check updates the last position. */
[[nodiscard]] bool optics_window_input_discrete(const optics_window_accum *acc);
[[nodiscard]] bool optics_window_input_active(const optics_window_accum *acc, double *last_x,
                                              double *last_y);
void optics_window_input_drain(optics_window_accum *acc, optics_window_input *in,
                               optics_gfx_point display_size, float dt);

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
