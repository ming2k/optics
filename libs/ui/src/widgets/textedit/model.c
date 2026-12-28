/* UTF-8 navigation and bounded edit history. No UI context or allocator. */
#include "model.h"
#include <string.h>

/* ------------------------------------------------------------------ */
/*  UTF-8 and word boundary helpers                                   */
/* ------------------------------------------------------------------ */

static inline bool is_utf8_continuation(unsigned char b) {
    return (b & 0xC0) == 0x80;
}

size_t optics_ui__edit_prev_char_boundary(const char *s, size_t pos) {
    if (pos == 0)
        return 0;
    pos--;
    while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
        pos--;
    return pos;
}

size_t optics_ui__edit_next_char_boundary(const char *s, size_t len, size_t pos) {
    if (pos >= len)
        return len;
    pos++;
    while (pos < len && is_utf8_continuation((unsigned char)s[pos]))
        pos++;
    return pos;
}

static inline bool is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           ((unsigned char)c >= 0x80);
}

size_t optics_ui__edit_prev_word_boundary(const char *s, size_t pos) {
    if (pos == 0)
        return 0;
    while (pos > 0 && (s[pos - 1] == ' ' || s[pos - 1] == '\t' || s[pos - 1] == '\n'))
        pos--;
    if (pos == 0)
        return 0;
    if (is_word_char(s[pos - 1])) {
        while (pos > 0 && is_word_char(s[pos - 1])) {
            pos--;
            while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
                pos--;
        }
    } else {
        while (pos > 0 && s[pos - 1] != ' ' && s[pos - 1] != '\t' && s[pos - 1] != '\n' &&
               !is_word_char(s[pos - 1])) {
            pos--;
            while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
                pos--;
        }
        if (pos > 0 && is_word_char(s[pos - 1])) {
            while (pos > 0 && is_word_char(s[pos - 1])) {
                pos--;
                while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
                    pos--;
            }
        }
    }
    return pos;
}

