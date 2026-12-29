/* label.c — unified label widget (text rendering, sizing, UAX#14 wrapping via ADR-0186). */

#include "../input/input.h"
#include "../internal.h"
#include "../layout/geometry.h"
#include "../layout/solve.h"
#include "../skin/skin.h"
#include "../store/node.h"
#include "../style/style.h"
#include "../text/seam.h"
#include <math.h>
#include <string.h>

struct optics_ui_wrap_label {
    const char *text;
    const optics_ui_text_span *spans;
    uint32_t span_count;
    uint32_t hovered_span;
    float text_size;
    float text_weight;
    float line_gap;
    float padding;
    float laid_width;
    optics_ui_align align;
    bool justify;
    int text_family;
    optics_ui_style_resolved style;
    uint32_t style_fields;
    optics_ui_text_metrics intrinsic;
};

static float resolve_line_gap(optics_ui *ui, float size, float requested) {
    if (isfinite(requested) && requested > 0.0f)
        return optics_ui__font_px(ui, requested);
    return fmaxf(size * 0.25f, 2.0f);
}

static bool has_interactive_span(const optics_ui_text_span *spans, uint32_t count) {
    if (!spans)
        return false;
    for (uint32_t i = 0; i < count; i++) {
        if (spans[i].interactive)
            return true;
    }
    return false;
}

static void push_line_slice(optics_ui *ui, optics_ui_text_line **lines, int *count, int *cap,
                            const char *text, size_t len, bool ellipsized, float x, float y,
                            float advance, float height, float baseline) {
    if (len == 0 && !ellipsized)
        return;
    if (*count == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        optics_ui_text_line *na = optics_gfx_arena_alloc(&ui->arena, (size_t)nc * sizeof *na);
        if (!na) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
        if (*lines)
            memcpy(na, *lines, (size_t)*count * sizeof *na);
        *lines = na;
        *cap = nc;
    }
    const size_t suffix = ellipsized ? 3u : 0u;
    char *line = optics_gfx_arena_alloc(&ui->arena, len + suffix + 1u);
    if (!line) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        return;
    }
    if (len > 0)
        memcpy(line, text, len);
    if (ellipsized) {
        line[len] = '\xe2';
        line[len + 1] = '\x80';
        line[len + 2] = '\xa6';
    }
    line[len + suffix] = '\0';
    (*lines)[*count] = (optics_ui_text_line){
        .text = line, .x = x, .y = y, .advance = advance, .height = height, .baseline = baseline};
    (*count)++;
}

static optics_text_align to_text_align(optics_ui_align a, bool justify) {
    if (justify)
        return OPTICS_TEXT_ALIGN_JUSTIFY;
    if (a == OPTICS_UI_CENTER)
        return OPTICS_TEXT_ALIGN_CENTER;
    if (a == OPTICS_UI_END)
        return OPTICS_TEXT_ALIGN_END;
    return OPTICS_TEXT_ALIGN_START;
}

static float measure_slice(optics_ui *ui, const char *text, size_t start, size_t end, float size,
                           float weight, int text_family) {
    if (end <= start)
        return 0.0f;
    const optics_text_style st = {
        .size_px = size, .weight = weight, .family = (optics_text_family)text_family};
    return optics_text_measure(
               ui->text,
               &(optics_text_measure_opts){.utf8 = text + start, .len = end - start, .style = &st})
        .width;
}

/* Lay out a label with styled spans through the paragraph engine and emit one
 * slice per run (ADR-0204). `max_width` <= 0 lays out unconstrained. Returns
 * the content extent. Slices match plain wrapped labels: drawn from the line
 * top with the inter-line gap below, so one-span text looks identical. */
typedef struct spanned_layout {
    optics_ui_text_line *lines;
    uint32_t *line_spans;
    int line_count;
    float width;
    float height;
} spanned_layout;

