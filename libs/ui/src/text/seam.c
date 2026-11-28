/* seam.c — ui's thin seam over the shared glyph engine.
 *
 * These helpers take a ui (routing to ui->text), apply ui's label
 * conventions (the visible prefix before a "##" id suffix), and convert
 * between ui and glyph metric types. All shaping, layout, caret
 * mapping, and the monospace fallback live in glyph; ui->text is always
 * usable (it degrades internally), so there is no backend branching here. */

#include "../internal.h"

static optics_text_style style_of(const optics_ui *ui, float size_px, float weight) {
    return (optics_text_style){.size_px = size_px,
                               .weight = weight,
                               .family = (optics_text_family)(ui ? ui->text_family : 0)};
}

static optics_ui_text_metrics to_fx(optics_text_metrics m) {
    return (optics_ui_text_metrics){m.width, m.height, m.baseline};
}

optics_ui_text_metrics optics_ui_text_measure(optics_ui *ui,
                                              const optics_ui_text_measure_opts *opts) {
    if (!opts || !opts->utf8 || !opts->utf8[0])
        return (optics_ui_text_metrics){};
    optics_text_style s = style_of(ui, opts->size_px, opts->weight);
    return to_fx(optics_text_measure(
        ui ? ui->text : nullptr,
        &(optics_text_measure_opts){.utf8 = opts->utf8, .len = strlen(opts->utf8), .style = &s}));
}

/* Measure the visible prefix of a label (everything before "##"). glyph
 * takes (ptr, len), so the prefix is passed directly without copying. */
optics_ui_text_metrics optics_ui__text_measure_label(optics_ui *ui, const char *label,
                                                     float size_px, float weight) {
    if (!label)
        return (optics_ui_text_metrics){};
    size_t vlen = optics_ui__label_visible_len(label);
    if (vlen == 0)
        return (optics_ui_text_metrics){};
    optics_text_style s = style_of(ui, size_px, weight);
    return to_fx(
        optics_text_measure(ui ? ui->text : nullptr,
                            &(optics_text_measure_opts){.utf8 = label, .len = vlen, .style = &s}));
}

float optics_ui__text_caret_x(optics_ui *ui, const char *utf8, size_t byte, float size_px,
                              float weight) {
    if (!utf8 || byte == 0)
        return 0.0f;
    optics_text_style s = style_of(ui, size_px, weight);
    return optics_text_x_for_byte(
        ui ? ui->text : nullptr, &(optics_text_x_for_byte_opts){
                                     .utf8 = utf8, .len = strlen(utf8), .byte = byte, .style = &s});
}

size_t optics_ui__text_caret_byte(optics_ui *ui, const char *utf8, float local_x, float size_px,
                                  float weight) {
    if (!utf8 || !utf8[0])
        return 0;
    optics_text_style s = style_of(ui, size_px, weight);
    return optics_text_byte_for_x(
        ui ? ui->text : nullptr,
        &(optics_text_byte_for_x_opts){
            .utf8 = utf8, .len = strlen(utf8), .local_x = local_x, .style = &s});
}

int optics_ui__text_sel_rects(optics_ui *ui, const char *utf8, size_t lo, size_t hi, float size_px,
                              float weight, optics_ui_text_xrange *out, int max) {
    if (!utf8 || lo >= hi || max <= 0)
        return 0;
    optics_text_style s = style_of(ui, size_px, weight);
    return optics_text_selection_rects(ui ? ui->text : nullptr,
                                       &(optics_text_selection_rects_opts){.utf8 = utf8,
                                                                           .len = strlen(utf8),
                                                                           .lo = lo,
                                                                           .hi = hi,
                                                                           .style = &s,
                                                                           .out = out,
                                                                           .max = max});
}

size_t optics_ui__text_caret_visual(optics_ui *ui, const char *utf8, size_t byte, bool forward,
                                    float size_px, float weight) {
    if (!utf8)
        return byte;
    optics_text_style s = style_of(ui, size_px, weight);
    return optics_text_visual_move(
        ui ? ui->text : nullptr,
        &(optics_text_visual_move_opts){
            .utf8 = utf8, .len = strlen(utf8), .byte = byte, .forward = forward, .style = &s});
}

void optics_ui_text_compact(optics_ui *ui) {
    /* Thin forward: the policy (when to call) belongs to the host; the
     * mechanism lives in the engine. See ADR-0072 item 5. */
    if (ui)
        optics_text_compact(ui->text);
}

/* Zero-allocation UTF-8 truncation with U+2026 ellipsis into the frame arena
 * (ADR-0180). Returns the original pointer unchanged when the run already fits
 * within max_width. */
