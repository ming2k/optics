#ifndef OPTICS_WINDOW_PICKER_H
#define OPTICS_WINDOW_PICKER_H

#include <limits.h>
#include <optics/window/file_dialog.h>
#include <stdint.h>
#include <string.h>

/* Each URI owns its NUL. A multi-selection needs one more byte after the
 * last URI. Continue measuring after truncation so callers can size a retry. */
typedef struct picker_selection {
    const optics_window_file_dialog_opts *opts;
    size_t used;
    int count;
    bool multiple;
    bool invalid;
} picker_selection;

static inline bool picker_fits(const picker_selection *s, size_t bytes) {
    return s->multiple ? bytes < s->opts->out_cap : bytes <= s->opts->out_cap;
}

static inline void picker_append(picker_selection *s, const char *uri) {
    if (s->invalid || !uri || !*uri || s->count == INT_MAX || (!s->multiple && s->count)) {
        s->invalid = true;
        return;
    }
    const size_t len = strlen(uri) + 1;
    if (len > SIZE_MAX - s->used) {
        s->invalid = true;
        return;
    }
    if (picker_fits(s, s->used + len))
        memcpy(s->opts->out_path + s->used, uri, len);
    s->used += len;
    s->count++;
}

static inline int picker_finish(const picker_selection *s) {
    const optics_window_file_dialog_opts *opts = s->opts;
    if (s->invalid || !s->count)
        return OPTICS_WINDOW_PICK_UNAVAILABLE;
    if (s->multiple && opts->out_bytes_used)
        *opts->out_bytes_used = s->used;
    if (!picker_fits(s, s->used)) {
        if (opts->out_cap)
            opts->out_path[0] = '\0';
        return OPTICS_WINDOW_PICK_TRUNCATED;
    }
    if (s->multiple)
        opts->out_path[s->used] = '\0';
    return s->multiple ? s->count : 0;
}

#endif
