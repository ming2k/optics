#ifndef OPTICS_WINDOW_ANDROID_IME_EDIT_H
#define OPTICS_WINDOW_ANDROID_IME_EDIT_H

#include "input/event_internal.h"
#include "input/platform_input.h"
#include "input/platform_text.h"
#include <string.h>

/* An InputConnection batch is atomic up to the host's bounded text slot.
 * Long commits continue on UTF-8 boundaries. Delete once before the first
 * fragment and publish the resulting selection only after the last one. */
typedef struct android_ime_edit {
    struct android_ime_edit *next;
    uint64_t session;
    uint32_t revision;
    uint32_t before, after, cursor, anchor;
    uint32_t length, consumed, preedit_cursor;
    int key;
    bool selection;
    char bytes[]; /* commit NUL, then preedit NUL */
} android_ime_edit;

static inline bool android_ime_apply(android_ime_edit *e, optics_window_accum *acc,
                                     optics_window_input *in, uint64_t field_id) {
    /* The shared seam has already drained. Keep hardware input ordered and
     * never overwrite an occupied text or key slot. */
    if (in->key_count || in->text_utf8[0])
        return false;
    in->ime_field_id = field_id;
    if (!e->consumed && (e->before || e->after)) {
        optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_IME_DELETE,
                                  .ime_delete = {.before = e->before, .after = e->after}};
        if (optics_window__event_seam_emit(&ev)) {
            in->ime_delete_before = ev.ime_delete.before;
            in->ime_delete_after = ev.ime_delete.after;
        } else {
            e->selection = false;
        }
    }
    if (e->consumed < e->length) {
        char *start = e->bytes + e->consumed;
        size_t n = optics_window_utf8_floor_boundary(start, e->length - e->consumed,
                                                     sizeof in->text_utf8 - 1);
        char tail = start[n];
        start[n] = '\0';
        optics_window_emit_text(acc, start, n);
        if (strcmp(start, acc->text) != 0)
            e->selection = false;
        start[n] = tail;
        memcpy(in->text_utf8, acc->text, sizeof in->text_utf8);
        memset(acc->text, 0, sizeof acc->text);
        e->consumed += (uint32_t)n;
    }
    const bool done = e->consumed == e->length;
    char *preedit = e->bytes + e->length + 1;
    const size_t length = done ? optics_window_utf8_floor_boundary(preedit, strlen(preedit),
                                                                   sizeof in->preedit_utf8 - 1)
                               : 0;
    if (length || acc->preedit[0]) {
        if (done)
            preedit[length] = '\0';
        const uint32_t cursor =
            (uint32_t)optics_window_utf8_floor_boundary(preedit, length, e->preedit_cursor);
        optics_window_emit_preedit(acc, (optics_window_event_preedit){.utf8 = done ? preedit : "",
                                                                      .cursor = cursor,
                                                                      .sel_hi = (uint32_t)length});
        memcpy(in->preedit_utf8, acc->preedit, sizeof in->preedit_utf8);
        in->preedit_cursor = acc->preedit_cursor;
        in->preedit_sel_lo = acc->preedit_sel_lo;
        in->preedit_sel_hi = acc->preedit_sel_hi;
    }
    if (done && e->selection) {
        in->ime_selection = true;
        in->ime_cursor = e->cursor;
        in->ime_anchor = e->anchor;
    }
    if (done && e->key) {
        optics_window_emit_key(acc, e->key, true, false);
        optics_window_emit_key(acc, e->key, false, false);
        memcpy(in->keys, acc->keys, acc->key_count * sizeof *acc->keys);
        in->key_count = acc->key_count;
        in->key_state = acc->key_state;
        acc->key_count = 0;
    }
    return done;
}

#endif /* OPTICS_WINDOW_ANDROID_IME_EDIT_H */
