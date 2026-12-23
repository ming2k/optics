/* textedit.c — unified single-line and multi-line text input widget (ADR-0082). */

#include "../internal.h"
#include <math.h>
#include <string.h>

#define OPTICS_UI_TEXTEDIT_LINE_HEIGHT 1.4f
#define OPTICS_UI_TEXTEDIT_CARET_W 1.0f

/* ------------------------------------------------------------------ */
/*  UTF-8 and word boundary helpers                                   */
/* ------------------------------------------------------------------ */

static inline bool is_utf8_continuation(unsigned char b) {
    return (b & 0xC0) == 0x80;
}

static size_t prev_char_boundary(const char *s, size_t pos) {
    if (pos == 0)
        return 0;
    pos--;
    while (pos > 0 && is_utf8_continuation((unsigned char)s[pos]))
        pos--;
    return pos;
}

static size_t next_char_boundary(const char *s, size_t len, size_t pos) {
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

static size_t prev_word_boundary(const char *s, size_t pos) {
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
static size_t next_word_end(const char *s, size_t len, size_t pos) {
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
static size_t next_word_boundary(const char *s, size_t len, size_t pos) {
    pos = next_word_end(s, len, pos);
    while (pos < len && s[pos] == ' ')
        pos++;
    return pos;
}

static void word_boundaries_at(const char *s, size_t len, size_t pos, size_t *out_start,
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

#if defined(_WIN32)
#include <windows.h>
static inline uint64_t textedit_now_ms(void) {
    return (uint64_t)GetTickCount64();
}
#else
#include <time.h>
static inline uint64_t textedit_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}
#endif

/* ------------------------------------------------------------------ */
/*  State & persistent tracking                                       */
/* ------------------------------------------------------------------ */

#define OPTICS_UI_TEXTEDIT_UNDO_MAX 32
#define OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE 4096

typedef struct optics_ui_undo_record {
    uint32_t pos;
    uint32_t del_len;
    uint32_t ins_len;
    uint32_t del_offset;
    uint32_t ins_offset;
    uint32_t cursor_before;
    uint32_t sel_before;
    uint32_t cursor_after;
    uint32_t sel_after;
    uint64_t timestamp_ms;
    bool can_coalesce;
} optics_ui_undo_record;

typedef struct optics_ui_undo_stack {
    optics_ui_undo_record records[OPTICS_UI_TEXTEDIT_UNDO_MAX];
    char pool[OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE];
    uint32_t pool_head;
    uint32_t count;
    uint32_t index;
} optics_ui_undo_stack;

typedef struct optics_ui_textedit_state {
    uint32_t cursor;
    uint32_t sel_anchor;
    /* Viewport scroll in content space (ADR-0185): the content offset that
     * keeps the caret inside the clipped viewport. Zero while unfocused. */
    float scroll_x;
    float scroll_y;
    bool dragging;
    bool select_all_seeded;
    /* Focus last frame: losing focus drops the selection (blur transition
     * only, so a selection set programmatically before focusing survives). */
    bool was_focused;

    uint64_t last_click_ms;
    float last_click_x;
    float last_click_y;
    int click_count;
    bool word_select_mode;
    bool line_select_mode;
    uint32_t sel_pivot_lo;
    uint32_t sel_pivot_hi;

    optics_ui_undo_stack undo;
} optics_ui_textedit_state;

static inline bool sel_active(const optics_ui_textedit_state *ts) {
    return ts->sel_anchor != UINT32_MAX && ts->sel_anchor != ts->cursor;
}

static inline uint32_t sel_lo(const optics_ui_textedit_state *ts) {
    return ts->sel_anchor < ts->cursor ? ts->sel_anchor : ts->cursor;
}

static inline uint32_t sel_hi(const optics_ui_textedit_state *ts) {
    return ts->sel_anchor > ts->cursor ? ts->sel_anchor : ts->cursor;
}

static inline void sel_clear(optics_ui_textedit_state *ts) {
    ts->sel_anchor = UINT32_MAX;
}

/* ------------------------------------------------------------------ */
/*  Buffer mutation helpers                                           */
/* ------------------------------------------------------------------ */

static void delete_range(char *buf, size_t *len, size_t lo, size_t hi) {
    if (lo >= hi || hi > *len)
        return;
    memmove(buf + lo, buf + hi, *len - hi + 1);
    *len -= (hi - lo);
}

static bool insert_text(char *buf, size_t *len, size_t cap, size_t pos, const char *ins,
                        size_t ins_len) {
    if (*len + ins_len >= cap)
        return false;
    memmove(buf + pos + ins_len, buf + pos, *len - pos + 1);
    memcpy(buf + pos, ins, ins_len);
    *len += ins_len;
    return true;
}

static void undo_record_edit(optics_ui_textedit_state *ts, const char *buf, size_t pos,
                             size_t del_len, const char *ins_text, size_t ins_len,
                             uint32_t cursor_before, uint32_t sel_before, uint32_t cursor_after,
                             uint32_t sel_after, uint64_t now_ms, bool typing) {
    if (ts->undo.index < ts->undo.count) {
        ts->undo.count = ts->undo.index;
    }

    if (typing && ts->undo.index > 0) {
        optics_ui_undo_record *top = &ts->undo.records[ts->undo.index - 1];
        if (top->can_coalesce && (now_ms - top->timestamp_ms < 1000) && del_len == 0 &&
            ins_len == 1 && ins_text && ins_text[0] != ' ' && ins_text[0] != '\n' &&
            ins_text[0] != '\t' && pos == top->pos + top->ins_len &&
            top->ins_offset + top->ins_len == ts->undo.pool_head &&
            ts->undo.pool_head < OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE) {
            ts->undo.pool[ts->undo.pool_head++] = ins_text[0];
            top->ins_len++;
            top->cursor_after = cursor_after;
            top->sel_after = sel_after;
            top->timestamp_ms = now_ms;
            return;
        }
    }

    if (ts->undo.pool_head + del_len + ins_len > OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE) {
        ts->undo.pool_head = 0;
        ts->undo.count = 0;
        ts->undo.index = 0;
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
    r->cursor_before = cursor_before;
    r->sel_before = sel_before;
    r->cursor_after = cursor_after;
    r->sel_after = sel_after;
    r->timestamp_ms = now_ms;
    r->can_coalesce = typing && (del_len == 0) && (ins_len == 1) && ins_text &&
                      (ins_text[0] != ' ') && (ins_text[0] != '\n') && (ins_text[0] != '\t');

    r->del_offset = ts->undo.pool_head;
    if (del_len > 0) {
        memcpy(&ts->undo.pool[ts->undo.pool_head], buf + pos, del_len);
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

static bool undo_apply(optics_ui_textedit_state *ts, char *buf, size_t *len, size_t buf_cap) {
    if (ts->undo.index == 0)
        return false;

    ts->undo.index--;
    const optics_ui_undo_record *r = &ts->undo.records[ts->undo.index];
    if (r->pos + r->ins_len > *len)
        return false;

    if (*len - r->ins_len + r->del_len >= buf_cap)
        return false;

    delete_range(buf, len, r->pos, r->pos + r->ins_len);
    if (r->del_len > 0) {
        insert_text(buf, len, buf_cap, r->pos, &ts->undo.pool[r->del_offset], r->del_len);
    }
    ts->cursor = r->cursor_before;
    ts->sel_anchor = r->sel_before;
    return true;
}

static bool redo_apply(optics_ui_textedit_state *ts, char *buf, size_t *len, size_t buf_cap) {
    if (ts->undo.index >= ts->undo.count)
        return false;

    const optics_ui_undo_record *r = &ts->undo.records[ts->undo.index];
    ts->undo.index++;
    if (r->pos + r->del_len > *len)
        return false;

    if (*len - r->del_len + r->ins_len >= buf_cap)
        return false;

    delete_range(buf, len, r->pos, r->pos + r->del_len);
    if (r->ins_len > 0) {
        insert_text(buf, len, buf_cap, r->pos, &ts->undo.pool[r->ins_offset], r->ins_len);
    }
    ts->cursor = r->cursor_after;
    ts->sel_anchor = r->sel_after;
    return true;
}

static bool textedit_replace_range(optics_ui_textedit_state *ts, char *buf, size_t *len,
                                   size_t buf_cap, size_t lo, size_t hi, const char *ins,
                                   size_t ins_len, uint32_t cursor_after, uint32_t sel_after,
                                   uint64_t now_ms, bool typing) {
    uint32_t cursor_before = ts->cursor;
    uint32_t sel_before = ts->sel_anchor;
    size_t del_len = (hi > lo) ? (hi - lo) : 0;

    if (*len - del_len + ins_len >= buf_cap)
        return false;

    undo_record_edit(ts, buf, lo, del_len, ins, ins_len, cursor_before, sel_before, cursor_after,
                     sel_after, now_ms, typing);

    if (del_len > 0) {
        delete_range(buf, len, lo, hi);
    }
    if (ins_len > 0 && ins) {
        insert_text(buf, len, buf_cap, lo, ins, ins_len);
    }

    ts->cursor = cursor_after;
    ts->sel_anchor = sel_after;
    return true;
}

/* ------------------------------------------------------------------ */
/*  Multi-line line layout helpers                                    */
/* ------------------------------------------------------------------ */

/* ADR-0186 stage 2b: the paragraph engine is the only line authority.
 * These helpers are caret mapping (x <-> byte on one line), not layout. */

static optics_text_style te_style(optics_ui *ui, float font_size) {
    return (optics_text_style){
        .size_px = font_size, .weight = 0.0f, .family = (optics_text_family)ui->text_family};
}

static float te_x_for_byte(optics_ui *ui, const char *str, size_t len, size_t byte,
                           float font_size) {
    if (!str || len == 0)
        return 0.0f;
    const optics_text_style st = te_style(ui, font_size);
    return optics_text_x_for_byte(
        ui->text,
        &(optics_text_x_for_byte_opts){.utf8 = str, .len = len, .byte = byte, .style = &st});
}

static size_t te_byte_for_x(optics_ui *ui, const char *str, size_t len, float x, float font_size) {
    if (!str || len == 0)
        return 0;
    const optics_text_style st = te_style(ui, font_size);
    return optics_text_byte_for_x(
        ui->text,
        &(optics_text_byte_for_x_opts){.utf8 = str, .len = len, .local_x = x, .style = &st});
}

/* Lay out `text` as a paragraph: hard breaks plus soft wrap at `max_width`.
 * A trailing '\n' gets the empty last line an editor must show (the
 * paragraph engine deliberately does not invent one). */
/* Returns the TOTAL visual line count (which may exceed `cap`); at most
 * `cap` entries are written. Pass cap == 0 to count without storing. */
static uint32_t te_layout(optics_ui *ui, const optics_text_style *style, const char *text,
                          size_t len, float max_width, float line_height, optics_text_line *lines,
                          uint32_t cap, float *out_w, float *out_h) {
    *out_w = 0.0f;
    *out_h = 0.0f;
    if (!text || len == 0)
        return 0;
    optics_text_paragraph para = {};
    optics_text_paragraph_layout_opts o = {
        .paragraph = {.utf8 = text,
                      .len = len,
                      .style = style,
                      .max_width = max_width,
                      .line_height = line_height,
                      .align = OPTICS_TEXT_ALIGN_START},
        .lines = lines,
        .line_capacity = cap,
    };
    if (optics_text_paragraph_layout(ui->text, &o, &para) != OPTICS_GFX_OK)
        return 0;
    uint32_t n = para.total_lines;
    *out_w = para.width;
    *out_h = para.height;
    if (text[len - 1] == '\n') {
        if (n < cap) {
            lines[n] = (optics_text_line){
                .byte_start = len, .byte_end = len, .y = para.height, .height = line_height};
        }
        n++;
        *out_h = para.height + line_height;
    }
    return n;
}

/* Index of the line that owns byte `pos` (the line before a hard break owns
 * the break byte, matching a caret placed just before Return). */
static uint32_t te_line_of_byte(const optics_text_line *lines, uint32_t count, size_t pos) {
    uint32_t i = 0;
    while (i + 1 < count && lines[i + 1].byte_start <= pos)
        i++;
    return i;
}

/* Start / end byte of the visual line holding `pos`; with no line table
 * (single-line field) the line is the whole buffer. */
static size_t te_line_start(const optics_text_line *lines, uint32_t count, size_t pos) {
    return count ? lines[te_line_of_byte(lines, count, pos)].byte_start : 0;
}

static size_t te_line_end(const optics_text_line *lines, uint32_t count, size_t pos, size_t len) {
    return count ? lines[te_line_of_byte(lines, count, pos)].byte_end : len;
}

/* Point -> byte offset in the buffer, using the paragraph's visual lines. */
static uint32_t te_hit(optics_ui *ui, const char *buf, size_t len, const optics_text_line *lines,
                       uint32_t count, float local_x, float local_y, float line_height,
                       float font_size) {
    if (count == 0)
        return 0;
    int li = (int)floorf(local_y / line_height);
    if (li < 0)
        li = 0;
    if ((uint32_t)li >= count)
        li = (int)count - 1;
    const optics_text_line *L = &lines[li];
    const size_t start = L->byte_start <= len ? L->byte_start : len;
    const size_t end = L->byte_end <= len ? L->byte_end : len;
    const size_t llen = end > start ? end - start : 0;
    return (uint32_t)(start + te_byte_for_x(ui, buf + start, llen, local_x - L->x, font_size));
}

/* One axis of the caret-follow scroll: the smallest move of `scroll` that
 * brings [lo, hi) inside a `view`-long window, clamped so the window never
 * runs past either end of a content `extent` long. */
static float scroll_follow(float scroll, float lo, float hi, float view, float extent) {
    if (hi > scroll + view)
        scroll = hi - view;
    if (lo < scroll)
        scroll = lo;
    const float max = extent > view ? extent - view : 0.0f;
    return scroll < 0.0f ? 0.0f : (scroll > max ? max : scroll);
}

/* ------------------------------------------------------------------ */
/*  Main optics_ui_textedit widget                                         */
/* ------------------------------------------------------------------ */

optics_ui_response optics_ui_textedit(optics_ui *ui, const optics_ui_textedit_opts *opts) {
    optics_ui_textedit_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    const optics_ui_theme *t = &ui->theme;
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    bool error = ui->next_error || opts->box.error;
    const char *placeholder = opts->placeholder;
    ui->next_disabled = false;
    ui->next_error = false;
    ui->next_placeholder = nullptr;
    optics_ui_style eff = optics_ui__style_effective(ui);
    float font_size = optics_ui__style_font_size(ui, &eff, t);
    float padding = optics_ui__style_padding(&eff, t);

    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, nullptr, "textedit");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    char *buf = opts->buf;
    size_t buf_cap = opts->cap;
    bool multiline = opts->multiline;

    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts)
        return (optics_ui_response){};

    if (buf && buf_cap > 0)
        buf[buf_cap - 1] = '\0';
    size_t len = buf ? strlen(buf) : 0;
    if (ts->cursor > len)
        ts->cursor = (uint32_t)len;
    if (ts->sel_anchor != UINT32_MAX && ts->sel_anchor > len)
        ts->sel_anchor = (uint32_t)len;

    optics_ui_text_metrics fm = optics_ui__text_measure(ui, "Ag", font_size, 0.0f);
    float line_h = fm.height > 0.0f ? fm.height : font_size;
    float line_height = line_h * OPTICS_UI_TEXTEDIT_LINE_HEIGHT;
    uint32_t rows = opts->rows > 0 ? opts->rows : (multiline ? 4 : 1);
    float min_h = multiline ? (float)rows * line_height : 0.0f;

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);

    /* Text cursor hint on hover or drag */
    if (!disabled) {
        optics_ui__node_set_cursor(n, OPTICS_UI_CURSOR_TEXT);
        if (ts->dragging)
            optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_TEXT);
    }

    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);

    /* Leading adornment. Its box is square, sits at the field's own inset,
     * and is taken out of the text viewport so the caret, selection, scroll
     * and IME geometry all start after it (ADR-0196). It is resolved from the
     * same cascade every other size is, which is why the measured size is
     * computed after the style: one assignment, no second pass. */
    const optics_ui_icon_id leading = opts->leading_icon;
    const float glyph =
        (leading != OPTICS_UI_ICON_NONE)
            ? (opts->leading_icon_size > 0.0f ? opts->leading_icon_size : rs.icon_size)
            : 0.0f;
    const float glyph_gap = glyph > 0.0f ? rs.gap : 0.0f;

    /* Measure. The adornment is part of the field's intrinsic width, and a
     * single-line field uses compact vertical inset to match buttons and list
     * rows (~30-32px at default 14px font). */
    const float pad_v_single = roundf(padding * 0.55f);
    float h = (n->fixed_h > 0)
                  ? n->fixed_h
                  : (multiline ? min_h + 2.0f * padding : line_h + 2.0f * pad_v_single);
    float w = (n->fixed_w > 0) ? n->fixed_w : 200.0f + glyph + glyph_gap;
    n->measured = (optics_gfx_point){w, h};

    /* Concentric inset: text must clear the corner ARC, not a guessed
     * fraction of the radius. A radius larger than the half-height *is* the
     * half-height (that is what "pill" means), so it is clamped first; with
     * radius r and a text band starting `pad_v` from the edge, the arc has
     * come in by r - sqrt(r² - (r - pad_v)²) at that band. When the band
     * starts at or past the arc's centre the padding alone already clears
     * it. The old r * 0.8 estimate sent a pill's text 799 px to the right. */
    float arc_radius = rs.corner_radius;
    if (arc_radius > h * 0.5f)
        arc_radius = h * 0.5f;
    const float pad_v = multiline ? padding : fmaxf((h - line_h) * 0.5f, 0.0f);
    float pad_x = padding;
    if (arc_radius > pad_v) {
        const float from_centre = arc_radius - pad_v;
        const float arc =
            arc_radius - sqrtf(fmaxf(arc_radius * arc_radius - from_centre * from_centre, 0.0f));
        if (arc > pad_x)
            pad_x = arc;
    }

    /* Left edge of the text viewport: the field's inset, then the adornment. */
    const float text_x0 = pad_x + glyph + glyph_gap;

    /* ADR-0186 stage 2b: one paragraph layout per frame is the line authority
     * for interaction, caret geometry and rendering. The width basis is the
     * same one the scroll resolve uses, so a click's line index is the line
     * the user saw. */
    float basis_w = n->fixed_w > 0 ? n->fixed_w : (n->prev_rect.w > 0.0f ? n->prev_rect.w : w);
    float basis_h = n->fixed_h > 0 ? n->fixed_h : (n->prev_rect.h > 0.0f ? n->prev_rect.h : h);
    const float view_w = fmaxf(basis_w - text_x0 - pad_x, 0.0f);
    const optics_text_style tstyle = te_style(ui, font_size);
    optics_text_line te_stack[32];
    optics_text_line *te_lines = te_stack;
    uint32_t te_cap = 0;
    uint32_t te_count = 0;
    float te_w = 0.0f;
    float te_h = 0.0f;
    if (multiline && buf) {
        te_cap = 32u;
        const uint32_t total =
            te_layout(ui, &tstyle, buf, len, view_w, line_height, te_lines, te_cap, &te_w, &te_h);
        if (total > te_cap) {
            optics_text_line *arena_lines =
                optics_gfx_arena_alloc(&ui->arena, (size_t)total * sizeof *arena_lines);
            if (arena_lines) {
                te_lines = arena_lines;
                te_cap = total;
                (void)te_layout(ui, &tstyle, buf, len, view_w, line_height, te_lines, te_cap, &te_w,
                                &te_h);
            }
        }
        te_count = total < te_cap ? total : te_cap;
    }

    /* Mouse click & drag interaction */
    if (!disabled && buf && buf_cap > 1 && !opts->readonly) {
        bool mouse_down = ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT];
        bool mouse_pressed = ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT];

        if (r.pressed && mouse_pressed) {
            uint64_t now_ms = textedit_now_ms();
            float click_x = ui->input.cursor.x;
            float click_y = ui->input.cursor.y;
            bool is_multiclick =
                (ts->last_click_ms > 0 && now_ms >= ts->last_click_ms &&
                 now_ms - ts->last_click_ms <= 400 && fabsf(click_x - ts->last_click_x) <= 5.0f &&
                 fabsf(click_y - ts->last_click_y) <= 5.0f);
            if (is_multiclick) {
                ts->click_count = (ts->click_count % 3) + 1;
            } else {
                ts->click_count = 1;
            }
            ts->last_click_ms = now_ms;
            ts->last_click_x = click_x;
            ts->last_click_y = click_y;

            if (ts->click_count == 1 && opts->select_all_on_focus && !ts->select_all_seeded &&
                len > 0) {
                ts->sel_anchor = 0;
                ts->cursor = (uint32_t)len;
                ts->select_all_seeded = true;
                ts->dragging = false;
                ts->word_select_mode = false;
                ts->line_select_mode = false;
            } else {
                float local_x = ui->input.cursor.x - (n->prev_rect.x + text_x0) + ts->scroll_x;
                uint32_t target_cursor = 0;
                if (multiline) {
                    float local_y = ui->input.cursor.y - (n->prev_rect.y + padding - ts->scroll_y);
                    target_cursor = te_hit(ui, buf, len, te_lines, te_count, local_x, local_y,
                                           line_height, font_size);
                } else {
                    target_cursor = (uint32_t)te_byte_for_x(ui, buf, len, local_x, font_size);
                }

                bool shift = (ui->input.mods & OPTICS_UI_MOD_SHIFT) != 0;

                if (ts->click_count == 2) {
                    /* Double-click: select word under cursor */
                    size_t ws = 0, we = 0;
                    word_boundaries_at(buf, len, target_cursor, &ws, &we);
                    ts->sel_anchor = (uint32_t)ws;
                    ts->cursor = (uint32_t)we;
                    ts->sel_pivot_lo = (uint32_t)ws;
                    ts->sel_pivot_hi = (uint32_t)we;
                    ts->dragging = true;
                    ts->word_select_mode = true;
                    ts->line_select_mode = false;
                } else if (ts->click_count == 3) {
                    /* Triple-click: select line or whole buffer */
                    size_t ls = 0, le = len;
                    if (multiline && te_count > 0) {
                        const uint32_t li = te_line_of_byte(te_lines, te_count, target_cursor);
                        ls = te_lines[li].byte_start;
                        le = te_lines[li].byte_end;
                    }
                    ts->sel_anchor = (uint32_t)ls;
                    ts->cursor = (uint32_t)le;
                    ts->sel_pivot_lo = (uint32_t)ls;
                    ts->sel_pivot_hi = (uint32_t)le;
                    ts->dragging = true;
                    ts->word_select_mode = false;
                    ts->line_select_mode = true;
                } else {
                    /* Single click */
                    ts->word_select_mode = false;
                    ts->line_select_mode = false;
                    if (shift) {
                        if (ts->sel_anchor == UINT32_MAX)
                            ts->sel_anchor = ts->cursor;
                        ts->cursor = target_cursor;
                    } else {
                        ts->cursor = target_cursor;
                        ts->sel_anchor = target_cursor;
                        ts->dragging = true;
                    }
                }
            }
        } else if (ts->dragging) {
            if (mouse_down) {
                float local_x = ui->input.cursor.x - (n->prev_rect.x + text_x0) + ts->scroll_x;
                uint32_t target_cursor = 0;
                if (multiline) {
                    float local_y = ui->input.cursor.y - (n->prev_rect.y + padding - ts->scroll_y);
                    target_cursor = te_hit(ui, buf, len, te_lines, te_count, local_x, local_y,
                                           line_height, font_size);
                } else {
                    target_cursor = (uint32_t)te_byte_for_x(ui, buf, len, local_x, font_size);
                }

                if (ts->word_select_mode) {
                    size_t ws = 0, we = 0;
                    word_boundaries_at(buf, len, target_cursor, &ws, &we);
                    if (target_cursor < ts->sel_pivot_lo) {
                        ts->sel_anchor = ts->sel_pivot_hi;
                        ts->cursor = (uint32_t)ws;
                    } else if (target_cursor > ts->sel_pivot_hi) {
                        ts->sel_anchor = ts->sel_pivot_lo;
                        ts->cursor = (uint32_t)we;
                    } else {
                        ts->sel_anchor = ts->sel_pivot_lo;
                        ts->cursor = ts->sel_pivot_hi;
                    }
                } else if (ts->line_select_mode) {
                    size_t ls = 0, le = len;
                    if (multiline && te_count > 0) {
                        const uint32_t li = te_line_of_byte(te_lines, te_count, target_cursor);
                        ls = te_lines[li].byte_start;
                        le = te_lines[li].byte_end;
                    }
                    if (target_cursor < ts->sel_pivot_lo) {
                        ts->sel_anchor = ts->sel_pivot_hi;
                        ts->cursor = (uint32_t)ls;
                    } else if (target_cursor > ts->sel_pivot_hi) {
                        ts->sel_anchor = ts->sel_pivot_lo;
                        ts->cursor = (uint32_t)le;
                    } else {
                        ts->sel_anchor = ts->sel_pivot_lo;
                        ts->cursor = ts->sel_pivot_hi;
                    }
                } else {
                    ts->cursor = target_cursor;
                }
            } else {
                ts->dragging = false;
                ts->word_select_mode = false;
                ts->line_select_mode = false;
                if (ts->sel_anchor == ts->cursor)
                    sel_clear(ts);
            }
        }
    }

    /* Selection on programmatic/keyboard focus */
    if (r.focused && opts->select_all_on_focus && !ts->select_all_seeded && len > 0 &&
        !ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT]) {
        ts->sel_anchor = 0;
        ts->cursor = (uint32_t)len;
        ts->select_all_seeded = true;
    }
    if (!r.focused) {
        /* Blur by clicking elsewhere; a press on this field itself is not
         * one (its own click logic owns the selection). */
        if (ts->was_focused && !r.pressed)
            sel_clear(ts);
        ts->select_all_seeded = false;
        ts->dragging = false;
        ts->click_count = 0;
        ts->word_select_mode = false;
        ts->line_select_mode = false;
    }
    ts->was_focused = r.focused;

    bool changed = false;
    bool submitted = false;
    bool tabbed = false;

    /* Single-line vs Multi-line interaction handling */
    if (!disabled && r.focused && buf && buf_cap > 1 && !opts->readonly) {
        uint64_t now_ms = textedit_now_ms();

        /* IME delete_surrounding_text: applied BEFORE the commit string per
         * the text-input-v3 protocol, so freshly committed text lands in
         * the right place relative to the IME's expected context window. */
        if (ui->input.ime_delete_before || ui->input.ime_delete_after) {
            uint32_t lo = ts->cursor >= ui->input.ime_delete_before
                              ? ts->cursor - ui->input.ime_delete_before
                              : 0;
            uint32_t hi = ts->cursor + ui->input.ime_delete_after;
            if (hi > len)
                hi = (uint32_t)len;
            if (hi > lo) {
                if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, nullptr, 0, lo,
                                           UINT32_MAX, now_ms, false)) {
                    changed = true;
                }
            }
        }

        /* Direct character input / IME committed text */
        if (ui->input.text_utf8[0] != '\0') {
            size_t in_len = strlen(ui->input.text_utf8);
            uint32_t lo = sel_active(ts) ? sel_lo(ts) : ts->cursor;
            uint32_t hi = sel_active(ts) ? sel_hi(ts) : ts->cursor;
            uint32_t new_cursor = lo + (uint32_t)in_len;
            if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, ui->input.text_utf8, in_len,
                                       new_cursor, UINT32_MAX, now_ms, true)) {
                changed = true;
            }
        }

        /* Keyboard events. The bindings follow the context's key convention
         * (ADR-0202): `cmd` is the shortcut modifier (Ctrl on PC, Cmd on Mac),
         * `word` acts on words (Ctrl on PC, Option on Mac), and `line` is the
         * Mac's Cmd+arrow / Cmd+Backspace reach to the line or document end. */
        const uint32_t mods = ui->input.mods;
        const bool mac = ui->key_convention == OPTICS_UI_KEYS_MAC;
        const bool shift = (mods & OPTICS_UI_MOD_SHIFT) != 0;
        const bool cmd = (mods & (mac ? OPTICS_UI_MOD_SUPER : OPTICS_UI_MOD_CTRL)) != 0;
        const bool word = (mods & (mac ? OPTICS_UI_MOD_ALT : OPTICS_UI_MOD_CTRL)) != 0;
        const bool line = mac && cmd;
        for (uint32_t i = 0; i < ui->input.key_count; i++) {
            optics_ui_key_event k = ui->input.keys[i];
            if (!k.pressed)
                continue;

            if (k.key == OPTICS_UI_KEY_TAB && opts->accept_tab) {
                tabbed = true;
                optics_ui_consume_key(ui, OPTICS_UI_KEY_TAB);
            } else if (k.key == OPTICS_UI_KEY_LEFT) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                if (line) {
                    ts->cursor = (uint32_t)te_line_start(te_lines, te_count, ts->cursor);
                } else if (!shift && sel_active(ts)) {
                    ts->cursor = sel_lo(ts);
                    sel_clear(ts);
                } else if (word) {
                    ts->cursor = (uint32_t)prev_word_boundary(buf, ts->cursor);
                } else {
                    ts->cursor = (uint32_t)prev_char_boundary(buf, ts->cursor);
                }
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_RIGHT) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                if (line) {
                    ts->cursor = (uint32_t)te_line_end(te_lines, te_count, ts->cursor, len);
                } else if (!shift && sel_active(ts)) {
                    ts->cursor = sel_hi(ts);
                    sel_clear(ts);
                } else if (word) {
                    ts->cursor = (uint32_t)(mac ? next_word_end(buf, len, ts->cursor)
                                                : next_word_boundary(buf, len, ts->cursor));
                } else {
                    ts->cursor = (uint32_t)next_char_boundary(buf, len, ts->cursor);
                }
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_UP && multiline) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                if (line) {
                    ts->cursor = 0;
                } else if (te_count > 0) {
                    const uint32_t li = te_line_of_byte(te_lines, te_count, ts->cursor);
                    if (li > 0) {
                        const size_t ls = te_lines[li].byte_start;
                        const size_t col = ts->cursor - ls;
                        const size_t prev_ls = te_lines[li - 1].byte_start;
                        const size_t prev_len = te_lines[li - 1].byte_end - prev_ls;
                        ts->cursor = (uint32_t)(prev_ls + (col < prev_len ? col : prev_len));
                    } else {
                        ts->cursor = 0;
                    }
                } else {
                    ts->cursor = 0;
                }
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_DOWN && multiline) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                if (line) {
                    ts->cursor = (uint32_t)len;
                } else if (te_count > 0) {
                    const uint32_t li = te_line_of_byte(te_lines, te_count, ts->cursor);
                    if (li + 1 < te_count) {
                        const size_t ls = te_lines[li].byte_start;
                        const size_t col = ts->cursor - ls;
                        const size_t next_ls = te_lines[li + 1].byte_start;
                        const size_t next_len = te_lines[li + 1].byte_end - next_ls;
                        ts->cursor = (uint32_t)(next_ls + (col < next_len ? col : next_len));
                    } else {
                        ts->cursor = (uint32_t)len;
                    }
                } else {
                    ts->cursor = (uint32_t)len;
                }
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_HOME) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                ts->cursor =
                    multiline && !cmd ? (uint32_t)te_line_start(te_lines, te_count, ts->cursor) : 0;
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_END) {
                if (shift && ts->sel_anchor == UINT32_MAX)
                    ts->sel_anchor = ts->cursor;
                ts->cursor = multiline && !cmd
                                 ? (uint32_t)te_line_end(te_lines, te_count, ts->cursor, len)
                                 : (uint32_t)len;
                if (!shift)
                    sel_clear(ts);
            } else if (k.key == OPTICS_UI_KEY_BACKSPACE) {
                if (sel_active(ts)) {
                    uint32_t lo = sel_lo(ts), hi = sel_hi(ts);
                    if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, nullptr, 0, lo,
                                               UINT32_MAX, now_ms, false)) {
                        changed = true;
                    }
                } else if (ts->cursor > 0) {
                    size_t prev = line   ? te_line_start(te_lines, te_count, ts->cursor)
                                  : word ? prev_word_boundary(buf, ts->cursor)
                                         : prev_char_boundary(buf, ts->cursor);
                    if (textedit_replace_range(ts, buf, &len, buf_cap, prev, ts->cursor, nullptr, 0,
                                               (uint32_t)prev, UINT32_MAX, now_ms, true)) {
                        changed = true;
                    }
                }
            } else if (k.key == OPTICS_UI_KEY_DELETE) {
                if (sel_active(ts)) {
                    uint32_t lo = sel_lo(ts), hi = sel_hi(ts);
                    if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, nullptr, 0, lo,
                                               UINT32_MAX, now_ms, false)) {
                        changed = true;
                    }
                } else if (ts->cursor < len) {
                    size_t next = line   ? te_line_end(te_lines, te_count, ts->cursor, len)
                                  : word ? (mac ? next_word_end(buf, len, ts->cursor)
                                                : next_word_boundary(buf, len, ts->cursor))
                                         : next_char_boundary(buf, len, ts->cursor);
                    if (textedit_replace_range(ts, buf, &len, buf_cap, ts->cursor, next, nullptr, 0,
                                               ts->cursor, UINT32_MAX, now_ms, false)) {
                        changed = true;
                    }
                }
            } else if (k.key == OPTICS_UI_KEY_RETURN) {
                if (multiline) {
                    uint32_t lo = sel_active(ts) ? sel_lo(ts) : ts->cursor;
                    uint32_t hi = sel_active(ts) ? sel_hi(ts) : ts->cursor;
                    if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, "\n", 1, lo + 1,
                                               UINT32_MAX, now_ms, false)) {
                        changed = true;
                    }
                } else {
                    submitted = true;
                    optics_ui_consume_key(ui, OPTICS_UI_KEY_RETURN);
                }
            } else if (cmd && (k.key == 'a' || k.key == 'A')) {
                ts->sel_anchor = 0;
                ts->cursor = (uint32_t)len;
            } else if (cmd && (k.key == 'c' || k.key == 'C')) {
                if (sel_active(ts)) {
                    uint32_t lo = sel_lo(ts), hi = sel_hi(ts);
                    optics_ui_copy(ui, &(optics_ui_copy_opts){.utf8 = buf + lo, .len = hi - lo});
                }
            } else if (cmd && (k.key == 'x' || k.key == 'X')) {
                if (sel_active(ts)) {
                    uint32_t lo = sel_lo(ts), hi = sel_hi(ts);
                    optics_ui_copy(ui, &(optics_ui_copy_opts){.utf8 = buf + lo, .len = hi - lo});
                    if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, nullptr, 0, lo,
                                               UINT32_MAX, now_ms, false)) {
                        changed = true;
                    }
                }
            } else if (cmd && (k.key == 'v' || k.key == 'V')) {
                optics_ui_request_paste(ui);
            } else if (cmd && (k.key == 'z' || k.key == 'Z')) {
                if (shift) {
                    if (redo_apply(ts, buf, &len, buf_cap))
                        changed = true;
                } else {
                    if (undo_apply(ts, buf, &len, buf_cap))
                        changed = true;
                }
                optics_ui_consume_key(ui, k.key);
            } else if (cmd && !mac && (k.key == 'y' || k.key == 'Y')) {
                if (redo_apply(ts, buf, &len, buf_cap))
                    changed = true;
                optics_ui_consume_key(ui, k.key);
            }
        }

        /* Handle paste payload */
        uint32_t paste_len = 0;
        const char *paste = optics_ui__take_paste(ui, &paste_len);
        if (paste && paste_len > 0) {
            uint32_t lo = sel_active(ts) ? sel_lo(ts) : ts->cursor;
            uint32_t hi = sel_active(ts) ? sel_hi(ts) : ts->cursor;
            uint32_t new_cursor = lo + paste_len;
            if (textedit_replace_range(ts, buf, &len, buf_cap, lo, hi, paste, paste_len, new_cursor,
                                       UINT32_MAX, now_ms, false)) {
                changed = true;
            }
        }
    }

    /* Measure and lay out the display text in CONTENT space: x from the text
     * origin, y from the top of the first line. The viewport scroll that keeps
     * the caret visible is resolved from these extents, then every piece of
     * geometry is shifted into node space by the same offset (ADR-0185). */
    bool has_preedit = r.focused && buf && buf_cap > 1 && ui->input.preedit_utf8[0] != '\0';
    bool show_placeholder = (!has_preedit && len == 0 && placeholder && placeholder[0]);
    const char *display_text = show_placeholder ? placeholder : (buf ? buf : "");
    float cap_height = fm.baseline > 0.0f ? (fm.baseline * 0.72f) : (font_size * 0.72f);
    float optical_baseline = roundf(h * 0.5f + cap_height * 0.5f);
    float font_asc = fm.baseline > 0.0f ? fm.baseline : (font_size * 0.95f);
    float font_desc = (fm.height > fm.baseline && fm.baseline > 0.0f) ? (fm.height - fm.baseline)
                                                                      : (font_size * 0.25f);

    /* Caret line: the whole buffer for single-line, the cursor's line otherwise. */
    size_t caret_ls = 0;
    size_t caret_line_len = buf ? len : 0; /* single-line: the whole buffer */
    float caret_line_top = 0.0f;
    float caret_line_x = 0.0f;
    if (multiline && buf && te_count > 0) {
        const uint32_t li = te_line_of_byte(te_lines, te_count, ts->cursor);
        caret_ls = te_lines[li].byte_start;
        caret_line_len = te_lines[li].byte_end - caret_ls;
        caret_line_top = te_lines[li].y;
        caret_line_x = te_lines[li].x;
    }
    float line_top = multiline ? caret_line_top : 0.0f;
    float base_caret_x = 0.0f;
    if (buf) {
        const size_t cbyte = ts->cursor >= caret_ls ? ts->cursor - caret_ls : 0;
        base_caret_x =
            caret_line_x + te_x_for_byte(ui, buf + caret_ls, caret_line_len, cbyte, font_size);
    }
    float caret_x = base_caret_x;
    /* Node-space y of the caret line (vertical scroll applies on top for multiline). */
    float text_y = multiline ? padding : (optical_baseline - fm.baseline);
    float caret_y = multiline ? padding + line_top : (optical_baseline - font_asc);
    float caret_h = multiline ? line_h : (font_asc + font_desc);
    float underline_y =
        multiline ? padding + line_top + fm.baseline + 1.0f : optical_baseline + 1.0f;

    optics_gfx_rect preedit_underline = {};
    optics_gfx_rect preedit_clause = {};
    if (has_preedit) {
        const char *pe = ui->input.preedit_utf8;
        size_t pe_len = strlen(pe);
        size_t display_len = ts->cursor + pe_len + (len - ts->cursor);
        char *display = optics_gfx_arena_alloc(&ui->arena, display_len + 1);
        if (display) {
            if (ts->cursor)
                memcpy(display, buf, ts->cursor);
            if (pe_len)
                memcpy(display + ts->cursor, pe, pe_len);
            if (len > ts->cursor)
                memcpy(display + ts->cursor + pe_len, buf + ts->cursor, len - ts->cursor);
            display[display_len] = '\0';
            display_text = display;
        }
        float pe_width = te_x_for_byte(ui, pe, pe_len, pe_len, font_size);
        preedit_underline = (optics_gfx_rect){base_caret_x, underline_y, pe_width, 1.5f};
        uint32_t clause_lo = ui->input.preedit_sel_lo;
        uint32_t clause_hi = ui->input.preedit_sel_hi;
        if (clause_hi > clause_lo && clause_hi <= pe_len) {
            float clause_x = te_x_for_byte(ui, pe, pe_len, clause_lo, font_size);
            float clause_w = te_x_for_byte(ui, pe, pe_len, clause_hi, font_size) - clause_x;
            preedit_clause =
                (optics_gfx_rect){base_caret_x + clause_x, underline_y, clause_w, 2.5f};
        }
        caret_x = base_caret_x + te_x_for_byte(ui, pe, pe_len, ui->input.preedit_cursor, font_size);
    }

    /* Lines (multiline): the same paragraph authority, laid out over the
     * display text (which may carry the IME preedit) at the same width basis.
     * Soft wrapping therefore matches interaction and caret geometry. */
    size_t display_len = strlen(display_text);
    optics_ui_text_line *lines = nullptr;
    int line_count = 0;
    float content_w = 0.0f;
    float content_h = 0.0f;
    if (multiline) {
        optics_text_line pstack[32];
        float pw = 0.0f;
        float ph = 0.0f;
        uint32_t total = te_layout(ui, &tstyle, display_text, display_len, view_w, line_height,
                                   pstack, 32u, &pw, &ph);
        optics_text_line *plines = pstack;
        uint32_t cap = 32u;
        if (total > cap) {
            optics_text_line *arena_lines =
                optics_gfx_arena_alloc(&ui->arena, (size_t)total * sizeof *arena_lines);
            if (arena_lines) {
                plines = arena_lines;
                cap = total;
                total = te_layout(ui, &tstyle, display_text, display_len, view_w, line_height,
                                  plines, cap, &pw, &ph);
            }
        }
        const uint32_t pn = total < cap ? total : cap;
        content_w = pw;
        content_h = ph;
        lines = optics_gfx_arena_alloc(&ui->arena, (size_t)(pn ? pn : 1u) * sizeof *lines);
        if (lines && pn == 0) {
            /* Empty buffer: an editor still shows one caret line. */
            lines[0] = (optics_ui_text_line){
                .text = "", .y = padding, .height = line_height, .baseline = fm.baseline};
            line_count = 1;
            content_w = 0.0f;
            content_h = line_height;
        }
        for (uint32_t i = 0; lines && i < pn; i++) {
            const size_t s0 = plines[i].byte_start;
            const size_t s1 = plines[i].byte_end;
            const size_t n = s1 > s0 ? s1 - s0 : 0;
            char *line_str = optics_gfx_arena_alloc(&ui->arena, n + 1);
            if (!line_str)
                break;
            if (n)
                memcpy(line_str, display_text + s0, n);
            line_str[n] = '\0';
            lines[line_count++] = (optics_ui_text_line){.text = line_str,
                                                        .x = plines[i].x,
                                                        .y = padding + plines[i].y,
                                                        .advance = plines[i].width,
                                                        .height = plines[i].height,
                                                        .baseline = plines[i].baseline};
        }
    } else {
        content_w = te_x_for_byte(ui, display_text, display_len, display_len, font_size);
        content_h = line_h;
    }

    /* Viewport scroll. The viewport is the solved box inset by the text
     * padding; the width it is resolved against is last frame's solved width
     * (the box is not solved yet), so a mismatch is checked after layout and
     * converges on a follow-up frame (optics_ui__text_scroll_resolve). An
     * unfocused field rests at the origin, or at the end with rest_at_end. */
    float pad_y = multiline ? padding : 0.0f;
    if (r.focused && !disabled) {
        ts->scroll_x = scroll_follow(ts->scroll_x, caret_x, caret_x + OPTICS_UI_TEXTEDIT_CARET_W,
                                     view_w, content_w + OPTICS_UI_TEXTEDIT_CARET_W);
        if (multiline) {
            const float view_h = fmaxf(basis_h - 2.0f * pad_y, 0.0f);
            ts->scroll_y =
                scroll_follow(ts->scroll_y, line_top, line_top + line_h, view_h, content_h);
        } else {
            ts->scroll_y = 0.0f;
        }
        ui->text_scroll.node = n;
        ui->text_scroll.w = basis_w;
        ui->text_scroll.h = basis_h;
    } else if (opts->rest_at_end && !multiline) {
        /* The tail of an overflowing value is what matters (a path's leaf),
         * so the field rests scrolled to the end. Same width basis and
         * convergence as the focused case; the slot is taken only when no
         * focused field holds it this frame. */
        ts->scroll_x = fmaxf(content_w - view_w, 0.0f);
        ts->scroll_y = 0.0f;
        if (!ui->text_scroll.node) {
            ui->text_scroll.node = n;
            ui->text_scroll.w = basis_w;
            ui->text_scroll.h = basis_h;
        }
    } else {
        ts->scroll_x = 0.0f;
        ts->scroll_y = 0.0f;
    }

    /* Content space -> node space. */
    const float dx = text_x0 - ts->scroll_x;
    const float dy = -ts->scroll_y;
    for (int i = 0; i < line_count; i++) {
        lines[i].x += dx;
        lines[i].y += dy;
    }
    if (has_preedit) {
        preedit_underline.x += dx;
        preedit_underline.y += dy;
        preedit_clause.x += dx;
        preedit_clause.y += dy;
    }
    const float caret_trim = 1.0f;
    const float snapped_caret_h = fmaxf(roundf(caret_h - 2.0f * caret_trim), ceilf(font_size));
    const float snapped_caret_y = roundf(caret_y + dy + (caret_h - snapped_caret_h) * 0.5f);
    optics_gfx_rect caret_rect = {roundf(dx + caret_x), snapped_caret_y, OPTICS_UI_TEXTEDIT_CARET_W,
                                  snapped_caret_h};

    /* Selection (single-line) */
    optics_gfx_rect sel_rect = {};
    int sel_rect_count = 0;
    if (sel_active(ts) && !multiline) {
        uint32_t lo = sel_lo(ts), hi = sel_hi(ts);
        float x1 = te_x_for_byte(ui, buf, len, lo, font_size);
        float x2 = te_x_for_byte(ui, buf, len, hi, font_size);
        sel_rect = (optics_gfx_rect){dx + x1, text_y, x2 - x1, line_h};
        sel_rect_count = 1;
    }

    /* Skin emission */
    optics_ui__skin_emit(
        ui, n,
        &(optics_ui_widget_record){
            .kind = OPTICS_UI_WIDGET_TEXTEDIT,
            .state = r.state,
            .bounds = {0, 0, w, h},
            .last_bounds = n->prev_rect,
            .style = rs,
            .style_fields = eff.fields,
            .content =
                {
                    .multiline = multiline,
                    .edit_text = multiline ? nullptr : display_text,
                    .edit_text_x = dx,
                    .edit_text_y = text_y,
                    .edit_inset = {.top = pad_y, .right = pad_x, .bottom = pad_y, .left = text_x0},
                    .show_placeholder = show_placeholder,
                    .lines = lines,
                    .line_count = line_count,
                    .sel_rects = &sel_rect,
                    .sel_rect_count = sel_rect_count,
                    .caret = caret_rect,
                    .show_caret = r.focused && !disabled,
                    .preedit_underline = preedit_underline,
                    .has_preedit = has_preedit,
                    .preedit_clause = preedit_clause,
                    .error = error,
                    /* The adornment rides the same inset the
                     * text does, centred on the box's cross
                     * axis; the widget owns this point so a
                     * skin never re-derives the arc inset. */
                    .icon = leading,
                    .glyph_size = glyph,
                    .icon_origin = {roundf(pad_x), roundf((h - glyph) * 0.5f)},
                },
        });

    /* Platform caret and context reporting */
    if (!disabled && r.focused && buf && buf_cap > 1) {
        optics_ui__set_caret_rect(ui, (optics_gfx_rect){
                                          n->prev_rect.x + caret_rect.x,
                                          n->prev_rect.y + caret_rect.y,
                                          2.0f,
                                          caret_rect.h,
                                      });
        optics_ui__set_text_context(ui, buf, (uint32_t)len, ts->cursor, multiline);
    }

    uint32_t sem_flags = (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) |
                         (disabled ? OPTICS_UI_A11Y_DISABLED : 0) |
                         (opts->readonly ? OPTICS_UI_A11Y_READONLY : 0);
    optics_ui__node_semantics(ui, n, multiline ? OPTICS_UI_ROLE_TEXTAREA : OPTICS_UI_ROLE_TEXTFIELD,
                              opts->box.id, buf, sem_flags);

    r.changed = changed;
    r.submitted = submitted;
    if (submitted) {
        optics_ui__feedback_replace(ui, n->id, OPTICS_UI_FEEDBACK_CLICK, OPTICS_UI_FEEDBACK_SUBMIT);
    } else if (r.clicked && !ui->input.mouse_released[OPTICS_UI_MOUSE_LEFT]) {
        /* Space / Return inside a text editor is text input, never a button click. */
        optics_ui__feedback_drop(ui, n->id, OPTICS_UI_FEEDBACK_CLICK);
    }
    r.tabbed = tabbed;
    ui->last_response = r;
    return r;
}

