/* skin/label.c — default label skin (ADR-0059): the text widgets' emit
 * sections. One skin serves every optics_ui_label form (optics_ui_label_opts):
 * plain and compact forms draw `label` (compact adds the style-cascade
 * outline atoms), the wrapped form draws the pre-wrapped `lines` slices —
 * wrapping itself is measure behaviour and stays in the widget. */

#include "../internal.h"

void optics_ui__skin_label(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    float size = rec->content.text_size > 0.0f ? rec->content.text_size : rs->font_size;

    if (rec->content.lines) {
        /* Wrapped label: one text command per pre-wrapped slice. */
        for (int i = 0; i < rec->content.line_count; i++) {
            const optics_ui_text_line *line = &rec->content.lines[i];
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_TEXT,
                                                          .rel = {line->x, line->y, 0, 0},
                                                          .color = rs->fg,
                                                          .outline_color = rs->outline_color,
                                                          .outline_width = rs->outline_width,
                                                          .text = line->text,
                                                          .text_advance = line->advance,
                                                          .text_size = size,
                                                          .text_weight = rec->content.text_weight});
        }
        return;
    }

    const bool ellipsis = rec->content.overflow == OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS;
    float x = rs->padding;
    float rel_w = 0.0f;
    bool anchor_end = false;
    if (rec->content.align == OPTICS_UI_CENTER) {
        rel_w = -1.0f;
        x = 0.0f;
    } else if (rec->content.align == OPTICS_UI_END && ellipsis) {
        /* Anchor to the trailing edge of the SOLVED box: an ellipsized run
         * always fits after the post-layout fit, so it can follow the final
         * rect instead of the build-time one. */
        anchor_end = true;
        x = rs->padding;
        rel_w = rec->content.text.width;
    } else if (rec->content.align == OPTICS_UI_END) {
        x = rec->bounds.w - rec->content.text.width - rs->padding;
        if (x < rs->padding)
            x = rs->padding;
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
                                                  .text_size = size,
                                                  .text_weight = rec->content.text_weight,
                                                  .text_overflow = rec->content.overflow,
                                                  .text_fit_inset = 2.0f * rs->padding,
                                                  .text_anchor_end = anchor_end});
}
