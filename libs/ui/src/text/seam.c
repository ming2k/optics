/* seam.c — ui's thin seam over the shared text engine (liboptics_text).
 *
 * These helpers take a ui (routing to ui->text) and convert between ui and
 * text metric types. Text is always literal: a keyed widget reduces its
 * "##" label to the visible prefix before it reaches here (ADR-0203). All shaping, layout, caret
 * mapping, and the monospace fallback live in liboptics_text; ui->text is always
 * usable (it degrades internally), so there is no backend branching here. */

#include "seam.h"
#include "../internal.h"
#include "../render/drawlist.h"
#include "../store/node.h"

static_assert((uint32_t)OPTICS_UI_TEXT_FAMILY_CUSTOM_BASE ==
                  (uint32_t)OPTICS_TEXT_FAMILY_CUSTOM_BASE,
              "ui and text custom font family base must match");
static_assert((uint32_t)OPTICS_UI_MAX_CUSTOM_FAMILIES == (uint32_t)OPTICS_TEXT_MAX_CUSTOM_FAMILIES,
              "ui and text custom font family ceiling must match");
static_assert((uint32_t)OPTICS_UI_MAX_FACES_PER_FAMILY ==
                  (uint32_t)OPTICS_TEXT_MAX_FACES_PER_FAMILY,
              "ui and text custom font face ceiling must match");

static optics_text_style style_of(const optics_ui *ui, float size_px, float weight) {
    return (optics_text_style){.size_px = size_px,
                               .weight = weight,
                               .family = (optics_text_family)(ui ? ui->text_family : 0)};
}

static optics_ui_text_metrics to_ui_metrics(optics_text_metrics m) {
    return (optics_ui_text_metrics){m.width, m.height, m.baseline};
}

optics_ui_text_metrics optics_ui_text_measure(optics_ui *ui,
                                              const optics_ui_text_measure_opts *opts) {
    if (!opts || !opts->utf8 || !opts->utf8[0])
        return (optics_ui_text_metrics){};
    optics_text_style s = style_of(ui, opts->size_px, opts->weight);
    return to_ui_metrics(optics_text_measure(
        ui ? ui->text : nullptr,
        &(optics_text_measure_opts){.utf8 = opts->utf8, .len = strlen(opts->utf8), .style = &s}));
}

/* Measure `text` literally with the frame's family. */
optics_ui_text_metrics optics_ui__text_measure(optics_ui *ui, const char *text, float size_px,
                                               float weight) {
    if (!text || !text[0])
        return (optics_ui_text_metrics){};
    optics_text_style s = style_of(ui, size_px, weight);
    return to_ui_metrics(optics_text_measure(
        ui ? ui->text : nullptr,
        &(optics_text_measure_opts){.utf8 = text, .len = strlen(text), .style = &s}));
}

void optics_ui_text_compact(optics_ui *ui) {
    /* Thin forward: the policy (when to call) belongs to the host; the
     * mechanism lives in the engine. See ADR-0072 item 5. */
    if (ui)
        optics_text_compact(ui->text);
}

optics_gfx_result optics_ui_register_font_family(optics_ui *ui,
                                                 const optics_ui_font_family_desc *desc,
                                                 optics_ui_text_family *out_family) {
    if (!ui || !desc || !out_family || !desc->faces || desc->face_count == 0 ||
        desc->face_count > OPTICS_TEXT_MAX_FACES_PER_FAMILY)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_family = OPTICS_UI_TEXT_FAMILY_DEFAULT;
    if (!ui->text)
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    optics_text_font_face_desc faces[OPTICS_TEXT_MAX_FACES_PER_FAMILY];
    for (size_t i = 0; i < desc->face_count; i++) {
        faces[i] = (optics_text_font_face_desc){
            .bytes = desc->faces[i].bytes,
            .size = desc->faces[i].size,
            .face_index = desc->faces[i].face_index,
            .weight = desc->faces[i].weight,
            .italic = desc->faces[i].italic,
        };
    }
    const optics_text_font_family_desc tdesc = {
        .faces = faces,
        .face_count = desc->face_count,
        .fallback = (optics_text_family)desc->fallback,
    };
    optics_text_family registered = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_gfx_result rc = optics_text_register_font_family(ui->text, &tdesc, &registered);
    if (rc == OPTICS_GFX_OK)
        *out_family = (optics_ui_text_family)registered;
    return rc;
}

void optics_ui_unregister_font_family(optics_ui *ui, optics_ui_text_family family) {
    if (!ui)
        return;
    if (ui->text_family == (int)family)
        ui->text_family = OPTICS_UI_TEXT_FAMILY_DEFAULT;
    if ((uint32_t)family >= (uint32_t)OPTICS_UI_TEXT_FAMILY_CUSTOM_BASE)
        ui->font_epoch++;
    if (ui->text)
        optics_text_unregister_font_family(ui->text, (optics_text_family)family);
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

    /* ADR-0186: truncation is the paragraph authority's job, not a second
     * per-codepoint fitting loop. One line, ellipsis, same budget -> the
     * returned byte range already reserves the ellipsis width. */
    optics_text_line line = {};
    optics_text_paragraph para = {};
    const optics_text_paragraph_layout_opts lopts = {
        .paragraph =
            {
                .utf8 = utf8,
                .len = len,
                .style = style,
                .max_width = max_width,
                .max_lines = 1,
                .overflow = OPTICS_TEXT_OVERFLOW_ELLIPSIS,
            },
        .lines = &line,
        .line_capacity = 1,
    };
    if (optics_text_paragraph_layout(ui->text, &lopts, &para) != OPTICS_GFX_OK ||
        !line.ellipsized) {
        /* A degenerate measure (e.g. scratch exhaustion) must not truncate
         * mid-cluster: keep the run whole and let the replay clip it. */
        *out_advance = full.width;
        return utf8;
    }
    const size_t cut = line.byte_end;

    char *buf = optics_gfx_arena_alloc(&ui->arena, cut + ell_len + 1u);
    if (!buf) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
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
        const size_t vlen = strlen(c->text);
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