void optics_ui__text_scroll_resolve(optics_ui *ui) {
    if (!ui || !ui->text_scroll.node)
        return;
    const optics_gfx_rect solved = ui->text_scroll.node->final_rect;
    if (fabsf(solved.w - ui->text_scroll.w) > 0.5f || fabsf(solved.h - ui->text_scroll.h) > 0.5f)
        ui->anim_pending = true;
}

void optics_ui_textedit_set_caret(optics_ui *ui, const optics_ui_textedit_set_caret_opts *opts) {
    if (!ui || !opts || !opts->label)
        return;
    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (ts) {
        ts->cursor = opts->caret;
        sel_clear(ts);
    }
}

bool optics_ui_textedit_get_caret(const optics_ui *ui,
                                  const optics_ui_textedit_get_caret_opts *opts) {
    if (!ui || !opts || !opts->label)
        return false;
    optics_ui_node *n = optics_ui_find((optics_ui *)ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return false;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts)
        return false;
    if (opts->out_caret)
        *opts->out_caret = ts->cursor;
    return true;
}

void optics_ui_textedit_set_selection(optics_ui *ui,
                                      const optics_ui_textedit_set_selection_opts *opts) {
    if (!ui || !opts || !opts->label)
        return;
    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (ts) {
        ts->sel_anchor = opts->sel_start;
        ts->cursor = opts->sel_end;
    }
}

bool optics_ui_textedit_get_selection(const optics_ui *ui,
                                      const optics_ui_textedit_get_selection_opts *opts) {
    if (!ui || !opts || !opts->label)
        return false;
    optics_ui_node *n = optics_ui_find((optics_ui *)ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return false;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts || !sel_active(ts))
        return false;
    if (opts->out_sel_start)
        *opts->out_sel_start = sel_lo(ts);
    if (opts->out_sel_end)
        *opts->out_sel_end = sel_hi(ts);
    return true;
}