static spanned_layout layout_spanned(optics_ui *ui, const optics_ui_text_span *ui_spans,
                                     uint32_t span_count, const char *text, float size,
                                     float weight, int text_family, float line_gap, float padding,
                                     float max_width, optics_text_align align, bool ellipsis,
                                     uint32_t hovered_span, bool emit, bool record_spans) {
    spanned_layout out = {};
    const size_t len = strlen(text);
    const uint32_t ns = span_count;
    optics_text_span *spans = optics_gfx_arena_alloc(&ui->arena, (size_t)ns * sizeof *spans);
    if (!spans) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        return out;
    }
    for (uint32_t i = 0; i < ns; i++) {
        const optics_ui_text_span *s = &ui_spans[i];
        spans[i] = (optics_text_span){
            .byte_end = s->byte_end,
            .style = {.size_px = s->size > 0.0f ? optics_ui__font_px(ui, s->size) : 0.0f,
                      .weight = s->weight > 0.0f ? s->weight : 0.0f,
                      .family = (optics_text_family)s->family,
                      .italic = s->italic},
        };
    }
    const optics_text_style base = {
        .size_px = size, .weight = weight, .family = (optics_text_family)text_family};

    optics_text_line stack_lines[32];
    optics_text_line_run stack_runs[64];
    optics_text_paragraph para = {};
    optics_text_paragraph_layout_opts lopts = {
        .paragraph = {.utf8 = text,
                      .len = len,
                      .style = &base,
                      .max_width = max_width,
                      .line_gap = line_gap,
                      .align = align,
                      .max_lines = ellipsis ? 1u : 0u,
                      .overflow =
                          ellipsis ? OPTICS_TEXT_OVERFLOW_ELLIPSIS : OPTICS_TEXT_OVERFLOW_CLIP,
                      .spans = spans,
                      .span_count = ns},
        .lines = stack_lines,
        .line_capacity = 32,
        .runs = stack_runs,
        .run_capacity = 64,
    };
    if (optics_text_paragraph_layout(ui->text, &lopts, &para) != OPTICS_GFX_OK)
        return out; /* invalid spans: the label draws nothing */
    if (emit && (para.total_lines > para.line_count || para.total_runs > para.run_count)) {
        optics_text_line *al =
            optics_gfx_arena_alloc(&ui->arena, (size_t)para.total_lines * sizeof *al);
        optics_text_line_run *ar =
            optics_gfx_arena_alloc(&ui->arena, (size_t)para.total_runs * sizeof *ar);
        if (!al || !ar) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return out;
        }
        lopts.lines = al;
        lopts.line_capacity = para.total_lines;
        lopts.runs = ar;
        lopts.run_capacity = para.total_runs;
        (void)optics_text_paragraph_layout(ui->text, &lopts, &para);
    }
    out.width = para.width;
    out.height = para.total_lines > 0 ? para.height - line_gap : 0.0f;
    if (!emit)
        return out;

    int cap = 0;
    uint32_t span_cap = 0;
    for (uint32_t i = 0; i < para.line_count; i++) {
        const optics_text_line *L = &para.lines[i];
        float last_x = -1.0f;
        uint32_t last = UINT32_MAX; /* the visually last run carries an ellipsis */
        for (uint32_t r = 0; r < L->run_count; r++)
            if (para.runs[L->first_run + r].x >= last_x) {
                last_x = para.runs[L->first_run + r].x;
                last = r;
            }
        for (uint32_t r = 0; r < L->run_count; r++) {
            const optics_text_line_run *R = &para.runs[L->first_run + r];
            const optics_ui_text_span *us = &ui_spans[R->span];
            const optics_text_span *ts = &spans[R->span];
            const optics_text_style st = {
                .size_px = ts->style.size_px > 0.0f ? ts->style.size_px : size,
                .weight = ts->style.weight > 0.0f ? ts->style.weight : weight,
                .family = ts->style.family != OPTICS_TEXT_FAMILY_DEFAULT
                              ? ts->style.family
                              : (optics_text_family)text_family,
                .italic = ts->style.italic};
            const bool ell = L->ellipsized && r == last;
            const size_t n = R->byte_end - R->byte_start;
            float adv =
                optics_text_measure(ui->text,
                                    &(optics_text_measure_opts){
                                        .utf8 = text + R->byte_start, .len = n, .style = &st})
                    .width;
            if (ell)
                adv += optics_text_measure(ui->text,
                                           &(optics_text_measure_opts){
                                               .utf8 = "\xe2\x80\xa6", .len = 3, .style = &st})
                           .width;
            const int before = out.line_count;
            push_line_slice(ui, &out.lines, &out.line_count, &cap, text + R->byte_start, n, ell,
                            padding + R->x, padding + L->y, adv, L->height - line_gap,
                            L->baseline - line_gap * 0.5f);
            if (out.line_count > before) {
                optics_ui_text_line *slice = &out.lines[out.line_count - 1];
                slice->rise = R->y - line_gap * 0.5f;
                slice->size = ts->style.size_px;
                slice->weight = ts->style.weight;
                slice->color = us->color;
                slice->background = us->background;
                slice->family = us->family;
                slice->italic = us->italic;
                slice->underline = us->underline || (us->interactive && R->span == hovered_span);
                slice->strikethrough = us->strikethrough;
                if (record_spans) {
                    if ((uint32_t)out.line_count > span_cap) {
                        uint32_t nc = span_cap ? span_cap * 2u : 8u;
                        while (nc < (uint32_t)out.line_count)
                            nc *= 2u;
                        uint32_t *ns_arr =
                            optics_gfx_arena_alloc(&ui->arena, (size_t)nc * sizeof *ns_arr);
                        if (!ns_arr) {
                            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
                            record_spans = false;
                        } else {
                            if (out.line_spans)
                                memcpy(ns_arr, out.line_spans, (size_t)before * sizeof *ns_arr);
                            out.line_spans = ns_arr;
                            span_cap = nc;
                        }
                    }
                    if (record_spans)
                        out.line_spans[out.line_count - 1] = R->span;
                }
            }
        }
    }
    return out;
}

