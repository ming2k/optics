/* skin/checkbox.c — default checkbox/switch/radio skin (ADR-0059).
 * Renders based on content.appearance (BOX, SWITCH, RADIO). */

#include "../internal.h"
#include <math.h>

/* The surface an unchecked/off box rests on. Same rule as every other
 * "well"-shaped control (ADR-0196): an explicit BG atom is the caller's
 * decision and is honoured verbatim, alpha 0 included; without one, the
 * theme's sunken well is the control's own edge in a borderless language
 * (ADR-0105). */
static optics_gfx_color checkbox_off_surface(const optics_ui *ui,
                                             const optics_ui_widget_record *rec,
                                             const optics_ui_style_resolved *rs) {
    return (rec->style_fields & OPTICS_UI_STYLE_BG) != 0 ? rs->bg : ui->theme.color_surface_sunken;
}

void optics_ui__skin_checkbox(optics_ui *ui, optics_ui_node *n,
                              const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool on =
        (rec->state & OPTICS_UI_STATE_ACTIVE) != 0 || (rec->state & OPTICS_UI_STATE_SELECTED) != 0;

    if (rec->content.appearance == OPTICS_UI_CHECKBOX_SWITCH) {
        const float track_w = 38.0f;
        const float track_h = 22.0f;
        const float knob_d = 16.0f;
        const float travel = track_w - knob_d - 6.0f;

        float w = rec->bounds.w;
        float h = rec->bounds.h;
        float text_y = fmaxf((h - rs->font_size) * 0.5f - 1.0f, 0.0f);
        float track_y = fmaxf((h - track_h) * 0.5f, 0.0f);
        float track_x = w - track_w - rs->padding;

        /* Row hover wash */
        if (rec->hover_t > 0.001f && !disabled) {
            optics_gfx_color wash = optics_ui__lerp_color(0, rs->bg_hover, rec->hover_t * 0.35f);
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_RECT,
                                         .rel = {0, 0, 0, 0},
                                         .color = wash,
                                         .corner_radii = optics_gfx_corner_radii_uniform(
                                             rs->corner_radius > 0 ? rs->corner_radius : 4.0f),
                                     });
        }

        /* Label */
        if (rec->content.label && rec->content.label[0]) {
            optics_gfx_color fg = disabled ? rs->disabled : rs->fg;
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {rs->padding, text_y, 0, 0},
                                         .color = fg,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_size = rs->font_size,
                                     });
        }

        /* Track */
        optics_gfx_color track_off = rs->bg;
        optics_gfx_color track_on = rs->accent;
        optics_gfx_color track_col =
            disabled
                ? rs->disabled
                : (on ? track_on : optics_ui__lerp_color(track_off, rs->bg_hover, rec->hover_t));

        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){
                .kind = OPTICS_UI_DRAW_RECT,
                .rel = {track_x, track_y, track_w, track_h},
                .color = track_col,
                .corner_radii = optics_gfx_corner_radii_uniform(track_h * 0.5f),
            });

        /* Knob */
        float knob_x = track_x + 3.0f + (on ? travel : 0.0f);
        float knob_y = track_y + 3.0f;
        optics_gfx_color knob_col = disabled ? rs->disabled : rs->fg;

        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {knob_x, knob_y, knob_d, knob_d},
                                     .color = knob_col,
                                     .corner_radii = optics_gfx_corner_radii_uniform(knob_d * 0.5f),
                                 });
        return;
    }

    if (rec->content.appearance == OPTICS_UI_CHECKBOX_RADIO) {
        float circle = roundf(rs->font_size);
        float circle_y = roundf((rec->bounds.h - circle) * 0.5f);
        float label_x = rs->padding + circle + 8.0f;
        float text_y = fmaxf((rec->bounds.h - rs->font_size) * 0.5f - 1.0f, 0.0f);

        optics_gfx_color ring = disabled ? rs->border : (on ? rs->accent : rs->fg);
        optics_gfx_color radio_bg = checkbox_off_surface(ui, rec, rs);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {rs->padding, circle_y, circle, circle},
                                     .color = radio_bg,
                                     .corner_radii = optics_gfx_corner_radii_uniform(circle * 0.5f),
                                 });
        if (rs->border_width > 0.0f && (ring & 0xFF000000u) != 0) {
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_BORDER,
                    .rel = {rs->padding, circle_y, circle, circle},
                    .color = ring,
                    .width = rs->border_width,
                    .corner_radii = optics_gfx_corner_radii_uniform(circle * 0.5f),
                });
        }

        if (on) {
            float dot = roundf(circle * 0.5f);
            float dot_x = rs->padding + roundf((circle - dot) * 0.5f);
            float dot_y = circle_y + roundf((circle - dot) * 0.5f);
            optics_gfx_color dot_col = disabled ? rs->disabled : rs->accent;
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_RECT,
                    .rel = {dot_x, dot_y, dot, dot},
                    .color = dot_col,
                    .corner_radii = optics_gfx_corner_radii_uniform(dot * 0.5f),
                });
        }

        if (rec->content.label && rec->content.label[0]) {
            optics_gfx_color fg = disabled ? rs->disabled : rs->fg;
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {label_x, text_y, 0, 0},
                                         .color = fg,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_size = rs->font_size,
                                     });
        }
        return;
    }

    /* Default BOX appearance */
    float box = rs->font_size;
    float box_y = roundf((rec->bounds.h - box) * 0.5f);
    float label_x = rs->padding + box + 8.0f;
    float text_y = fmaxf((rec->bounds.h - rs->font_size) * 0.5f - 1.0f, 0.0f);
    /* A control box is small: a corner radius straight from the theme's
     * card scale turns it into a pill. Cap it so a 14px box keeps a corner,
     * not a bubble. */
    float radius = rs->corner_radius > 0.0f ? fminf(rs->corner_radius * 0.4f, 3.0f) : 3.0f;

    optics_gfx_color off_bg = checkbox_off_surface(ui, rec, rs);
    optics_gfx_color box_bg = on ? (disabled ? rs->disabled : rs->accent) : off_bg;

    optics_ui__drawlist_push(ui, n,
                             (optics_ui_draw_cmd){
                                 .kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {rs->padding, box_y, box, box},
                                 .color = box_bg,
                                 .corner_radii = optics_gfx_corner_radii_uniform(radius),
                             });

    optics_gfx_color border_col = disabled ? rs->border : rs->fg;
    if (rs->border_width > 0.0f && (border_col & 0xFF000000u) != 0 && !on) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_BORDER,
                                     .rel = {rs->padding, box_y, box, box},
                                     .color = border_col,
                                     .width = rs->border_width,
                                     .corner_radii = optics_gfx_corner_radii_uniform(radius),
                                 });
    }

    if (on) {
        /* A stroked check mark, not a filled square: a smaller white square
         * inside an accent square is a placeholder shape — it reads as a
         * glyph someone forgot to draw. The built-in check path is optimised
         * for this size (it stays legible down to ~12 device pixels) and its
         * stroke scales with the box, so the mark keeps the same weight at
         * every text scale. */
        float glyph = roundf(box);
        float glyph_x = rs->padding + roundf((box - glyph) * 0.5f);
        float glyph_y = box_y + roundf((box - glyph) * 0.5f);
        optics_gfx_color on_color = optics_gfx_color_rgba_premul(255, 255, 255, 255);
        optics_gfx_color mark_col =
            disabled ? optics_ui__lerp_color(rs->disabled, on_color, 0.45f) : on_color;
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_ICON,
                                     .rel = {glyph_x, glyph_y, glyph, glyph},
                                     .color = mark_col,
                                     .width = fmaxf(1.5f, box * 0.13f),
                                     .icon_id = OPTICS_UI_ICON_CHECK,
                                 });
    }

    if (rec->content.label && rec->content.label[0]) {
        optics_gfx_color fg = disabled ? rs->disabled : rs->fg;
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_TEXT,
                                     .rel = {label_x, text_y, 0, 0},
                                     .color = fg,
                                     .text = rec->content.label,
                                     .text_advance = rec->content.text.width,
                                     .text_size = rs->font_size,
                                 });
    }
}
