/* Pre-fold events shared by the native window backends (ADR-0107). */
#include "input/platform_input.h"
#include "input/event_internal.h"
#include "input/platform_text.h"

#include <string.h>

void optics_window_emit_pointer_with_kind(optics_window_accum *acc, optics_window_event_type type,
                                          double x, double y, optics_window_pointer_kind kind) {
    optics_window_event ev = {.type = type, .pointer = {.x = (float)x, .y = (float)y}};
    if (!optics_window__event_seam_emit(&ev))
        return;
    acc->cx = ev.pointer.x;
    acc->cy = ev.pointer.y;
    acc->pointer_kind = kind;
}

void optics_window_emit_pointer(optics_window_accum *acc, optics_window_event_type type, double x,
                                double y) {
    optics_window_emit_pointer_with_kind(acc, type, x, y, OPTICS_WINDOW_POINTER_MOUSE);
}

void optics_window_emit_button_with_kind(optics_window_accum *acc,
                                         optics_window_event_button button,
                                         optics_window_pointer_kind kind) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_POINTER_BUTTON, .button = button};
    if (!optics_window__event_seam_emit(&ev))
        return;
    int i = ev.button.button;
    if (i < 0 || i >= OPTICS_WINDOW_BUTTON_COUNT)
        return;
    acc->cx = ev.button.x;
    acc->cy = ev.button.y;
    acc->pointer_kind = kind;
    bool d = ev.button.pressed;
    if (d && !acc->down[i])
        acc->pressed[i] = true;
    if (!d && acc->down[i])
        acc->released[i] = true;
    acc->down[i] = d;
}

void optics_window_emit_button(optics_window_accum *acc, optics_window_event_button button) {
    optics_window_emit_button_with_kind(acc, button, OPTICS_WINDOW_POINTER_MOUSE);
}

void optics_window_emit_scroll(optics_window_accum *acc, double dx, double dy, bool continuous) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_SCROLL,
        .scroll = {.dx = (float)dx, .dy = (float)dy, .continuous = continuous}};
    if (!optics_window__event_seam_emit(&ev))
        return;
    if (ev.scroll.dx != 0.0f)
        optics_window_scroll_accum_delta(&acc->scroll_y, &acc->scroll_px_y, &acc->scroll_x,
                                         &acc->scroll_px_x, 1, (double)ev.scroll.dx,
                                         ev.scroll.continuous);
    if (ev.scroll.dy != 0.0f)
        optics_window_scroll_accum_delta(&acc->scroll_y, &acc->scroll_px_y, &acc->scroll_x,
                                         &acc->scroll_px_x, 0, (double)ev.scroll.dy,
                                         ev.scroll.continuous);
}

void optics_window_emit_key(optics_window_accum *acc, int key, bool pressed, bool repeat) {
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_KEY,
        .keyboard = {.key = key, .pressed = pressed, .repeat = repeat, .mods = acc->mods}};
    if (!optics_window__event_seam_emit(&ev))
        return;
    if (ev.keyboard.key != 0)
        optics_window_fold_key(acc->keys, &acc->key_count, &acc->key_state, ev.keyboard);
}

void optics_window_emit_modifiers(optics_window_accum *acc, uint32_t mods) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_MODIFIERS, .modifiers = {.mods = mods}};
    if (!optics_window__event_seam_emit(&ev))
        return;
    acc->mods = ev.modifiers.mods;
}

void optics_window_emit_text(optics_window_accum *acc, const char *utf8, size_t n) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_TEXT_COMMIT,
                              .text = {.utf8 = utf8, .len = n}};
    if (!optics_window__event_seam_emit(&ev))
        return;
    if (ev.text.utf8 && ev.text.len)
        optics_window_utf8_append(acc->text, sizeof acc->text, ev.text.utf8, ev.text.len);
}