/* An inherited whole-label span is plain text. Use the same placement and
 * fitting against the solved box, including alignment after parent layout. */
static bool label_has_styled_spans(const optics_ui_label_opts *opts, const char *text) {
    if (!opts->spans || opts->span_count == 0)
        return false;
    if (opts->span_count == 1) {
        const optics_ui_text_span *span = opts->spans;
        if (span->size <= 0.0f && span->weight <= 0.0f &&
            span->family == OPTICS_UI_TEXT_FAMILY_DEFAULT && !span->italic && !span->underline &&
            !span->strikethrough && !span->interactive && !span->color && !span->background)
            return false;
    }
    /* Spans must partition the text on UTF-8 boundaries. Invalid spans
     * fall back to the plain label. */
    const size_t len = strlen(text);
    size_t prev = 0;
    for (uint32_t i = 0; i < opts->span_count; i++) {
        const size_t end = opts->spans[i].byte_end;
        if (end < prev || end > len || (end < len && ((unsigned char)text[end] & 0xC0u) == 0x80u))
            return false;
        prev = end;
    }
    return prev == len;
}

static void layout_plain_paragraph(optics_ui *ui, const char *text, float size, float weight,
                                   int text_family, float line_gap, float padding,
                                   optics_ui_align align, bool justify, float content_width,
                                   optics_ui_text_line **out_lines, int *out_line_count,
                                   float *out_content_height) {
    const optics_text_style tstyle = {
        .size_px = size, .weight = weight, .family = (optics_text_family)text_family};
    const optics_text_metrics ref_m = optics_text_measure(
        ui->text, &(optics_text_measure_opts){.utf8 = "Ag", .len = 2, .style = &tstyle});
    const float font_h = ref_m.height > 0.0f ? ref_m.height : size;
    const float line_step = font_h + line_gap;

    optics_text_line stack_lines[64];
    optics_text_line *para_lines = stack_lines;
    uint32_t para_cap = 64u;
    const size_t len = strlen(text);
    optics_text_paragraph para = {};
    optics_text_paragraph_layout_opts lopts = {
        .paragraph = {.utf8 = text,
                      .len = len,
                      .style = &tstyle,
                      .max_width = content_width,
                      .line_height = line_step,
                      .align = to_text_align(align, justify)},
        .lines = para_lines,
        .line_capacity = para_cap,
    };
    (void)optics_text_paragraph_layout(ui->text, &lopts, &para);
    /* Justified lines need their run offsets; line entries index the run
     * array, so the buffer must hold every run before the model is used. */
    const bool want_runs = lopts.paragraph.align == OPTICS_TEXT_ALIGN_JUSTIFY;
    if (para.total_lines > para_cap || (want_runs && para.total_runs > 0)) {
        const uint32_t want_lines = para.total_lines > 0 ? para.total_lines : 1u;
        optics_text_line *arena_lines =
            optics_gfx_arena_alloc(&ui->arena, (size_t)want_lines * sizeof *arena_lines);
        optics_text_line_run *arena_runs =
            want_runs ? optics_gfx_arena_alloc(
                            &ui->arena, (size_t)(para.total_runs > 0 ? para.total_runs : 1u) *
                                            sizeof *arena_runs)
                      : nullptr;
        if (arena_lines && (!want_runs || arena_runs)) {
            lopts.lines = arena_lines;
            lopts.line_capacity = want_lines;
            lopts.runs = arena_runs;
            lopts.run_capacity = para.total_runs;
            (void)optics_text_paragraph_layout(ui->text, &lopts, &para);
        } else {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        }
    }

    optics_ui_text_line *lines = nullptr;
    int line_count = 0;
    int line_cap = 0;
    for (uint32_t i = 0; i < para.line_count; i++) {
        const optics_text_line *L = &para.lines[i];
        if (L->run_count > 0 && para.runs && L->first_run + L->run_count <= para.run_count) {
            for (uint32_t r = 0; r < L->run_count; r++) {
                const optics_text_line_run *R = &para.runs[L->first_run + r];
                const float adv =
                    measure_slice(ui, text, R->byte_start, R->byte_end, size, weight, text_family);
                push_line_slice(ui, &lines, &line_count, &line_cap, text + R->byte_start,
                                R->byte_end - R->byte_start, false, padding + R->x, padding + L->y,
                                adv, L->height, L->baseline);
            }
            continue;
        }
        push_line_slice(ui, &lines, &line_count, &line_cap, text + L->byte_start,
                        L->byte_end - L->byte_start, L->ellipsized, padding + L->x, padding + L->y,
                        L->width, L->height, L->baseline);
    }

    const uint32_t nlines = para.total_lines > 0 ? para.total_lines : 1u;
    float content_height = (float)nlines * font_h;
    if (nlines > 1)
        content_height += (float)(nlines - 1) * line_gap;
    *out_lines = lines;
    *out_line_count = line_count;
    *out_content_height = content_height;
}

