/* skin/image.c — default image skin (ADR-0059). */

#include "../render/drawlist.h"
#include "skin.h"

void optics_ui__skin_image(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    optics_gfx_color tint =
        (rec->content.tint == 0) ? optics_gfx_color_rgba(255, 255, 255, 255) : rec->content.tint;

    /* Rounded corners are opt-in through an explicit per-call or scoped
     * CORNER_RADIUS atom: the theme's control radius would otherwise round
     * every thumbnail and texture preview that has always been square. */
    float radius = (rec->style_fields & OPTICS_UI_STYLE_CORNER_RADIUS) ? rs->corner_radius : 0.0f;
    if (radius < 0.0f)
        radius = 0.0f;

    optics_ui__drawlist_push(ui, n,
                             (optics_ui_draw_cmd){
                                 .kind = OPTICS_UI_DRAW_IMAGE,
                                 .rel = {0, 0, 0, 0},
                                 .color = tint,
                                 .outline_color = rs->outline_color,
                                 .outline_width = rs->outline_width,
                                 .corner_radii = {radius, radius, radius, radius},
                                 .image = rec->content.image,
                                 .image_fit = rec->content.image_fit,
                             });
}
