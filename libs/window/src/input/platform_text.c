/* platform_text.c — shared UTF-8 helpers. See platform_text.h. */

#include "input/platform_text.h"

#include <stdlib.h>
#include <string.h>

size_t optics_window_utf8_floor_boundary(const char *s, size_t len, size_t cap) {
    if (len <= cap)
        return len;
    size_t n = cap;
    /* s[n] is a continuation byte: back off to the sequence start. */
    while (n > 0 && (s[n] & 0xC0) == 0x80)
        n--;
    return n;
}

size_t optics_window_utf8_append(char *dst, size_t cap, const char *src, size_t n) {
    size_t used = strlen(dst);
    if (used >= cap - 1)
        return 0;
    size_t room = cap - 1 - used;
    n = optics_window_utf8_floor_boundary(src, n, room);
    memcpy(dst + used, src, n);
    dst[used + n] = '\0';
    return n;
}

void optics_window_utf8_copy(char *dst, size_t cap, const char *src) {
    dst[0] = '\0';
    if (src)
        optics_window_utf8_append(dst, cap, src, strlen(src));
}

bool optics_window_text_memento_update(char **saved, size_t *saved_len, uint32_t *saved_cursor,
                                       const char *text, size_t len, uint32_t cursor) {
    /* A NULL memento means "nothing reported yet" (fresh session, or
     * cleared on session end): the report is always due, empty or not. */
    if (*saved && *saved_len == len && *saved_cursor == cursor &&
        (len == 0 || memcmp(*saved, text, len) == 0))
        return false; /* identical to the last report: nothing to send */
    char *copy = realloc(*saved, len ? len : 1);
    if (!copy)
        return true; /* report anyway; retry the copy on the next change */
    if (len)
        memcpy(copy, text, len);
    *saved = copy;
    *saved_len = len;
    *saved_cursor = cursor;
    return true;
}

void optics_window_text_memento_clear(char **saved, size_t *saved_len, uint32_t *saved_cursor) {
    free(*saved);
    *saved = nullptr;
    *saved_len = 0;
    *saved_cursor = 0;
}

bool optics_window_cp_is_text(uint32_t cp) {
    /* C0 controls and DEL never travel as committed text; the key event
     * carries the intent instead (OPTICS_WINDOW_KEY_RETURN / _BACKSPACE / _DELETE).
     * See the header comment for why 0x7f must not fall through the
     * plain >= 0x20 test. */
    return cp >= 0x20 && cp != 0x7f;
}

size_t optics_window_encode_text_cp(uint32_t cp, char out[4]) {
    if (!optics_window_cp_is_text(cp) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        return 0;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}
