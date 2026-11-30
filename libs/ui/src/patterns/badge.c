/* badge.c — status pill as a styled label (ADR-0188 components). */

#include "../internal.h"
#include <optics/ui/patterns.h>

OPTICS_UI_API optics_ui_response optics_ui_badge(optics_ui *ui, const optics_ui_badge_opts *opts) {
    if (!ui || !opts)
        return (optics_ui_response){};

    const optics_gfx_color tone = opts->tone ? opts->tone : ui->theme.color_accent;
    optics_ui_box box = opts->box;
    box.style.fields |= OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_FG | OPTICS_UI_STYLE_CORNER_RADIUS |
                        OPTICS_UI_STYLE_PADDING | OPTICS_UI_STYLE_BORDER |
                        OPTICS_UI_STYLE_BORDER_WIDTH;
    /* Filled: tone surface, on-accent text. Quiet: no fill, tone hairline and
     * text, so the badge reads on any surface. */
    box.style.bg = opts->quiet ? (optics_gfx_color){} : tone;
    box.style.fg = opts->quiet ? tone : ui->theme.color_bg;
    box.style.border = tone;
    box.style.border_width = opts->quiet ? 1.0f : 0.0f;
    box.style.padding = 7.0f;
    box.style.corner_radius = 8.0f;

    const float size = opts->size > 0.0f ? opts->size : ui->theme.font_size * 0.8f;
    return optics_ui_label(ui, &(optics_ui_label_opts){
                                   .box = box,
                                   .text = opts->text ? opts->text : "",
                                   .size = size,
                               });
}
