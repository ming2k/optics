/* Use one width basis for pointer hits, caret positioning and emitted lines. */
#include "../../input/input.h"
#include "../../internal.h"
#include "../../skin/skin.h"
#include "textedit.h"
#include <math.h>
#include <string.h>

#define OPTICS_UI_TEXTEDIT_CARET_W 1.0f

/* Keep model coordinates in caller-owned UTF-8 bytes. The text engine,
 * including its measurement caches, sees only the display string. */
static const char bullet[] = "•";
typedef struct edit_view {
    const char *bytes;
    size_t len, cursor, anchor;
    bool masked;
} edit_view;

static edit_view display_view(optics_ui *ui, const optics_ui_textedit_frame *frame) {
    const optics_ui_edit_buffer *edit = &frame->edit;
    const optics_ui_edit_model *model = edit->model;
    if (!edit->password || frame->opts->reveal_password)
        return (edit_view){.bytes = edit->bytes,
                           .len = edit->len,
                           .cursor = model->cursor,
                           .anchor = model->sel_anchor};

    edit_view view = {.bytes = "", .masked = true};
    if (!edit->len)
        return view;
    const size_t stride = sizeof bullet - 1;
    char *mask = edit->len <= (UINT32_MAX - 1) / stride
                     ? optics_gfx_arena_alloc(&ui->arena, edit->len * stride + 1)
                     : nullptr;
    if (!mask) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        return view;
    }
    for (size_t i = 0; i < edit->len;
         i = optics_ui__edit_next_char_boundary(edit->bytes, edit->len, i)) {
        memcpy(mask + view.len, bullet, stride);
        view.len += stride;
        if (i < model->cursor)
            view.cursor = view.len;
        if (i < model->sel_anchor)
            view.anchor = view.len;
    }
    mask[view.len] = '\0';
    view.bytes = mask;
    return view;
}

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

/* Return the full line count, even when only the prefix fits the table.
 * A trailing '\n' gets the empty last line an editor must show. */
static uint32_t layout_paragraph(optics_ui *ui, optics_ui_edit_layout *layout, const char *text,
                                 size_t len) {
    layout->width = 0.0f;
    layout->height = 0.0f;
    if (!text || len == 0)
        return 0;
    const optics_text_style style = te_style(ui, layout->font_size);
    optics_text_paragraph para = {};
    const optics_text_paragraph_layout_opts opts = {
        .paragraph = {.utf8 = text,
                      .len = len,
                      .style = &style,
                      .max_width = layout->view_w,
                      .line_height = layout->line_height,
                      .align = OPTICS_TEXT_ALIGN_START},
        .lines = layout->lines,
        .line_capacity = layout->capacity,
    };
    if (optics_text_paragraph_layout(ui->text, &opts, &para) != OPTICS_GFX_OK)
        return 0;
    uint32_t n = para.total_lines;
    layout->width = para.width;
    layout->height = para.height;
    if (text[len - 1] == '\n') {
        if (n < layout->capacity) {
            layout->lines[n] = (optics_text_line){.byte_start = len,
                                                  .byte_end = len,
                                                  .y = para.height,
                                                  .height = layout->line_height};
        }
        n++;
        layout->height += layout->line_height;
    }
    return n;
}

/* The widget owns a small stack table. Longer paragraphs spill into the
 * frame arena, and the display pass can reuse that capacity after an edit. */
static void layout_lines(optics_ui *ui, optics_ui_edit_layout *layout, const char *text,
                         size_t len) {
    uint32_t total = layout_paragraph(ui, layout, text, len);
    if (total > layout->capacity) {
        optics_text_line *lines = optics_gfx_arena_alloc(&ui->arena, (size_t)total * sizeof *lines);
        if (lines) {
            layout->lines = lines;
            layout->capacity = total;
            total = layout_paragraph(ui, layout, text, len);
        }
    }
    layout->count = total < layout->capacity ? total : layout->capacity;
}