const char *optics_ui__ellipsize_to_arena(optics_ui *ui, const optics_text_style *style,
                                          const char *utf8, size_t len, float max_width,
                                          float *out_advance) {
    float advance_sink = 0.0f;
    if (!out_advance)
        out_advance = &advance_sink;
    *out_advance = 0.0f;
    if (!ui || !style || !utf8 || len == 0)
        return utf8 ? utf8 : "";

    const optics_text_metrics full = optics_text_measure(
        ui->text, &(optics_text_measure_opts){.utf8 = utf8, .len = len, .style = style});
    if (!(max_width > 0.0f) || full.width <= max_width) {
        *out_advance = full.width;
        return utf8;
    }

    static const char ELLIPSIS[] = "\xe2\x80\xa6"; /* U+2026 '…' */
    const size_t ell_len = sizeof ELLIPSIS - 1u;
    const optics_text_metrics ell_m = optics_text_measure(
        ui->text, &(optics_text_measure_opts){.utf8 = ELLIPSIS, .len = ell_len, .style = style});
    if (ell_m.width >= max_width) {
        *out_advance = ell_m.width;
        return ELLIPSIS;
    }

    const float budget = max_width - ell_m.width;
    size_t cut = optics_text_byte_for_x(
        ui->text, &(optics_text_byte_for_x_opts){
                      .utf8 = utf8, .len = len, .local_x = budget, .style = style});
    if (cut > len)
        cut = len;
    /* Clamp back to a UTF-8 codepoint boundary, then step back whole
     * codepoints until the shaped prefix fits (kerning / ligatures can make
     * the hit-tested byte land one cluster too far). */
    while (cut > 0 && cut < len && ((unsigned char)utf8[cut] & 0xc0u) == 0x80u)
        cut--;
    while (cut > 0) {
        const optics_text_metrics pm = optics_text_measure(
            ui->text, &(optics_text_measure_opts){.utf8 = utf8, .len = cut, .style = style});
        if (pm.width <= budget)
            break;
        cut--;
        while (cut > 0 && ((unsigned char)utf8[cut] & 0xc0u) == 0x80u)
            cut--;
    }
    /* Trim trailing ASCII whitespace immediately before the ellipsis. */
    while (cut > 0 && (utf8[cut - 1] == ' ' || utf8[cut - 1] == '\t'))
        cut--;

    char *buf = optics_gfx_arena_alloc(&ui->arena, cut + ell_len + 1u);
    if (!buf) {
        optics_ui__set_overflow(ui);
        *out_advance = full.width;
        return utf8;
    }
    if (cut > 0)
        memcpy(buf, utf8, cut);
    memcpy(buf + cut, ELLIPSIS, ell_len);
    buf[cut + ell_len] = '\0';
    const optics_text_metrics tm = optics_text_measure(
        ui->text, &(optics_text_measure_opts){.utf8 = buf, .len = cut + ell_len, .style = style});
    *out_advance = tm.width;
    return buf;
}

/* Post-layout ellipsis (ADR-0180). Widgets measure their full intrinsic text,
 * so a flex parent can shrink them; only after the solve is the box a run must
 * fit known. Fitting here — rather than against last frame's rect at build
 * time — means the truncation is never a frame late, never needs a follow-up
 * frame to settle (a demand-driven host may not schedule one), and tracks a
 * growing box as precisely as a shrinking one. */
void optics_ui__text_fit_resolve(optics_ui *ui) {
    if (!ui)
        return;
    for (uint32_t i = 0; i < ui->text_fit_count; i++) {
        const optics_ui_text_fit *fit = &ui->text_fits[i];
        optics_ui_node *n = fit->node;
        if (!n || !n->cmds || fit->cmd >= n->cmd_count)
            continue;
        optics_ui_draw_cmd *c = &n->cmds[fit->cmd];
        if (c->kind != OPTICS_UI_DRAW_TEXT || !c->text || !c->text[0])
            continue;
        const float avail = n->final_rect.w - c->text_fit_inset;
        const size_t vlen = optics_ui__label_visible_len(c->text);
        if (vlen == 0)
            continue;
        const optics_text_style style = {
            .size_px = c->text_size,
            .weight = c->text_weight,
            .family = (optics_text_family)c->text_family,
        };
        float advance = c->text_advance;
        if (!(advance > 0.0f))
            advance = optics_text_measure(ui->text, &(optics_text_measure_opts){.utf8 = c->text,
                                                                                .len = vlen,
                                                                                .style = &style})
                          .width;
        if (!(avail > 0.0f) || advance <= avail) {
            c->text_advance = advance;
            continue;
        }
        float fitted = 0.0f;
        c->text = optics_ui__ellipsize_to_arena(ui, &style, c->text, vlen, avail, &fitted);
        c->text_advance = fitted;
        /* A trailing-anchored run carries its extent in rel.w; keep it equal
         * to the run it now paints. */
        if (c->text_anchor_end)
            c->rel.w = fitted;
        /* Fold the fitted run into the node's change hash so a re-fit that
         * changes pixels without moving the box still dirties the node. */
        uint32_t bits = 0;
        memcpy(&bits, &fitted, sizeof bits);
        n->cmd_hash = n->cmd_hash * 31u + bits + (uint32_t)vlen;
    }
}