/* End of the word at or after `pos` (the Mac's Option+Right). */
size_t optics_ui__edit_next_word_end(const char *s, size_t len, size_t pos) {
    if (pos >= len)
        return len;
    while (pos < len && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n'))
        pos++;
    if (pos >= len)
        return len;
    if (is_word_char(s[pos])) {
        while (pos < len && is_word_char(s[pos])) {
            pos++;
            while (pos < len && is_utf8_continuation((unsigned char)s[pos]))
                pos++;
        }
    } else {
        while (pos < len && s[pos] != ' ' && s[pos] != '\t' && s[pos] != '\n' &&
               !is_word_char(s[pos])) {
            pos++;
            while (pos < len && is_utf8_continuation((unsigned char)s[pos]))
                pos++;
        }
        if (pos < len && is_word_char(s[pos])) {
            while (pos < len && is_word_char(s[pos])) {
                pos++;
                while (pos < len && is_utf8_continuation((unsigned char)s[pos]))
                    pos++;
            }
        }
    }
    return pos;
}

/* Start of the next word (Ctrl+Right on PC): the word's end plus the spaces
 * after it. */
size_t optics_ui__edit_next_word_boundary(const char *s, size_t len, size_t pos) {
    pos = optics_ui__edit_next_word_end(s, len, pos);
    while (pos < len && s[pos] == ' ')
        pos++;
    return pos;
}

void optics_ui__edit_word_boundaries_at(const char *s, size_t len, size_t pos, size_t *out_start,
                                        size_t *out_end) {
    if (len == 0) {
        *out_start = 0;
        *out_end = 0;
        return;
    }
    if (pos > len)
        pos = len;

    if (pos > 0 && (pos == len || s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n')) {
        if (is_word_char(s[pos - 1])) {
            pos--;
            while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
                pos--;
        }
    }

    if (pos < len && is_word_char(s[pos])) {
        size_t start = pos;
        while (start > 0 && is_word_char(s[start - 1])) {
            start--;
            while (start > 0 && is_utf8_continuation((unsigned char)s[start]))
                start--;
        }
        size_t end = pos;
        while (end < len && is_word_char(s[end])) {
            end++;
            while (end < len && is_utf8_continuation((unsigned char)s[end]))
                end++;
        }
        *out_start = start;
        *out_end = end;
    } else if (pos < len && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n')) {
        size_t start = pos;
        while (start > 0 && (s[start - 1] == ' ' || s[start - 1] == '\t'))
            start--;
        size_t end = pos;
        while (end < len && (s[end] == ' ' || s[end] == '\t'))
            end++;
        *out_start = start;
        *out_end = end;
    } else if (pos < len) {
        size_t start = pos;
        char punc = s[pos];
        while (start > 0 && s[start - 1] == punc)
            start--;
        size_t end = pos;
        while (end < len && s[end] == punc)
            end++;
        *out_start = start;
        *out_end = end;
    } else {
        *out_start = pos;
        *out_end = pos;
    }
}

static void undo_record_edit(const optics_ui_edit_buffer *edit, size_t pos, size_t del_len,
                             const char *ins_text, size_t ins_len, bool typing) {
    optics_ui_edit_model *ts = edit->model;
    const uint64_t now_ms = edit->now_ms;
    const uint32_t cursor_after = (uint32_t)(pos + ins_len);
    const bool coalesce = typing && del_len == 0 && ins_len == 1 && ins_text[0] != ' ' &&
                          ins_text[0] != '\n' && ins_text[0] != '\t';
    /* A new edit after undo discards the redo bytes too. Keep the new
     * edit separate even when it immediately follows earlier typing. */
    if (ts->undo.index < ts->undo.count) {
        ts->undo.pool_head = ts->undo.records[ts->undo.index].del_offset;
        ts->undo.count = ts->undo.index;
    } else if (coalesce && ts->undo.index > 0) {
        optics_ui_undo_record *top = &ts->undo.records[ts->undo.index - 1];
        if (top->can_coalesce && (now_ms - top->timestamp_ms < 1000) &&
            pos == top->pos + top->ins_len &&
            top->ins_offset + top->ins_len == ts->undo.pool_head &&
            ts->undo.pool_head < sizeof ts->undo.pool) {
            ts->undo.pool[ts->undo.pool_head++] = ins_text[0];
            top->ins_len++;
            top->cursor_after = cursor_after;
            top->timestamp_ms = now_ms;
            return;
        }
    }

    /* Both the old and new bytes must fit. A larger change still updates
     * the text but invalidates history on either side of the undo cursor. */
    const size_t capacity = sizeof ts->undo.pool;
    const bool oversized = del_len > capacity || ins_len > capacity - del_len;
    if (oversized || ts->undo.pool_head > capacity - del_len - ins_len) {
        ts->undo.pool_head = 0;
        ts->undo.count = 0;
        ts->undo.index = 0;
        if (oversized)
            return;
    }

    if (ts->undo.index >= OPTICS_UI_TEXTEDIT_UNDO_MAX) {
        memmove(&ts->undo.records[0], &ts->undo.records[1],
                (OPTICS_UI_TEXTEDIT_UNDO_MAX - 1) * sizeof(optics_ui_undo_record));
        ts->undo.index = OPTICS_UI_TEXTEDIT_UNDO_MAX - 1;
        ts->undo.count = OPTICS_UI_TEXTEDIT_UNDO_MAX - 1;
    }

    optics_ui_undo_record *r = &ts->undo.records[ts->undo.index];
    r->pos = (uint32_t)pos;
    r->del_len = (uint32_t)del_len;
    r->ins_len = (uint32_t)ins_len;
    r->cursor_before = ts->cursor;
    r->sel_before = ts->sel_anchor;
    r->cursor_after = cursor_after;
    r->timestamp_ms = now_ms;
    r->can_coalesce = coalesce;

    r->del_offset = ts->undo.pool_head;
    if (del_len > 0) {
        memcpy(&ts->undo.pool[ts->undo.pool_head], edit->bytes + pos, del_len);
        ts->undo.pool_head += (uint32_t)del_len;
    }

    r->ins_offset = ts->undo.pool_head;
    if (ins_len > 0 && ins_text) {
        memcpy(&ts->undo.pool[ts->undo.pool_head], ins_text, ins_len);
        ts->undo.pool_head += (uint32_t)ins_len;
    }

    ts->undo.index++;
    ts->undo.count = ts->undo.index;
}

static bool can_replace(const optics_ui_edit_buffer *edit, size_t lo, size_t hi, size_t bytes) {
    if (lo > hi || hi > edit->len)
        return false;
    size_t kept = edit->len - (hi - lo);
    return kept < edit->cap && bytes < edit->cap - kept && kept <= UINT32_MAX &&
           bytes <= UINT32_MAX - kept;
}

/* The replacement bytes come from the input event, clipboard or undo pool.
 * They never alias the caller's buffer. The move includes the terminator. */
static void replace_bytes(optics_ui_edit_buffer *edit, size_t lo, size_t hi, const char *text,
                          size_t bytes) {
    memmove(edit->bytes + lo + bytes, edit->bytes + hi, edit->len - hi + 1);
    if (bytes)
        memcpy(edit->bytes + lo, text, bytes);
    const size_t previous = edit->len;
    edit->len = previous - (hi - lo) + bytes;
    if (edit->password && edit->len < previous)
        memset(edit->bytes + edit->len + 1, 0, previous - edit->len);
}

static bool replace_range(optics_ui_edit_buffer *edit, size_t lo, size_t hi, const char *text,
                          size_t bytes, bool typing) {
    if (!can_replace(edit, lo, hi, bytes))
        return false;
    if (!edit->password)
        undo_record_edit(edit, lo, hi - lo, text, bytes, typing);
    replace_bytes(edit, lo, hi, text, bytes);
    edit->model->cursor = (uint32_t)(lo + bytes);
    sel_clear(edit->model);
    return true;
}

bool optics_ui__edit_insert(optics_ui_edit_buffer *edit, const char *text, size_t bytes,
                            bool typing) {
    const optics_ui_edit_model *ts = edit->model;
    const size_t lo = sel_active(ts) ? sel_lo(ts) : ts->cursor;
    const size_t hi = sel_active(ts) ? sel_hi(ts) : ts->cursor;
    return replace_range(edit, lo, hi, text, bytes, typing);
}

bool optics_ui__edit_delete(optics_ui_edit_buffer *edit, size_t lo, size_t hi) {
    return replace_range(edit, lo, hi, nullptr, 0, false);
}

bool optics_ui__edit_replace(optics_ui_edit_buffer *edit, size_t lo, size_t hi, const char *text) {
    return replace_range(edit, lo, hi, text, strlen(text), false);
}

bool optics_ui__edit_undo(optics_ui_edit_buffer *edit) {
    optics_ui_edit_model *ts = edit->model;
    if (edit->password || !ts->undo.index)
        return false;
    const optics_ui_undo_record *r = &ts->undo.records[ts->undo.index - 1];
    const size_t end = (size_t)r->pos + r->ins_len;
    if (!can_replace(edit, r->pos, end, r->del_len))
        return false;
    replace_bytes(edit, r->pos, end, &ts->undo.pool[r->del_offset], r->del_len);
    ts->cursor = r->cursor_before;
    ts->sel_anchor = r->sel_before;
    ts->undo.index--;
    return true;
}

bool optics_ui__edit_redo(optics_ui_edit_buffer *edit) {
    optics_ui_edit_model *ts = edit->model;
    if (edit->password || ts->undo.index >= ts->undo.count)
        return false;
    const optics_ui_undo_record *r = &ts->undo.records[ts->undo.index];
    const size_t end = (size_t)r->pos + r->del_len;
    if (!can_replace(edit, r->pos, end, r->ins_len))
        return false;
    replace_bytes(edit, r->pos, end, &ts->undo.pool[r->ins_offset], r->ins_len);
    ts->cursor = r->cursor_after;
    sel_clear(ts);
    ts->undo.index++;
    return true;
}