void optics_ui__textedit_measure(optics_ui *ui, optics_ui_textedit_frame *frame,
                                 optics_text_line *scratch, uint32_t capacity) {
    optics_ui_edit_layout *layout = &frame->layout;
    const optics_ui_textedit_opts *opts = frame->opts;
    const bool multiline = opts->multiline;
    optics_ui_node *n = frame->node;
    const float padding = layout->padding;
    const float line_h = layout->line_h;
    const float line_height = layout->line_height;
    const optics_ui_style_resolved *rs = &frame->style;
    uint32_t rows = opts->rows > 0 ? opts->rows : (multiline ? 4 : 1);
    float min_h = multiline ? (float)rows * line_height : 0.0f;

    /* Leading adornment. Its box is square, sits at the field's own inset,
     * and is taken out of the text viewport so the caret, selection, scroll
     * and IME geometry all start after it (ADR-0196). It is resolved from the
     * same cascade every other size is, which is why the measured size is
     * computed after the style: one assignment, no second pass. */
    const optics_ui_icon_id leading = opts->leading_icon;
    const float glyph =
        (leading != OPTICS_UI_ICON_NONE)
            ? (opts->leading_icon_size > 0.0f ? opts->leading_icon_size : rs->icon_size)
            : 0.0f;
    const float glyph_gap = glyph > 0.0f ? rs->gap : 0.0f;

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
    float arc_radius = rs->corner_radius;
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
    const float trailing =
        !multiline && isfinite(opts->trailing_inset) ? fmaxf(0.0f, opts->trailing_inset) : 0.0f;
    layout->right_inset = pad_x + trailing;
    const float view_w = fmaxf(basis_w - text_x0 - layout->right_inset, 0.0f);

    layout->glyph = glyph;
    layout->pad_x = pad_x;
    layout->text_x0 = text_x0;
    layout->basis_w = basis_w;
    layout->basis_h = basis_h;
    layout->view_w = view_w;
    layout->lines = scratch;
    layout->capacity = capacity;
    layout->dirty = multiline;
    optics_ui__textedit_sync_lines(ui, frame);
}

/* Edits and movement keys can arrive together. A movement or caret lookup
 * must see the edited lines, even when the bytes changed at equal length. */
void optics_ui__textedit_sync_lines(optics_ui *ui, optics_ui_textedit_frame *frame) {
    if (!frame->layout.dirty)
        return;
    layout_lines(ui, &frame->layout, frame->edit.bytes, frame->edit.len);
    frame->layout.dirty = false;
}

