/* skin/checkbox.c — default checkbox/switch/radio skin (ADR-0059).
 * Renders based on content.appearance (BOX, SWITCH, RADIO). */

#include "../internal.h"
#include "../render/drawlist.h"
#include "../style/style.h"
#include "skin.h"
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

/* Legible control outline for glyph-sized selection indicators (checkbox box,
 * radio ring). Even in a borderless tonal language (theme.border_width == 0),
 * a 14px empty well without a rim collapses to ~1.1:1 contrast against the
 * canvas and fails WCAG 2.1 SC 1.4.11 non-text contrast (>= 3:1). Blending
 * foreground ink toward the canvas produces a quiet, theme-adaptive rim
 * (~4.1:1 on dark, ~3.2:1 on light) without feeling harsh. */
static optics_gfx_color checkbox_outline_color(const optics_ui *ui,
                                               const optics_ui_style_resolved *rs, bool disabled,
                                               bool on, float hover_t) {
    if (disabled)
        return optics_ui__lerp_color(ui->theme.color_bg, rs->disabled, 0.45f);
    if (on)
        return rs->accent;
    return optics_ui__lerp_color(ui->theme.color_bg, rs->fg, 0.34f + 0.22f * hover_t);
}

static float checkbox_outline_width(const optics_ui_style_resolved *rs) {
    return rs->border_width > 0.0f ? rs->border_width : 1.0f;
}