void optics_ui__label_reflow(optics_ui_node *n, float avail_w) {
    if (!n || !n->wrap_label || !n->ui || !(avail_w > 0.0f))
        return;
    optics_ui *ui = n->ui;
    optics_ui_wrap_label *wl = n->wrap_label;
    const float target_w = (n->max_w > 0.0f && avail_w > n->max_w) ? n->max_w : avail_w;
    if (fabsf(target_w - wl->laid_width) <= 0.5f)
        return;

    const float intrinsic_w = wl->intrinsic.width + 2.0f * wl->padding;
    /* Already fits on one line and was never wrapped: nothing to reflow. */
    if (wl->laid_width <= 0.0f && intrinsic_w <= target_w + 0.5f)
        return;
    /* Already laid out at a wider bound and still fits unwrapped inside target_w. */
    if (wl->laid_width > 0.0f && intrinsic_w <= target_w + 0.5f &&
        intrinsic_w <= wl->laid_width + 0.5f)
        return;

    const float content_width = fmaxf(target_w - 2.0f * wl->padding, 1.0f);
    optics_ui_text_line *lines = nullptr;
    int line_count = 0;
    float content_height = 0.0f;
    if (wl->spans && wl->span_count > 0) {
        const spanned_layout laid = layout_spanned(
            ui, wl->spans, wl->span_count, wl->text, wl->text_size, wl->text_weight,
            wl->text_family, wl->line_gap, wl->padding, content_width,
            to_text_align(wl->align, wl->justify), false, wl->hovered_span, true, false);
        lines = laid.lines;
        line_count = laid.line_count;
        content_height = laid.height;
    } else {
        layout_plain_paragraph(ui, wl->text, wl->text_size, wl->text_weight, wl->text_family,
                               wl->line_gap, wl->padding, wl->align, wl->justify, content_width,
                               &lines, &line_count, &content_height);
    }

    const float new_w = n->fixed_w > 0.0f ? n->fixed_w : fminf(intrinsic_w, target_w);
    const float new_h = n->fixed_h > 0.0f ? n->fixed_h : content_height + 2.0f * wl->padding;
    const float prev_h = n->measured.y;

    n->cmds = nullptr;
    n->cmd_count = 0;
    n->cmd_hash = 0;
    optics_ui__skin_emit(ui, n,
                         &(optics_ui_widget_record){
                             .kind = OPTICS_UI_WIDGET_LABEL,
                             .state = 0,
                             .bounds = {0, 0, new_w, new_h},
                             .last_bounds = n->prev_rect,
                             .style = wl->style,
                             .style_fields = wl->style_fields,
                             .content =
                                 {
                                     .label = wl->text,
                                     .text = wl->intrinsic,
                                     .text_size = wl->text_size,
                                     .text_weight = wl->text_weight,
                                     .align = wl->align,
                                     .lines = lines,
                                     .line_count = line_count,
                                     .overflow = OPTICS_UI_TEXT_OVERFLOW_CLIP,
                                 },
                         });

    wl->laid_width = target_w;
    n->measured.x = new_w;
    if (fabsf(new_h - prev_h) > 0.5f) {
        n->measured.y = new_h;
        n->final_rect.h = new_h;
        ui->layout_retry = true;
    }
}