uint32_t optics_ui__textedit_hit(optics_ui *ui, const optics_ui_textedit_frame *frame) {
    const optics_ui_edit_layout *layout = &frame->layout;
    const optics_gfx_rect box = frame->node->prev_rect;
    const float local_x = ui->input.cursor.x - (box.x + layout->text_x0) + frame->state->scroll_x;
    const float font_size = layout->font_size;
    const edit_view view = display_view(ui, frame);
    const char *buf = view.bytes;
    const size_t len = view.len;
    if (!frame->opts->multiline) {
        const size_t hit = te_byte_for_x(ui, buf, len, local_x, font_size);
        if (!view.masked)
            return (uint32_t)hit;
        size_t pos = 0;
        for (size_t i = 0; i < hit / (sizeof bullet - 1) && pos < frame->edit.len; i++)
            pos = optics_ui__edit_next_char_boundary(frame->edit.bytes, frame->edit.len, pos);
        return (uint32_t)pos;
    }
    const float local_y = ui->input.cursor.y - (box.y + layout->padding - frame->state->scroll_y);
    const float line_height = layout->line_height;
    const uint32_t count = layout->count;
    const optics_text_line *lines = layout->lines;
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

static optics_ui_text_line *copy_lines(optics_ui *ui, const optics_ui_edit_layout *layout,
                                       const char *display_text, int *out_count) {
    const optics_text_line *plines = layout->lines;
    const uint32_t pn = layout->count;
    const float padding = layout->padding;
    int line_count = 0;
    optics_ui_text_line *lines =
        optics_gfx_arena_alloc(&ui->arena, (size_t)(pn ? pn : 1u) * sizeof *lines);
    if (lines && pn == 0) {
        /* Empty buffer: an editor still shows one caret line. */
        lines[0] = (optics_ui_text_line){.text = "",
                                         .y = padding,
                                         .height = layout->line_height,
                                         .baseline = layout->metrics.baseline};
        line_count = 1;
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
    *out_count = line_count;
    return lines;
}

static void update_scroll(optics_ui *ui, optics_ui_textedit_frame *frame, float caret_x,
                          float line_top) {
    const optics_ui_edit_layout *layout = &frame->layout;
    const float content_w = layout->width;
    const float content_h = layout->height;
    const float view_w = layout->view_w;
    const float basis_w = layout->basis_w;
    const float basis_h = layout->basis_h;
    const float line_h = layout->line_h;
    const bool multiline = frame->opts->multiline;
    optics_ui_node *n = frame->node;
    optics_ui_textedit_state *ts = frame->state;
    /* Viewport scroll. The viewport is the solved box inset by the text
     * padding; the width it is resolved against is last frame's solved width
     * (the box is not solved yet), so a mismatch is checked after layout and
     * converges on a follow-up frame (optics_ui__text_scroll_resolve). An
     * unfocused field rests at the origin, or at the end with rest_at_end. */
    float pad_y = multiline ? layout->padding : 0.0f;
    if (frame->response.focused && !frame->disabled) {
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
    } else if (frame->opts->rest_at_end && !multiline) {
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
}

void optics_ui__textedit_emit(optics_ui *ui, optics_ui_textedit_frame *frame) {
    optics_ui_node *n = frame->node;
    const optics_ui_textedit_opts *opts = frame->opts;
    optics_ui_edit_layout *layout = &frame->layout;
    const optics_ui_edit_model *ts = &frame->state->model;
    const bool disabled = frame->disabled, multiline = opts->multiline;
    const optics_ui_response *r = &frame->response;
    const edit_view view = display_view(ui, frame);
    const char *buf = view.bytes;
    const size_t len = view.len, buf_cap = frame->edit.cap;
    const char *placeholder = opts->placeholder;
    const float w = n->measured.x, h = n->measured.y;
    const float font_size = layout->font_size;
    const optics_ui_text_metrics fm = layout->metrics;
    const float line_h = layout->line_h, padding = layout->padding;
    const float glyph = layout->glyph, pad_x = layout->pad_x;
    const float text_x0 = layout->text_x0, pad_y = multiline ? padding : 0.0f;

    /* Measure and lay out the display text in CONTENT space: x from the text
     * origin, y from the top of the first line. The viewport scroll that keeps
     * the caret visible is resolved from these extents, then every piece of
     * geometry is shifted into node space by the same offset (ADR-0185). */
    bool has_preedit = !opts->password && !opts->readonly && r->focused && buf && buf_cap > 1 &&
                       (!ui->input.ime_field_id || ui->input.ime_field_id == n->id) &&
                       ui->input.preedit_utf8[0] != '\0';
    bool show_placeholder = (!has_preedit && len == 0 && placeholder && placeholder[0]);
    const char *display_text = show_placeholder ? placeholder : (buf ? buf : "");
    float cap_height = fm.baseline > 0.0f ? (fm.baseline * 0.72f) : (font_size * 0.72f);
    float optical_baseline = roundf(h * 0.5f + cap_height * 0.5f);
    float font_asc = fm.baseline > 0.0f ? fm.baseline : (font_size * 0.95f);
    float font_desc = (fm.height > fm.baseline && fm.baseline > 0.0f) ? (fm.height - fm.baseline)
                                                                      : (font_size * 0.25f);

    /* Refresh the hit-test layout before mapping an edited cursor. The skin
     * can reuse these lines unless it displays a placeholder or IME text. */
    optics_ui__textedit_sync_lines(ui, frame);

    /* Caret line: the whole buffer for single-line, the cursor's line otherwise. */
    size_t caret_ls = 0;
    size_t caret_line_len = buf ? len : 0; /* single-line: the whole buffer */
    float caret_line_top = 0.0f;
    float caret_line_x = 0.0f;
    if (multiline && buf && layout->count > 0) {
        const uint32_t li = te_line_of_byte(layout->lines, layout->count, view.cursor);
        caret_ls = layout->lines[li].byte_start;
        caret_line_len = layout->lines[li].byte_end - caret_ls;
        caret_line_top = layout->lines[li].y;
        caret_line_x = layout->lines[li].x;
    }
    float line_top = multiline ? caret_line_top : 0.0f;
    float base_caret_x = 0.0f;
    if (buf) {
        const size_t cbyte = view.cursor >= caret_ls ? view.cursor - caret_ls : 0;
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
        size_t display_len = len + pe_len;
        char *display = optics_gfx_arena_alloc(&ui->arena, display_len + 1);
        if (display) {
            if (view.cursor)
                memcpy(display, buf, view.cursor);
            if (pe_len)
                memcpy(display + view.cursor, pe, pe_len);
            if (len > view.cursor)
                memcpy(display + view.cursor + pe_len, buf + view.cursor, len - view.cursor);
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
    if (multiline) {
        if (display_text != buf)
            layout_lines(ui, layout, display_text, display_len);
        lines = copy_lines(ui, layout, display_text, &line_count);
        if (lines && !layout->count) {
            layout->width = 0.0f;
            layout->height = layout->line_height;
        }
    } else {
        layout->width = te_x_for_byte(ui, display_text, display_len, display_len, font_size);
        layout->height = line_h;
    }
    update_scroll(ui, frame, caret_x, line_top);

    /* Content space -> node space. */
    const float dx = text_x0 - frame->state->scroll_x;
    const float dy = -frame->state->scroll_y;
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
    /* Keep the logical insertion axis for the platform. Snap the stroke in
     * device pixels, keeping it visible at the clipped viewport edges. */
    const float axis = dx + caret_x;
    const float pixels = fmaxf(1.0f, roundf(OPTICS_UI_TEXTEDIT_CARET_W * ui->scale));
    const float first = ceilf(text_x0 * ui->scale);
    const float last = floorf((text_x0 + layout->view_w) * ui->scale) - pixels;
    const float left = fmaxf(first, fminf(last, roundf(axis * ui->scale - pixels * 0.5f)));
    const optics_gfx_rect caret_rect = {left / ui->scale, snapped_caret_y, pixels / ui->scale,
                                        snapped_caret_h};

    /* Selection (single-line) */
    optics_gfx_rect sel_rect = {};
    int sel_rect_count = 0;
    if (sel_active(ts) && !multiline) {
        const size_t lo = view.cursor < view.anchor ? view.cursor : view.anchor;
        const size_t hi = view.cursor < view.anchor ? view.anchor : view.cursor;
        float x1 = te_x_for_byte(ui, buf, len, lo, font_size);
        float x2 = te_x_for_byte(ui, buf, len, hi, font_size);
        sel_rect = (optics_gfx_rect){dx + fminf(x1, x2), text_y, fabsf(x2 - x1), line_h};
        sel_rect_count = 1;
    }

    /* Skin emission */
    optics_ui__skin_emit(ui, n,
                         &(optics_ui_widget_record){
                             .kind = OPTICS_UI_WIDGET_TEXTEDIT,
                             .state = r->state,
                             .bounds = {0, 0, w, h},
                             .last_bounds = n->prev_rect,
                             .style = frame->style,
                             .style_fields = frame->style_fields,
                             .content =
                                 {
                                     .multiline = multiline,
                                     .edit_text = multiline ? nullptr : display_text,
                                     .edit_text_x = dx,
                                     .edit_text_y = text_y,
                                     .edit_inset = {.top = pad_y,
                                                    .right = layout->right_inset,
                                                    .bottom = pad_y,
                                                    .left = text_x0},
                                     .show_placeholder = show_placeholder,
                                     .lines = lines,
                                     .line_count = line_count,
                                     .sel_rects = &sel_rect,
                                     .sel_rect_count = sel_rect_count,
                                     .caret = caret_rect,
                                     .show_caret = r->focused && !disabled,
                                     .preedit_underline = preedit_underline,
                                     .has_preedit = has_preedit,
                                     .preedit_clause = preedit_clause,
                                     .error = frame->error,
                                     /* The adornment rides the same inset the
                                      * text does, centred on the box's cross
                                      * axis; the widget owns this point so a
                                      * skin never re-derives the arc inset. */
                                     .icon = opts->leading_icon,
                                     .glyph_size = glyph,
                                     .icon_origin = {roundf(pad_x), roundf((h - glyph) * 0.5f)},
                                 },
                         });

    /* Platform caret and context reporting */
    if (!disabled && r->focused && buf && buf_cap > 1) {
        optics_ui__set_caret_rect(ui, (optics_gfx_rect){
                                          n->prev_rect.x + axis,
                                          n->prev_rect.y + caret_rect.y,
                                          OPTICS_UI_TEXTEDIT_CARET_W,
                                          caret_rect.h,
                                      });
        if (!opts->readonly) {
            ui->text_context = (optics_ui_text_context){
                .field_id = n->id, .password = opts->password, .multiline = multiline};
            if (!opts->password) {
                ui->text_context.utf8 = buf;
                ui->text_context.len = (uint32_t)len;
                ui->text_context.cursor = ts->cursor;
                ui->text_context.selection_anchor = sel_active(ts) ? ts->sel_anchor : ts->cursor;
            }
        }
    }
}
