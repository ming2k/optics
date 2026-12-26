/* skin/selectable.c — default selectable-row skin (ADR-0059).
 *
 * The pre-skin emit section of optics_ui_selectable (with or without an icon):
 * transparent at rest, subtle hover fill, steady active-surface tint when
 * selected. That tint is the neutral selection affordance; decorative
 * accent rails are flavor and belong to caller skins (ADR-0061). */

#include "../internal.h"
#include "../render/drawlist.h"
#include "../render/icon_registry.h"
#include "../style/style.h"
#include "skin.h"

void optics_ui__skin_selectable(optics_ui *ui, optics_ui_node *n,
                                const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool selected = (rec->state & OPTICS_UI_STATE_SELECTED) != 0;

    bool has_icon = optics_ui__icon_valid(ui, rec->content.icon);
    float icon_size =
        has_icon ? (rec->content.glyph_size > 0.0f ? rec->content.glyph_size : rs->icon_size)
                 : 0.0f;
    float icon_gap = has_icon ? (rs->gap > 0.0f ? rs->gap : 8.0f) : 0.0f;

    /* Background: transparent at rest, smooth hover wash and press tint. A
     * selected row holds the active-surface colour. */
    const optics_gfx_corner_radii radii = optics_gfx_corner_radii_uniform(rs->corner_radius);
    float fill = rec->hover_t * 0.6f;
    if (selected || fill > 0.001f || rec->active_t > 0.001f) {
        optics_gfx_color hover_bg = optics_ui__lerp_color(0, rs->bg_hover, fill);
        optics_gfx_color bg = selected
                                  ? rs->bg_pressed
                                  : optics_ui__lerp_color(hover_bg, rs->bg_pressed, rec->active_t);
        if ((bg & 0xFF000000u) != 0) {
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                          .rel = {0, 0, 0, 0},
                                                          .color = bg,
                                                          .corner_radii = radii});
        }
    }

    /* Only an explicit width opts a row into an outline. Stroke the same
     * contour after the fill so opaque selections keep the full stroke. */
    if ((rec->style_fields & OPTICS_UI_STYLE_BORDER_WIDTH) && rs->border_width > 0.0f &&
        (rs->border & 0xFF000000u) != 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = rs->border,
                                                      .width = rs->border_width,
                                                      .corner_radii = radii});
    }

    /* Horizontal inset uses the resolved padding token (matching textedit and
     * button) so stacked inputs and navigation rows share one vertical rail. */
    float pad_x = floorf(rs->padding);
    float x = pad_x;
    /* Typographic hierarchy (minimalist default): unselected rows stay crisp
     * and authoritative (~9.5:1 on dark surface, WCAG AAA) instead of looking
     * muted/disabled, stepping cleanly to full foreground + medium weight when
     * selected. An explicit OPTICS_UI_STYLE_FG override is honoured verbatim. */
    optics_gfx_color fg;
    if (disabled) {
        fg = rs->disabled;
    } else if (selected || (rec->style_fields & OPTICS_UI_STYLE_FG) != 0) {
        fg = rs->fg;
    } else {
        fg = optics_ui__lerp_color(ui->theme.color_bg, rs->fg, 0.88f + 0.12f * rec->hover_t);
    }
    if (has_icon) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_ICON,
                                                      .rel = {x, 0, icon_size, icon_size},
                                                      .center_y = true,
                                                      .color = fg,
                                                      .width = 2.0f * (icon_size / 24.0f),
                                                      .icon_id = rec->content.icon});
        x += icon_size + icon_gap;
    }

    optics_ui__drawlist_push(
        ui, n,
        (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_TEXT,
                             .rel = {x, 0, 0, -1.0f}, /* left-aligned, vertically centred */
                             .color = fg,
                             .text = rec->content.label,
                             .text_advance = rec->content.text.width,
                             .text_height = rec->content.text.height,
                             .text_size = rs->font_size,
                             .text_weight = rec->content.text_weight,
                             .text_overflow = rec->content.overflow,
                             /* leading inset + icon column, trailing inset */
                             .text_fit_inset = x + pad_x});
}
