/* event.c — the shared pre-fold event seam (ADR-0107).
 *
 * State is main-thread-only by construction: optics_window_run blocks the
 * calling thread and owns the only seam. See event_internal.h for the
 * contract and the pipeline the backends follow.
 */

#include "input/event_internal.h"

#include <stddef.h>

static optics_window_event_fn g_seam_fn;
static void *g_seam_user;
static uint64_t g_sequence;

void optics_window__event_seam_configure(optics_window_event_fn fn, void *user) {
    g_seam_fn = fn;
    g_seam_user = user;
    g_sequence = 0;
}

void optics_window__event_seam_clear(void) {
    g_seam_fn = nullptr;
    g_seam_user = nullptr;
}

[[nodiscard]] bool optics_window__event_seam_emit_with(optics_window_event_fn fn, void *user,
                                                       uint64_t *sequence,
                                                       optics_window_event *ev) {
    if (sequence)
        ev->sequence = ++(*sequence);

    /* No seam: deliver unconditionally at zero cost. */
    if (fn == nullptr)
        return true;

    /* Snapshot the undroppable flag before the callback: a host that
     * clears it mid-call cannot thereby make a lifecycle event droppable. */
    bool undroppable = (ev->flags & OPTICS_WINDOW_EVENT_F_UNDROPPABLE) != 0;

    optics_window_event_disposition disposition = fn(ev, user);

    if (undroppable)
        return true;
    return disposition == OPTICS_WINDOW_EVENT_PASS;
}

[[nodiscard]] bool optics_window__event_seam_emit(optics_window_event *ev) {
    return optics_window__event_seam_emit_with(g_seam_fn, g_seam_user, &g_sequence, ev);
}

/* Lifecycle events are observe-only (undroppable): window already applied
 * the platform state; the host may read them but the payload is not folded
 * back. */
void optics_window_emit_resize(uint32_t w, uint32_t h) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_RESIZE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .resize = {.width = w, .height = h}};
    (void)optics_window__event_seam_emit(&ev);
}
void optics_window_emit_scale(float scale) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_SCALE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .scale = {.scale = scale}};
    (void)optics_window__event_seam_emit(&ev);
}
void optics_window_emit_focus(bool focused) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_FOCUS,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE,
                              .focus = {.focused = focused}};
    (void)optics_window__event_seam_emit(&ev);
}
void optics_window_emit_close(void) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_CLOSE,
                              .flags = OPTICS_WINDOW_EVENT_F_UNDROPPABLE};
    (void)optics_window__event_seam_emit(&ev);
}
