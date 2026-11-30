/* label.c — unified label widget (text rendering, sizing, UAX#14 wrapping via ADR-0186). */

#include "../internal.h"
#include <string.h>

static void push_line_slice(optics_ui *ui, optics_ui_text_line **lines, int *count, int *cap,
                            const char *text, size_t len, bool ellipsized, float x, float y,
                            float advance, float height, float baseline) {
    if (len == 0 && !ellipsized)
        return;
    if (*count == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        optics_ui_text_line *na = optics_gfx_arena_alloc(&ui->arena, (size_t)nc * sizeof *na);
        if (!na) {
            optics_ui__set_overflow(ui);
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
        optics_ui__set_overflow(ui);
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
                           float weight) {
    if (end <= start)
        return 0.0f;
    const optics_text_style st = {
        .size_px = size, .weight = weight, .family = (optics_text_family)ui->text_family};
    return optics_text_measure(
               ui->text,
               &(optics_text_measure_opts){.utf8 = text + start, .len = end - start, .style = &st})
        .width;
}

optics_ui_response optics_ui_label(optics_ui *ui, const optics_ui_label_opts *opts) {
    optics_ui_label_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    optics_ui_style eff = optics_ui__style_effective(ui);
    const char *text = opts->text ? opts->text : "";

    float size = opts->size;
    if (size <= 0.0f)
        size = optics_ui__style_font_size(ui, &eff, &ui->theme);
    else
        size = optics_ui__font_px(ui, size);

    float padding = (eff.fields & OPTICS_UI_STYLE_PADDING) ? eff.padding : 0.0f;
    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, &ui->theme, 0);
    if (!(eff.fields & OPTICS_UI_STYLE_PADDING))
        rs.padding = 0.0f;

    optics_ui_id id = opts->box.id ? optics_ui__gen_widget_id(ui, opts->box.id)
                                   : optics_ui__gen_widget_id(ui, text);
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};

    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    optics_ui_text_metrics intrinsic = optics_ui__text_measure_label(ui, text, size, opts->weight);
    float max_w = opts->box.max_width;
    /* ELLIPSIS is a single-line policy: a max_width caps the line instead of
     * wrapping it, and the run is fitted to the solved box after layout. */
    const bool ellipsis = opts->overflow == OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS;
    const bool justify = opts->justify && max_w > 0.0f;
    bool wrap = opts->wrap || justify || (max_w > 0.0f && !ellipsis);

    float w = 0.0f;
    float h = 0.0f;
    optics_ui_text_line *lines = nullptr;
    int line_count = 0;

    if (wrap && max_w > 0.0f) {
        float requested_width = max_w;
        w = n->fixed_w > 0.0f ? n->fixed_w
                              : fminf(intrinsic.width + 2.0f * padding, requested_width);
        float content_width = fmaxf(w - 2.0f * padding, 1.0f);
        const optics_text_style tstyle = {
            .size_px = size, .weight = opts->weight, .family = (optics_text_family)ui->text_family};
        const float line_gap = fmaxf(size * 0.25f, 2.0f);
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
                          .align = to_text_align(opts->align, justify)},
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
                optics_ui__set_overflow(ui);
            }
        }

        int line_cap = 0;
        for (uint32_t i = 0; i < para.line_count; i++) {
            const optics_text_line *L = &para.lines[i];
            if (L->run_count > 0 && para.runs && L->first_run + L->run_count <= para.run_count) {
                for (uint32_t r = 0; r < L->run_count; r++) {
                    const optics_text_line_run *R = &para.runs[L->first_run + r];
                    const float adv =
                        measure_slice(ui, text, R->byte_start, R->byte_end, size, opts->weight);
                    push_line_slice(ui, &lines, &line_count, &line_cap, text + R->byte_start,
                                    R->byte_end - R->byte_start, false, padding + R->x,
                                    padding + L->y, adv, L->height, L->baseline);
                }
                continue;
            }
            push_line_slice(ui, &lines, &line_count, &line_cap, text + L->byte_start,
                            L->byte_end - L->byte_start, L->ellipsized, padding + L->x,
                            padding + L->y, L->width, L->height, L->baseline);
        }

        const uint32_t nlines = para.total_lines > 0 ? para.total_lines : 1u;
        float content_height = (float)nlines * font_h;
        if (nlines > 1)
            content_height += (float)(nlines - 1) * line_gap;
        h = n->fixed_h > 0.0f ? n->fixed_h : content_height + 2.0f * padding;
    } else {
        w = (n->fixed_w > 0) ? n->fixed_w : intrinsic.width + 2.0f * padding;
        if (max_w > 0.0f && w > max_w)
            w = max_w;
        h = (n->fixed_h > 0) ? n->fixed_h : intrinsic.height + 2.0f * padding;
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

    optics_ui_response r = (optics_ui_response){.id = id, .rect = n->prev_rect};
    ui->last_response = r;
    return r;
}
