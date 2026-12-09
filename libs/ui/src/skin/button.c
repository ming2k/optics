/* skin/button.c — default button skin (ADR-0059).
 * Handles default, primary, subtle, and link variants, with text, icon, and image content. */

#include "../internal.h"
#include <math.h>

/* Disabled chrome strengths. A disabled control keeps its silhouette: the
 * fill is the control's own resting colour tinted toward color_disabled
 * (painting color_disabled outright makes a disabled slab as bright as an
 * enabled control on a dark theme), and the label keeps a fraction of the
 * foreground's contrast instead of dissolving into the fill — `fill ==
 * label` is an invisible label, not a disabled one. */
#define OPTICS_UI_BUTTON_DISABLED_FILL 0.35f
#define OPTICS_UI_BUTTON_DISABLED_TEXT 0.55f

static float optics_ui__channel_luminance(float c) {
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float optics_ui__color_luminance(optics_gfx_color col) {
    uint8_t r, g, b, a;
    optics_gfx_color_unpack(col, &r, &g, &b, &a);
    if (a == 0)
        return 0.0f;
    float fa = (float)a / 255.0f;
    float fr = (float)r / 255.0f / fa;
    float fg = (float)g / 255.0f / fa;
    float fb = (float)b / 255.0f / fa;
    return 0.2126f * optics_ui__channel_luminance(fr) + 0.7152f * optics_ui__channel_luminance(fg) +
           0.0722f * optics_ui__channel_luminance(fb);
}

void optics_ui__skin_button(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool active = (rec->state & OPTICS_UI_STATE_ACTIVE) != 0;
    bool pressed = (rec->state & OPTICS_UI_STATE_PRESSED) != 0;
    float w = rec->bounds.w;
    float h = rec->bounds.h;

    const bool hover_enabled = (rs->bg_hover & 0xFF000000u) != 0;

    /* Variant: LINK */
    if (rec->content.variant == OPTICS_UI_BUTTON_LINK) {
        float tm_h = rec->content.text.height;
        optics_gfx_color fg =
            disabled
                ? optics_ui__lerp_color(rs->fg, ui->theme.color_bg, OPTICS_UI_BUTTON_DISABLED_TEXT)
                : (hover_enabled && rec->hover_t > 0.001f ? rs->accent : rs->fg);

        if (rec->content.label && rec->content.label[0]) {
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {rs->padding, 0, 0, -1.0f},
                                         .color = fg,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_height = tm_h,
                                         .text_size = rs->font_size,
                                     });
            if (hover_enabled && rec->hover_t > 0.001f && !disabled) {
                optics_gfx_color line_col = optics_ui__lerp_color(0, rs->accent, rec->hover_t);
                optics_ui__drawlist_push(
                    ui, n,
                    (optics_ui_draw_cmd){
                        .kind = OPTICS_UI_DRAW_RECT,
                        .rel = {rs->padding, tm_h * 0.5f + 1.0f, rec->content.text.width, 1.0f},
                        .center_y = true,
                        .color = line_col,
                        .corner_radii = optics_gfx_corner_radii_uniform(0.0f),
                    });
            }
        }
        return;
    }

    /* Variant: SUBTLE, PRIMARY, DEFAULT background resolution.
     * In a borderless design language (ADR-0105), a default button rests on
     * `theme.color_surface` unless the caller supplies an explicit BG atom
     * (ADR-0196, including alpha 0 for transparent). Painting `color_bg`
     * would leave a resting button invisible against the window canvas. */
    const optics_gfx_color rest_bg =
        (rec->style_fields & OPTICS_UI_STYLE_BG) != 0 ? rs->bg : ui->theme.color_surface;
    optics_gfx_color bg;
    if (disabled) {
        /* Quiet, not absent: the disabled surface recedes gently toward the
         * canvas so it stays legible without competing with enabled controls. */
        if (rec->content.variant == OPTICS_UI_BUTTON_SUBTLE) {
            bg = 0;
        } else if (rec->content.variant == OPTICS_UI_BUTTON_PRIMARY) {
            bg = optics_ui__lerp_color(rs->accent, ui->theme.color_bg, 0.55f);
        } else {
            bg = (rest_bg & 0xFF000000u) != 0
                     ? optics_ui__lerp_color(rest_bg, ui->theme.color_bg, 0.65f)
                     : 0;
        }
    } else if (rec->content.variant == OPTICS_UI_BUTTON_PRIMARY) {
        /* Primary states ride the ACCENT, never the ambient background: a
         * focused/accent control that turns grey when pressed (or when a
         * caller sets a resting surface for its card) loses its meaning.
         * The on-state (`active`, e.g. a selected segment) is the resting
         * accent: the primary fill already says "chosen", and wearing the
         * press tint permanently washes the accent out toward color_fg. */
        bg = pressed ? optics_ui__lerp_color(rs->accent, rs->fg, OPTICS_UI_STYLE_PRESSED_DEPTH)
                     : (hover_enabled && rec->hover_t > 0.001f
                            ? optics_ui__lerp_color(rs->accent, rs->fg, OPTICS_UI_STYLE_HOVER_LIFT)
                            : rs->accent);
    } else if (rec->content.variant == OPTICS_UI_BUTTON_SUBTLE) {
        bg = active ? rs->bg_pressed : optics_ui__lerp_color(0, rs->bg_hover, rec->hover_t);
    } else {
        optics_gfx_color hover_target = hover_enabled ? rs->bg_hover : rest_bg;
        bg = active ? rs->bg_pressed : optics_ui__lerp_color(rest_bg, hover_target, rec->hover_t);
    }

    /* Background and border */
    float btn_radius = rs->corner_radius;
    if (rec->content.variant == OPTICS_UI_BUTTON_SUBTLE &&
        !(rec->style_fields & OPTICS_UI_STYLE_CORNER_RADIUS)) {
        float max_r = fmaxf(h * 0.25f, 4.0f);
        if (btn_radius > max_r) {
            btn_radius = max_r;
        }
    }
    const float left_radius = (n->button_join & OPTICS_UI_BUTTON_JOIN_LEFT) ? 0.0f : btn_radius;
    const float right_radius = (n->button_join & OPTICS_UI_BUTTON_JOIN_RIGHT) ? 0.0f : btn_radius;
    const optics_gfx_corner_radii radii =
        optics_gfx_corner_radii_all(left_radius, right_radius, right_radius, left_radius);

    if ((bg & 0xFF000000u) != 0) {
        /* Fill the arranged node box (`rel.w == rel.h == 0`), not the build-time
         * intrinsic measurement, so stretched buttons and equal-track segments
         * fit flush against their container at every scale. */
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {0, 0, 0, 0},
                                     .color = bg,
                                     .corner_radii = radii,
                                 });
    }

    if (rs->border_width > 0.0f && (rs->border & 0xFF000000u) != 0 &&
        rec->content.variant != OPTICS_UI_BUTTON_SUBTLE) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_BORDER,
                                     .rel = {0, 0, 0, 0},
                                     .color = rs->border,
                                     .width = rs->border_width,
                                     .corner_radii = radii,
                                 });
    }

    /* Content layout & drawing */
    float glyph_s = rec->content.glyph_size > 0.0f ? rec->content.glyph_size : rs->font_size;
    bool has_icon = optics_ui__icon_valid(ui, rec->content.icon);
    bool has_image = rec->content.image != nullptr;
    bool has_label = rec->content.label && rec->content.label[0];

    optics_gfx_color text_col;
    if (disabled) {
        /* Dim, not erase: keep a readable fraction of the foreground's
         * contrast against whatever the control actually rests on. */
        optics_gfx_color under = (bg & 0xFF000000u) != 0 ? bg : ui->theme.color_bg;
        text_col = optics_ui__lerp_color(rs->fg, under, OPTICS_UI_BUTTON_DISABLED_TEXT);
    } else if (rec->content.variant == OPTICS_UI_BUTTON_PRIMARY) {
        /* Pick whichever of black / white has the higher WCAG contrast
         * against the RESTING accent (the crossover sits near L = 0.18, not
         * 0.5). Keying off the resting fill keeps the label from flipping
         * colour mid-hover as the state tint crosses the crossover. */
        float lum = optics_ui__color_luminance(rs->accent);
        float on_white = 1.05f / (lum + 0.05f);
        float on_black = (lum + 0.05f) / 0.05f;
        text_col = on_black > on_white ? optics_gfx_color_rgba_premul(0, 0, 0, 255)
                                       : optics_gfx_color_rgba_premul(255, 255, 255, 255);
    } else {
        text_col = rs->fg;
    }

    if (has_image) {
        float is = fminf(glyph_s, fminf(w, h) - 2.0f * rs->padding);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_IMAGE,
                                     .rel = {0, 0, is, is},
                                     .center_x = true,
                                     .center_y = true,
                                     .color = optics_gfx_color_rgba_premul(255, 255, 255, 255),
                                     .image = rec->content.image,
                                 });
    } else if (has_icon && !has_label) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_ICON,
                                     .rel = {0, 0, glyph_s, glyph_s},
                                     .center_x = true,
                                     .center_y = true,
                                     .color = text_col,
                                     .width = 2.0f * (glyph_s / 24.0f),
                                     .icon_id = rec->content.icon,
                                 });
    } else if (has_label) {
        if (has_icon) {
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_ICON,
                                         .rel = {rs->padding, 0, glyph_s, glyph_s},
                                         .center_y = true,
                                         .color = text_col,
                                         .width = 2.0f * (glyph_s / 24.0f),
                                         .icon_id = rec->content.icon,
                                     });
            float text_x = rs->padding + glyph_s + 6.0f;
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {text_x, 0, 0, -1.0f},
                                         .color = text_col,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_height = rec->content.text.height,
                                         .text_size = rs->font_size,
                                     });
        } else {
            /* Centre horizontally and vertically inside the arranged box so
             * stretched buttons and segmented-control cells stay centred at
             * every width and text scale. */
            optics_ui__drawlist_push(ui, n,
                                     (optics_ui_draw_cmd){
                                         .kind = OPTICS_UI_DRAW_TEXT,
                                         .rel = {rs->padding, 0, -1.0f, -1.0f},
                                         .color = text_col,
                                         .text = rec->content.label,
                                         .text_advance = rec->content.text.width,
                                         .text_height = rec->content.text.height,
                                         .text_size = rs->font_size,
                                     });
        }
    }
}