void optics_window_emit_preedit(optics_window_accum *acc, optics_window_event_preedit preedit) {
    preedit.len = preedit.utf8 ? strlen(preedit.utf8) : 0;
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_PREEDIT, .preedit = preedit};
    if (!optics_window__event_seam_emit(&ev))
        return;
    if (ev.preedit.utf8 && ev.preedit.utf8[0]) {
        optics_window_utf8_copy(acc->preedit, sizeof acc->preedit, ev.preedit.utf8);
        uint32_t alen = (uint32_t)strlen(acc->preedit);
        acc->preedit_cursor = ev.preedit.cursor > alen ? alen : ev.preedit.cursor;
        acc->preedit_sel_lo = ev.preedit.sel_lo > alen ? alen : ev.preedit.sel_lo;
        acc->preedit_sel_hi = ev.preedit.sel_hi > alen ? alen : ev.preedit.sel_hi;
    } else {
        acc->preedit[0] = '\0';
        acc->preedit_cursor = 0;
        acc->preedit_sel_lo = acc->preedit_sel_hi = 0;
    }
}

/* Copy this frame's edges and retain held state and the IME composition
 * for subsequent frames. Backends append protocol-specific data afterwards. */
void optics_window_input_drain(optics_window_accum *acc, optics_window_input *in,
                               optics_gfx_point display_size, float dt) {
    memset(in, 0, sizeof *in);
    in->cursor = (optics_gfx_point){(float)acc->cx, (float)acc->cy};
    in->pointer_kind = acc->pointer_kind;
    in->display_size = display_size;
    in->dt_seconds = dt;
    in->mods = acc->mods;
    in->scroll_x = (float)acc->scroll_x;
    in->scroll_y = (float)acc->scroll_y;
    in->scroll_pixels_x = (float)acc->scroll_px_x;
    in->scroll_pixels_y = (float)acc->scroll_px_y;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++) {
        in->mouse_down[i] = acc->down[i];
        in->mouse_pressed[i] = acc->pressed[i];
        in->mouse_released[i] = acc->released[i];
    }
    memcpy(in->text_utf8, acc->text, sizeof in->text_utf8);
    memcpy(in->preedit_utf8, acc->preedit, sizeof in->preedit_utf8);
    in->preedit_cursor = acc->preedit_cursor;
    in->preedit_sel_lo = acc->preedit_sel_lo;
    in->preedit_sel_hi = acc->preedit_sel_hi;
    in->key_state = acc->key_state;
    acc->key_state.overflowed = false;
    in->key_count = acc->key_count;
    for (uint32_t i = 0; i < acc->key_count; i++)
        in->keys[i] = acc->keys[i];
    /* clear per-frame edges; keep level state (down/cursor/mods/preedit) */
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        acc->pressed[i] = acc->released[i] = false;
    /* Touch contacts do not hover after release: once the release edge has
     * been delivered to resolve click activation, park the synthetic pointer
     * off-screen so the next frame has no residual hover state (ADR-0230). */
    if (acc->pointer_kind == OPTICS_WINDOW_POINTER_TOUCH && !acc->down[OPTICS_WINDOW_BUTTON_LEFT]) {
        acc->cx = -1e9;
        acc->cy = -1e9;
    }
    acc->scroll_x = acc->scroll_y = 0.0;
    acc->scroll_px_x = acc->scroll_px_y = 0.0;
    acc->key_count = 0;
    acc->text[0] = '\0';
}

bool optics_window_input_discrete(const optics_window_accum *acc) {
    if (acc->key_count != 0 || acc->text[0] != '\0' || acc->preedit[0] != '\0' ||
        acc->scroll_x != 0.0 || acc->scroll_y != 0.0 || acc->scroll_px_x != 0.0 ||
        acc->scroll_px_y != 0.0)
        return true;
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++) {
        if (acc->pressed[i] || acc->released[i])
            return true;
    }
    return false;
}

bool optics_window_input_active(const optics_window_accum *acc, double *pcx, double *pcy) {
    bool moved = (acc->cx != *pcx) || (acc->cy != *pcy);
    *pcx = acc->cx;
    *pcy = acc->cy;
    bool edge = optics_window_input_discrete(acc);
    for (int i = 0; i < OPTICS_WINDOW_BUTTON_COUNT; i++)
        edge = edge || acc->down[i];
    return moved || edge;
}