optics_ui_response optics_ui_label(optics_ui *ui, const optics_ui_label_opts *opts) {
    optics_ui_label_opts default_opts = {};
    if (!opts)
        opts = &default_opts;
    if (opts->out_hovered_span)
        *opts->out_hovered_span = UINT32_MAX;
    if (opts->out_clicked_span)
        *opts->out_clicked_span = UINT32_MAX;

    optics_ui__apply_box(ui, opts->box);
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    ui->next_disabled = false;
    ui->next_error = false;
    optics_ui_style eff = optics_ui__style_effective(ui);
    const char *text = opts->text ? opts->text : "";

    float size = opts->size;
    if (size <= 0.0f)
        size = optics_ui__style_font_size(ui, &eff, &ui->theme);
    else
        size = optics_ui__font_px(ui, size);
    const float line_gap = resolve_line_gap(ui, size, opts->line_gap);

    float padding = (eff.fields & OPTICS_UI_STYLE_PADDING) ? eff.padding : 0.0f;
    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, &ui->theme, 0);
    if (!(eff.fields & OPTICS_UI_STYLE_PADDING))
        rs.padding = 0.0f;

    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, nullptr, "label");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};

    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    const bool spanned = label_has_styled_spans(opts, text);
    optics_ui_text_metrics intrinsic = {};
    if (spanned) {
        const spanned_layout probe = layout_spanned(
            ui, opts->spans, opts->span_count, text, size, opts->weight, ui->text_family, line_gap,
            0.0f, 0.0f, OPTICS_TEXT_ALIGN_START, false, UINT32_MAX, false, false);
        intrinsic = (optics_ui_text_metrics){.width = probe.width, .height = probe.height};
    } else {
        intrinsic = optics_ui__text_measure(ui, text, size, opts->weight);
    }
    float max_w = opts->box.max_width;
    /* ELLIPSIS is a single-line policy: a max_width caps the line instead of
     * wrapping it, and the run is fitted to the solved box after layout. */
    const bool ellipsis = opts->overflow == OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS;
    const bool justify = opts->justify && (max_w > 0.0f || n->fixed_w > 0.0f);
    bool wrap = opts->wrap || justify || (max_w > 0.0f && !ellipsis);

    uint32_t hit_span = UINT32_MAX;
    uint32_t hovered_span = UINT32_MAX;
    uint32_t clicked_span = UINT32_MAX;
    const bool is_touch = ui->input.pointer_kind == OPTICS_UI_POINTER_TOUCH;
    if (spanned && !disabled && has_interactive_span(opts->spans, opts->span_count)) {
        const bool inside = n->has_prev && optics_ui__point_in(ui->input.cursor, n->prev_rect) &&
                            !optics_ui__point_clipped_by_scroll(n, ui->input.cursor) &&
                            !optics_ui__widget_occluded(ui, n);
        if (ui->active_id != n->id)
            n->active_span_plus1 = 0;
        if (inside || ui->active_id == n->id) {
            float hit_w = 0.0f;
            const float prev_w = (n->has_prev && n->prev_rect.w > 0.0f) ? n->prev_rect.w : 0.0f;
            if (wrap && !ellipsis) {
                if (prev_w > 0.0f && (intrinsic.width + 2.0f * padding > prev_w + 0.5f ||
                                      max_w > 0.0f || n->fixed_w > 0.0f)) {
                    const float eff_w = (max_w > 0.0f && prev_w > max_w) ? max_w : prev_w;
                    const float box_w = n->fixed_w > 0.0f
                                            ? n->fixed_w
                                            : fminf(intrinsic.width + 2.0f * padding, eff_w);
                    hit_w = fmaxf(box_w - 2.0f * padding, 1.0f);
                } else if (max_w > 0.0f || n->fixed_w > 0.0f) {
                    const float req_w = max_w > 0.0f ? max_w : n->fixed_w;
                    const float box_w = n->fixed_w > 0.0f
                                            ? n->fixed_w
                                            : fminf(intrinsic.width + 2.0f * padding, req_w);
                    hit_w = fmaxf(box_w - 2.0f * padding, 1.0f);
                }
            } else if (ellipsis && max_w > 0.0f && intrinsic.width + 2.0f * padding > max_w) {
                hit_w = fmaxf(max_w - 2.0f * padding, 1.0f);
            }
            const spanned_layout hit_laid = layout_spanned(
                ui, opts->spans, opts->span_count, text, size, opts->weight, ui->text_family,
                line_gap, padding, hit_w, to_text_align(opts->align, justify),
                ellipsis && hit_w > 0.0f, UINT32_MAX, true, true);
            if (inside && hit_laid.line_spans) {
                const float lx = ui->input.cursor.x - n->prev_rect.x;
                const float ly = ui->input.cursor.y - n->prev_rect.y;
                for (int i = 0; i < hit_laid.line_count; i++) {
                    const optics_ui_text_line *sl = &hit_laid.lines[i];
                    const uint32_t sp = hit_laid.line_spans[i];
                    if (sp < opts->span_count && opts->spans[sp].interactive && lx >= sl->x &&
                        lx <= sl->x + sl->advance && ly >= sl->y &&
                        ly <= sl->y + sl->height + 2.0f) {
                        hit_span = sp;
                        break;
                    }
                }
            }
            if (!is_touch)
                hovered_span = hit_span;
            if (hovered_span != UINT32_MAX)
                optics_ui__node_set_cursor(n, OPTICS_UI_CURSOR_POINTER);

            const int L = OPTICS_UI_MOUSE_LEFT;
            if (ui->active_id == n->id) {
                if (ui->input.mouse_released[L] || !ui->input.mouse_down[L]) {
                    if (ui->input.mouse_released[L] && hit_span != UINT32_MAX &&
                        n->active_span_plus1 == hit_span + 1u) {
                        clicked_span = hit_span;
                        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_CLICK, n->id,
                                                 OPTICS_UI_ROLE_LINK, 0, 0.0f);
                    }
                    ui->active_id = 0;
                    n->active_span_plus1 = 0;
                }
            } else if (hit_span != UINT32_MAX && ui->input.mouse_pressed[L]) {
                ui->active_id = n->id;
                n->active_span_plus1 = hit_span + 1u;
                optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_PRESS, n->id, OPTICS_UI_ROLE_LINK,
                                         0, 0.0f);
                if (ui->input.mouse_released[L]) {
                    clicked_span = hit_span;
                    optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_CLICK, n->id,
                                             OPTICS_UI_ROLE_LINK, 0, 0.0f);
                    ui->active_id = 0;
                    n->active_span_plus1 = 0;
                }
            }
        }
    } else if (ui->active_id == n->id) {
        ui->active_id = 0;
        n->active_span_plus1 = 0;
    } else {
        n->active_span_plus1 = 0;
    }

    float w = 0.0f;
    float h = 0.0f;
    optics_ui_text_line *lines = nullptr;
    int line_count = 0;

    if (spanned) {
        const bool has_bound = max_w > 0.0f || n->fixed_w > 0.0f;
        const bool wraps = wrap && has_bound && !ellipsis;
        if (n->fixed_w > 0.0f) {
            w = n->fixed_w;
        } else {
            w = intrinsic.width + 2.0f * padding;
            if (max_w > 0.0f && w > max_w)
                w = max_w;
        }
        const bool fits = !has_bound || intrinsic.width + 2.0f * padding <= w;
        const float content_width = fmaxf(w - 2.0f * padding, 1.0f);
        const spanned_layout laid = layout_spanned(
            ui, opts->spans, opts->span_count, text, size, opts->weight, ui->text_family, line_gap,
            padding, wraps || (ellipsis && !fits) ? content_width : 0.0f,
            to_text_align(opts->align, justify), ellipsis && !wraps && !fits, hovered_span, true,
            false);
        lines = laid.lines;
        line_count = laid.line_count;
        h = n->fixed_h > 0.0f ? n->fixed_h : laid.height + 2.0f * padding;
        if (wrap && n->fixed_w <= 0.0f && !ellipsis) {
            const size_t tlen = strlen(text);
            char *tcopy = optics_gfx_arena_alloc(&ui->arena, tlen + 1u);
            optics_ui_text_span *scopy =
                optics_gfx_arena_alloc(&ui->arena, (size_t)opts->span_count * sizeof *scopy);
            optics_ui_wrap_label *wl = optics_gfx_arena_alloc(&ui->arena, sizeof *wl);
            if (tcopy && scopy && wl) {
                memcpy(tcopy, text, tlen + 1u);
                memcpy(scopy, opts->spans, (size_t)opts->span_count * sizeof *scopy);
                *wl = (optics_ui_wrap_label){
                    .text = tcopy,
                    .spans = scopy,
                    .span_count = opts->span_count,
                    .hovered_span = hovered_span,
                    .text_size = size,
                    .text_weight = opts->weight,
                    .line_gap = line_gap,
                    .padding = padding,
                    .laid_width = has_bound ? w : 0.0f,
                    .align = opts->align,
                    .justify = justify,
                    .text_family = ui->text_family,
                    .style = rs,
                    .style_fields = eff.fields,
                    .intrinsic = intrinsic,
                };
                n->wrap_label = wl;
            } else {
                optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            }
        }
    } else if (wrap && (max_w > 0.0f || n->fixed_w > 0.0f)) {
        float requested_width = max_w > 0.0f ? max_w : n->fixed_w;
        w = n->fixed_w > 0.0f ? n->fixed_w
                              : fminf(intrinsic.width + 2.0f * padding, requested_width);
        float content_width = fmaxf(w - 2.0f * padding, 1.0f);
        float content_height = 0.0f;
        layout_plain_paragraph(ui, text, size, opts->weight, ui->text_family, line_gap, padding,
                               opts->align, justify, content_width, &lines, &line_count,
                               &content_height);
        h = n->fixed_h > 0.0f ? n->fixed_h : content_height + 2.0f * padding;
        if (n->fixed_w <= 0.0f && !ellipsis) {
            const size_t tlen = strlen(text);
            char *tcopy = optics_gfx_arena_alloc(&ui->arena, tlen + 1u);
            optics_ui_wrap_label *wl = optics_gfx_arena_alloc(&ui->arena, sizeof *wl);
            if (tcopy && wl) {
                memcpy(tcopy, text, tlen + 1u);
                *wl = (optics_ui_wrap_label){
                    .text = tcopy,
                    .hovered_span = UINT32_MAX,
                    .text_size = size,
                    .text_weight = opts->weight,
                    .line_gap = line_gap,
                    .padding = padding,
                    .laid_width = w,
                    .align = opts->align,
                    .justify = justify,
                    .text_family = ui->text_family,
                    .style = rs,
                    .style_fields = eff.fields,
                    .intrinsic = intrinsic,
                };
                n->wrap_label = wl;
            } else {
                optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            }
        }
    } else {
        w = (n->fixed_w > 0) ? n->fixed_w : intrinsic.width + 2.0f * padding;
        if (max_w > 0.0f && w > max_w)
            w = max_w;
        h = (n->fixed_h > 0) ? n->fixed_h : intrinsic.height + 2.0f * padding;
        if (wrap && !spanned && !ellipsis) {
            const size_t tlen = strlen(text);
            char *tcopy = optics_gfx_arena_alloc(&ui->arena, tlen + 1u);
            optics_ui_wrap_label *wl = optics_gfx_arena_alloc(&ui->arena, sizeof *wl);
            if (tcopy && wl) {
                memcpy(tcopy, text, tlen + 1u);
                *wl = (optics_ui_wrap_label){
                    .text = tcopy,
                    .hovered_span = UINT32_MAX,
                    .text_size = size,
                    .text_weight = opts->weight,
                    .line_gap = line_gap,
                    .padding = padding,
                    .laid_width = 0.0f,
                    .align = opts->align,
                    .justify = justify,
                    .text_family = ui->text_family,
                    .style = rs,
                    .style_fields = eff.fields,
                    .intrinsic = intrinsic,
                };
                n->wrap_label = wl;
            } else {
                optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            }
        }
    }
    n->measured = (optics_gfx_point){w, h};

    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_LABEL, text, nullptr, 0);

    optics_ui__skin_emit(
        ui, n,
        &(optics_ui_widget_record){
            .kind = OPTICS_UI_WIDGET_LABEL,
            .state = 0,
            .bounds = {0, 0, w, h},
            .last_bounds = n->prev_rect,
            .style = rs,
            .style_fields = eff.fields,
            .content =
                {
                    .label = text,
                    .text = intrinsic,
                    .text_size = size,
                    .text_weight = opts->weight,
                    .align = opts->align,
                    .lines = lines,
                    .line_count = line_count,
                    .overflow = lines ? OPTICS_UI_TEXT_OVERFLOW_CLIP : opts->overflow,
                },
        });

    if (opts->out_hovered_span)
        *opts->out_hovered_span = hovered_span;
    if (opts->out_clicked_span)
        *opts->out_clicked_span = clicked_span;

    optics_ui_response r = (optics_ui_response){
        .id = id,
        .rect = n->prev_rect,
        .hovered = hovered_span != UINT32_MAX,
        .pressed = ui->active_id == n->id && n->active_span_plus1 != 0,
        .clicked = clicked_span != UINT32_MAX,
    };
    ui->last_response = r;
    return r;
}
