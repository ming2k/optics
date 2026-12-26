/* skin/separator.c — default separator skin (ADR-0059): one rect, moved
 * verbatim from the widget. Orientation arrives via content.vertical. */

#include "../render/drawlist.h"
#include "skin.h"

void optics_ui__skin_separator(optics_ui *ui, optics_ui_node *n,
                               const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    float inset = (rec->style_fields & OPTICS_UI_STYLE_PADDING) ? rs->padding : 0.0f;

    /* Use `rel.w == 0` (horizontal) / `rel.h == 0` (vertical) so replay fills
     * the arranged node extent symmetrically inset by `inset`, rather than the
     * pre-layout intrinsic zero dimension. */
    if (rec->content.vertical) {
        float th = rec->bounds.w > 0.0f ? rec->bounds.w : 1.0f;
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {0, inset, th, 0},
                                 .color = rs->border,
                                 .corner_radii = optics_gfx_corner_radii_uniform(th * 0.5f)});
    } else {
        float th = rec->bounds.h > 0.0f ? rec->bounds.h : 1.0f;
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {inset, 0, 0, th},
                                 .color = rs->border,
                                 .corner_radii = optics_gfx_corner_radii_uniform(th * 0.5f)});
    }
}
