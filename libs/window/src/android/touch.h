/* Contact lifetime is keyed by ID, independent of the order in which
 * Android enumerates the current pointers in each motion event. */
#ifndef OPTICS_WINDOW_ANDROID_TOUCH_H
#define OPTICS_WINDOW_ANDROID_TOUCH_H

#include "input/event_internal.h"
#include "input/platform_input.h"

typedef struct android_contacts {
    optics_window_event_touch points[32];
    size_t count;
    bool emulate;
} android_contacts;

/* Losing focus can interrupt a batch before the UI sees its edges. Cancel
 * captures off-screen, including a queued UP, without replaying that batch
 * on resume. A second cancellation must preserve the pending release. */
static inline void android_discard_input(optics_window_accum *acc) {
    optics_window_accum cleared = {
        .cx = -1e9, .cy = -1e9, .pointer_kind = OPTICS_WINDOW_POINTER_TOUCH};
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; ++i)
        cleared.released[i] = acc->down[i] || acc->released[i];
    *acc = cleared;
}

static inline bool android_input_gesture(const optics_window_input *in) {
    for (uint32_t i = 0; i < in->key_count; ++i)
        if (in->keys[i].pressed && !in->keys[i].repeat)
            return true;
    return in->cursor.x >= 0 && in->cursor.x < in->display_size.x && in->cursor.y >= 0 &&
           in->cursor.y < in->display_size.y &&
           (in->mouse_pressed[OPTICS_WINDOW_BUTTON_LEFT] ||
            in->mouse_released[OPTICS_WINDOW_BUTTON_LEFT]);
}

static inline void android_touch_with_kind(android_contacts *contacts, optics_window_accum *acc,
                                           optics_window_event_touch point,
                                           optics_window_pointer_kind kind) {
    const bool down = point.phase == OPTICS_WINDOW_TOUCH_DOWN;
    const bool move = point.phase == OPTICS_WINDOW_TOUCH_MOVE;
    size_t i = 0;
    while (i < contacts->count && contacts->points[i].id != point.id)
        ++i;
    if (down) {
        if (i != contacts->count || i == sizeof contacts->points / sizeof contacts->points[0])
            return;
        ++contacts->count;
    } else {
        if (i == contacts->count)
            return;
        point.primary = contacts->points[i].primary;
    }
    if (down || move)
        contacts->points[i] = point;
    else
        contacts->points[i] = contacts->points[--contacts->count];

    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TOUCH, .touch = point};
    const bool pass = optics_window__event_seam_emit(&ev);
    if (!point.primary)
        return;
    if (down)
        contacts->emulate = pass;
    if (!contacts->emulate)
        return;
    if (move) {
        if (pass) {
            optics_window_emit_pointer_with_kind(acc, OPTICS_WINDOW_EVENT_POINTER_MOVE, ev.touch.x,
                                                 ev.touch.y, kind);
        }
        return;
    }
    /* A dropped UP must not leave the UI's pointer captured. */
    const bool cancel = !pass || point.phase == OPTICS_WINDOW_TOUCH_CANCEL;
    optics_window_emit_button_with_kind(acc,
                                        (optics_window_event_button){
                                            .x = cancel ? -1e9f : ev.touch.x,
                                            .y = cancel ? -1e9f : ev.touch.y,
                                            .button = OPTICS_WINDOW_BUTTON_LEFT,
                                            .pressed = down,
                                        },
                                        kind);
    if (cancel) {
        /* The pointer hook can drop the synthetic release or rewrite its
         * position. A cancelled contact still ends capture off-screen. */
        acc->cx = acc->cy = -1e9;
        acc->pointer_kind = kind;
        acc->released[OPTICS_WINDOW_BUTTON_LEFT] |= acc->down[OPTICS_WINDOW_BUTTON_LEFT];
        acc->down[OPTICS_WINDOW_BUTTON_LEFT] = false;
        acc->pressed[OPTICS_WINDOW_BUTTON_LEFT] = false;
    }
    if (!down)
        contacts->emulate = false;
}

static inline void android_touch(android_contacts *contacts, optics_window_accum *acc,
                                 optics_window_event_touch point) {
    android_touch_with_kind(contacts, acc, point, OPTICS_WINDOW_POINTER_TOUCH);
}

static inline void android_cancel_contacts(android_contacts *contacts, optics_window_accum *acc) {
    while (contacts->count) {
        optics_window_event_touch point = contacts->points[contacts->count - 1];
        point.phase = OPTICS_WINDOW_TOUCH_CANCEL;
        point.pressure = 0;
        android_touch(contacts, acc, point);
    }
}

#endif