void optics_ui__skin_checkbox(optics_ui *ui, optics_ui_node *n,
                              const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool on =
        (rec->state & OPTICS_UI_STATE_ACTIVE) != 0 || (rec->state & OPTICS_UI_STATE_SELECTED) != 0;
    /* Unboxed inline controls align flush with the container's leading edge
     * unless the caller explicitly pushed a padding override. */
    float pad_x = (rec->style_fields & OPTICS_UI_STYLE_PADDING) != 0 ? rs->padding : 0.0f;

    if (rec->content.appearance == OPTICS_UI_CHECKBOX_SWITCH) {
        const float track_w = 38.0f;
        const float track_h = 22.0f;
        const float knob_d = 16.0f;
        const float travel = track_w - knob_d - 6.0f;

        /* Row hover wash (only when theme enables hover highlights) */
        const bool hover_enabled = (rs->bg_hover & 0xFF000000u) != 0;
        if (hover_enabled && rec->hover_t > 0.001f && !disabled) {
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

        /* Label — vertically centred via measured line-box height, matching
         * button.c and selectable.c so indicator and text share one axis. */
        if (rec->content.label && rec->content.label[0]) {
            optics_gfx_color fg = disabled ? rs->disabled : rs->fg;
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {pad_x, 0, 0, -1.0f},
                                         .color = fg,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_height = rec->content.text.height,
                                         .text_size = rs->font_size,
                                     });
        }

        /* Track — anchored to the trailing edge of the arranged box so stacked
         * switches in a stretched settings column align on one right rail.
         * Uses the theme's lifted track tone when off so the pill reads clearly
         * against dark and light canvases instead of sinking into a dark void. */
        optics_gfx_color track_off =
            (rec->style_fields & OPTICS_UI_STYLE_BG) != 0
                ? rs->bg
                : (ui->theme.color_slider_track ? ui->theme.color_slider_track
                                                : ui->theme.color_surface_sunken);
        optics_gfx_color track_on = rs->accent;
        optics_gfx_color track_hover = hover_enabled ? rs->bg_hover : track_off;
        float on_t = disabled ? (on ? 1.0f : 0.0f) : rec->active_t;
        optics_gfx_color rest_track = optics_ui__lerp_color(track_off, track_hover, rec->hover_t);
        optics_gfx_color track_col =
            disabled ? optics_ui__lerp_color(on ? track_on : track_off, ui->theme.color_bg, 0.55f)
                     : optics_ui__lerp_color(rest_track, track_on, on_t);

        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){
                .kind = OPTICS_UI_DRAW_RECT,
                .rel = {pad_x, 0, track_w, track_h},
                .anchor_end = true,
                .center_y = true,
                .color = track_col,
                .corner_radii = optics_gfx_corner_radii_uniform(track_h * 0.5f),
            });

        /* Knob — slides smoothly along the track via active_t and stays visibly
         * distinct even when disabled so the ON/OFF state reads at a glance. */
        float knob_inset_end = pad_x + 3.0f + (1.0f - on_t) * travel;
        optics_gfx_color knob_white = optics_gfx_color_rgba(0xf8, 0xfa, 0xfc, 0xff);
        optics_gfx_color knob_col =
            disabled ? optics_ui__lerp_color(knob_white, ui->theme.color_bg, 0.45f) : knob_white;

        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {knob_inset_end, 0, knob_d, knob_d},
                                     .anchor_end = true,
                                     .center_y = true,
                                     .color = knob_col,
                                     .corner_radii = optics_gfx_corner_radii_uniform(knob_d * 0.5f),
                                 });
        return;
    }

    if (rec->content.appearance == OPTICS_UI_CHECKBOX_RADIO) {
        float circle = roundf(rs->font_size + 2.0f);
        float label_x = pad_x + circle + 8.0f;

        optics_gfx_color ring = checkbox_outline_color(ui, rs, disabled, on, rec->hover_t);
        float ring_w = checkbox_outline_width(rs);
        optics_gfx_color radio_bg = checkbox_off_surface(ui, rec, rs);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {pad_x, 0, circle, circle},
                                     .center_y = true,
                                     .color = radio_bg,
                                     .corner_radii = optics_gfx_corner_radii_uniform(circle * 0.5f),
                                 });
        if ((ring & 0xFF000000u) != 0) {
            /* Inset by half the stroke width so the outer edge of the ring
             * sits flush inside [pad_x, pad_x + circle] without clipping at
             * viewport edges or bloating past the measured indicator size. */
            float half = ring_w * 0.5f;
            float ring_d = fmaxf(circle - ring_w, 1.0f);
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_BORDER,
                    .rel = {pad_x + half, 0, ring_d, ring_d},
                    .center_y = true,
                    .color = ring,
                    .width = ring_w,
                    .corner_radii = optics_gfx_corner_radii_uniform(ring_d * 0.5f),
                });
        }

        if (on) {
            /* Keep the inner dot's diameter the same parity as the outer
             * circle (`circle - 2 * inset`) so all four margins match exactly
             * on the pixel grid (e.g. 14px circle -> 4px inset -> 6px dot). */
            float inset = roundf(circle * 0.25f);
            float dot = fmaxf(circle - 2.0f * inset, 2.0f);
            float dot_x = pad_x + inset;
            optics_gfx_color dot_col = disabled ? rs->disabled : rs->accent;
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){
                    .kind = OPTICS_UI_DRAW_RECT,
                    .rel = {dot_x, 0, dot, dot},
                    .center_y = true,
                    .color = dot_col,
                    .corner_radii = optics_gfx_corner_radii_uniform(dot * 0.5f),
                });
        }

        if (rec->content.label && rec->content.label[0]) {
            optics_gfx_color fg = disabled ? rs->disabled : rs->fg;
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {label_x, 0, 0, -1.0f},
                                         .color = fg,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_height = rec->content.text.height,
                                         .text_size = rs->font_size,
                                     });
        }
        return;
    }

    /* Default BOX appearance */
    float box = roundf(rs->font_size + 2.0f);
    float label_x = pad_x + box + 8.0f;
    /* A control box is small: cap its radius so a 16px box keeps crisp corners
     * rather than turning into a bubble. */
    float radius = rs->corner_radius > 0.0f ? fminf(rs->corner_radius * 0.65f, 4.0f) : 4.0f;

    optics_gfx_color off_bg = checkbox_off_surface(ui, rec, rs);
    optics_gfx_color box_bg = on ? (disabled ? rs->disabled : rs->accent) : off_bg;

    optics_ui__drawlist_push(ui, n,
                             (optics_ui_draw_cmd){
                                 .kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {pad_x, 0, box, box},
                                 .center_y = true,
                                 .color = box_bg,
                                 .corner_radii = optics_gfx_corner_radii_uniform(radius),
                             });

    optics_gfx_color border_col = checkbox_outline_color(ui, rs, disabled, false, rec->hover_t);
    float border_w = checkbox_outline_width(rs);
    if ((border_col & 0xFF000000u) != 0 && !on) {
        /* Inset by half the stroke width so checked and unchecked boxes share
         * identical outer pixel bounds (no 1.5px size jump on toggle) and the
         * leading stroke is never clipped at x == 0. */
        float half = border_w * 0.5f;
        float border_s = fmaxf(box - border_w, 1.0f);
        float border_r = fmaxf(radius - half, 0.0f);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_BORDER,
                                     .rel = {pad_x + half, 0, border_s, border_s},
                                     .center_y = true,
                                     .color = border_col,
                                     .width = border_w,
                                     .corner_radii = optics_gfx_corner_radii_uniform(border_r),
                                 });
    }

    if (on) {
        /* A stroked check mark, not a filled square: a smaller white square
         * inside an accent square is a placeholder shape — it reads as a
         * glyph someone forgot to draw. The built-in check path is optimised
         * for this size (it stays legible down to ~12 device pixels) and its
         * stroke scales with the box, so the mark keeps the same weight at
         * every text scale. */
        optics_gfx_color on_color = optics_gfx_color_rgba(255, 255, 255, 255);
        optics_gfx_color mark_col =
            disabled ? optics_ui__lerp_color(rs->disabled, on_color, 0.45f) : on_color;
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_ICON,
                                     .rel = {pad_x, 0, box, box},
                                     .center_y = true,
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
                                     .rel = {label_x, 0, 0, -1.0f},
                                     .color = fg,
                                     .text = rec->content.label,
                                     .text_advance = rec->content.text.width,
                                     .text_height = rec->content.text.height,
                                     .text_size = rs->font_size,
                                 });
    }
}
