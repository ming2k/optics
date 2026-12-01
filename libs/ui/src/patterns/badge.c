/* badge.c — status pill (ADR-0188 components).
 *
 * A row container paints the pill and a label inside it carries the text and
 * the LABEL semantics. A label alone cannot be the pill: labels never paint
 * their box's surface atoms, only containers do (layout/tree.c), so a
 * label-only badge drew bare text. */

#include "../internal.h"
#include <optics/ui/patterns.h>

OPTICS_UI_API optics_ui_response optics_ui_badge(optics_ui *ui, const optics_ui_badge_opts *opts) {
    if (!ui || !opts)
        return (optics_ui_response){};

    const optics_gfx_color tone = opts->tone ? opts->tone : ui->theme.color_accent;
    const uint32_t mine = opts->box.style.fields;

    /* The badge look fills the container's direct surface fields only where
     * the caller set no style atom of its own; an unset direct field lets the
     * caller's atom paint (the container contract), so the caller always wins. */
    optics_ui_layout_opts pill = {
        .box = opts->box,
        .padding = optics_ui_insets_xy(7.0f, 2.0f),
        .cross = OPTICS_UI_CENTER,
    };
    if (!(mine & OPTICS_UI_STYLE_BG) && !opts->quiet)
        pill.bg = tone;
    if (!(mine & OPTICS_UI_STYLE_BORDER))
        pill.border = tone;
    if (!(mine & OPTICS_UI_STYLE_BORDER_WIDTH) && opts->quiet)
        pill.border_width = 1.0f;
    if (!(mine & OPTICS_UI_STYLE_CORNER_RADIUS))
        pill.corner_radii = optics_gfx_corner_radii_uniform(8.0f);
    /* Surface atoms are the container's; only the text colour reaches the label. */
    pill.box.style.fields &= ~OPTICS_UI_STYLE_FG;

    /* Filled: on-accent text. Quiet: tone text. A caller FG wins. */
    const optics_gfx_color fg = (mine & OPTICS_UI_STYLE_FG)
                                    ? opts->box.style.fg
                                    : (opts->quiet ? tone : ui->theme.color_bg);
    const float size = opts->size > 0.0f ? opts->size : ui->theme.font_size * 0.8f;

    optics_ui_row_begin(ui, &pill);
    optics_ui_fit(ui); /* a pill hugs its text; it never stretches with the parent */
    const optics_ui_response r =
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = fg}},
                                .text = opts->text ? opts->text : "",
                                .size = size,
                            });
    optics_ui_row_end(ui);
    return r;
}
