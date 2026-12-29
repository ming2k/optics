/* skin/label.c — default label skin (ADR-0059): the text widgets' emit
 * sections. One skin serves every optics_ui_label form (optics_ui_label_opts):
 * plain and compact forms draw `label` (compact adds the style-cascade
 * outline atoms), the wrapped form draws the pre-wrapped `lines` slices —
 * wrapping itself is measure behaviour and stays in the widget. */

#include "../render/drawlist.h"
#include "skin.h"

void optics_ui__skin_label(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    float size = rec->content.text_size > 0.0f ? rec->content.text_size : rs->font_size;

    if (rec->content.lines) {
        /* Laid-out label: one text command per slice, each in its own style
         * (spans) or the record's (plain wrapped text). */
        for (int i = 0; i < rec->content.line_count; i++) {
            const optics_ui_text_line *line = &rec->content.lines[i];
            const optics_gfx_color fg = line->color ? line->color : rs->fg;
            const float eff_size = line->size > 0.0f ? line->size : size;
            if (line->background)
                optics_ui__drawlist_push(
                    ui, n,
                    (optics_ui_draw_cmd){
                        .kind = OPTICS_UI_DRAW_RECT,
                        .rel = {line->x - 2.0f, line->y, line->advance + 4.0f, line->height},
                        .clamp_to_box = true,
                        .color = line->background,
                        .corner_radii = optics_gfx_corner_radii_uniform(3.0f),
                    });
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_TEXT,
                    .rel = {line->x, line->y + line->rise, 0, 0},
                    .color = fg,
                    .outline_color = rs->outline_color,
                    .outline_width = rs->outline_width,
                    .text = line->text,
                    .text_advance = line->advance,
                    .text_size = eff_size,
                    .text_weight = line->weight > 0.0f ? line->weight : rec->content.text_weight,
                    .text_family = (int32_t)line->family,
                    .text_italic = line->italic,
                });
            if (line->underline && line->advance > 0.0f) {
                float u_y = line->y + line->baseline + 2.0f;
                optics_ui__drawlist_push(ui, n,
                                         (optics_ui_draw_cmd){
                                             .kind = OPTICS_UI_DRAW_RECT,
                                             .rel = {line->x, u_y, line->advance, 1.5f},
                                             .clamp_to_box = true,
                                             .color = fg,
                                         });
            }
            if (line->strikethrough && line->advance > 0.0f) {
                float s_y = line->y + line->baseline - eff_size * 0.30f;
                optics_ui__drawlist_push(ui, n,
                                         (optics_ui_draw_cmd){
                                             .kind = OPTICS_UI_DRAW_RECT,
                                             .rel = {line->x, s_y, line->advance, 1.25f},
                                             .clamp_to_box = true,
                                             .color = fg,
                                         });
            }
        }
        return;
    }

    float x = rs->padding;
    float rel_w = 0.0f;
    bool anchor_end = false;
    if (rec->content.align == OPTICS_UI_CENTER) {
        rel_w = -1.0f;
        x = 0.0f;
    } else if (rec->content.align == OPTICS_UI_END) {
        /* Anchor to the trailing edge of the SOLVED box so end-aligned labels
         * follow `final_rect.w` whether stretched, shrunk, or ellipsized. */
        anchor_end = true;
        x = rs->padding;
        rel_w = rec->content.text.width;
    }

    /* Single-line label: negative rel.h centres vertically in the RESOLVED
     * node box at replay; negative rel.w centres horizontally when align == OPTICS_UI_CENTER. */
    optics_ui__drawlist_push(ui, n,
                             (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_TEXT,
                                                  .rel = {x, 0, rel_w, -1.0f},
                                                  .color = rs->fg,
                                                  .outline_color = rs->outline_color,
                                                  .outline_width = rs->outline_width,
                                                  .text = rec->content.label,
                                                  .text_advance = rec->content.text.width,
                                                  .text_height = rec->content.text.height,
                                                  .text_size = size,
                                                  .text_weight = rec->content.text_weight,
                                                  .text_overflow = rec->content.overflow,
                                                  .text_fit_inset = 2.0f * rs->padding,
                                                  .text_anchor_end = anchor_end});
}
