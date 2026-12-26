#ifndef OPTICS_UI_STYLE_STYLE_H
#define OPTICS_UI_STYLE_STYLE_H

#include "../internal.h"

/* ------------------------------------------------------------------ */
/*  Style resolution (ADR-0058)                                       */
/*                                                                    */
/*  optics_ui_style_resolved is public (ui.h): skins receive it in the   */
/*  widget record (ADR-0059). The resolver (style/style.c) applies    */
/*  its documented order — theme fallback, hover/pressed derivation,  */
/*  disabled dim — so a consumer reads slots directly.                */
/* ------------------------------------------------------------------ */

/* Derivation strengths used by the resolver, exposed so tests state the
 * contract in the same numbers the implementation uses. Hover mixes a
 * little of the foreground in (a "lift": fg contrasts with any surface by
 * definition, so the direction is right in light and dark themes alike);
 * pressed doubles it; disabled blends most of the way toward the theme's
 * disabled colour. */
#define OPTICS_UI_STYLE_HOVER_LIFT 0.08f
#define OPTICS_UI_STYLE_PRESSED_DEPTH 0.16f
#define OPTICS_UI_STYLE_DISABLED_DIM 0.60f

/* Pre-measure geometry access. Geometry slots are state-independent, so
 * the measure phase reads them through the same fallback rule the
 * resolver applies — instance wins, else theme — without waiting for the
 * interaction state bits.
 *
 * optics_ui__style_font_size is the ONE font-size funnel: it folds in the
 * accessibility text scale (optics_ui_set_text_scale) so every consumer —
 * widget measure paths and the style resolver alike — sees the same
 * scaled value. Raw semantic size tokens that never pass through a
 * optics_ui_style (title headings, tabs, tooltip) must use optics_ui__font_px. */
static inline float optics_ui__style_font_size(const optics_ui *ui, const optics_ui_style *inst,
                                               const optics_ui_theme *theme) {
    float token =
        (inst && (inst->fields & OPTICS_UI_STYLE_FONT_SIZE)) ? inst->font_size : theme->font_size;
    return token * (ui && ui->text_scale > 0.0f ? ui->text_scale : 1.0f);
}
static inline float optics_ui__style_padding(const optics_ui_style *inst,
                                             const optics_ui_theme *theme) {
    return (inst && (inst->fields & OPTICS_UI_STYLE_PADDING)) ? inst->padding : theme->padding;
}

/* Accessibility text scale applied to a raw font-size token (see
 * optics_ui_set_text_scale). optics_ui__style_resolve multiplies the resolved
 * font_size by this; sites that read a semantic size token straight off
 * the theme (title headings, tabs) must go through this helper so every
 * font in the frame scales by the same factor. Pure-px geometry tokens
 * (padding, stroke widths, icon glyph boxes) are deliberately NOT
 * scaled — only text and text-derived metrics grow. */
static inline float optics_ui__font_px(const optics_ui *ui, float token_px) {
    return token_px * (ui && ui->text_scale > 0.0f ? ui->text_scale : 1.0f);
}

/* Optical medium weight: midpoint of the theme's regular and bold weights
 * (500 at the default 400/600 scale). Anchors selected navigation rows and
 * primary action labels without heavy bolding. */
static inline float optics_ui__font_weight_medium(const optics_ui_theme *t) {
    float reg = (t && t->font_weight > 0.0f) ? t->font_weight : 400.0f;
    float bold = (t && t->font_weight_bold > 0.0f) ? t->font_weight_bold : 600.0f;
    return 0.5f * (reg + bold);
}

/* WCAG relative luminance and optimal black/white ink for filled tonal
 * surfaces (primary buttons, filled badges). Crossover sits near L = 0.18. */
static inline float optics_ui__channel_luminance(float c) {
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static inline float optics_ui__color_luminance(optics_gfx_color col) {
    uint8_t r, g, b, a;
    optics_gfx_color_unpack(col, &r, &g, &b, &a);
    if (a == 0)
        return 0.0f;
    float fr = (float)r / 255.0f;
    float fg = (float)g / 255.0f;
    float fb = (float)b / 255.0f;
    return 0.2126f * optics_ui__channel_luminance(fr) + 0.7152f * optics_ui__channel_luminance(fg) +
           0.0722f * optics_ui__channel_luminance(fb);
}

static inline optics_gfx_color optics_ui__contrast_ink(optics_gfx_color bg) {
    float lum = optics_ui__color_luminance(bg);
    float on_white = 1.05f / (lum + 0.05f);
    float on_black = (lum + 0.05f) / 0.05f;
    return on_black > on_white ? optics_gfx_color_rgba(0, 0, 0, 255)
                               : optics_gfx_color_rgba(255, 255, 255, 255);
}

/* Highlight fill for keyboard/pointer-driven rows inside popups (combobox,
 * menu, command palette). Falls back to `color_active` when `color_hover` is
 * transparent (borderless Zen themes) so navigation focus is never invisible. */
static inline optics_gfx_color optics_ui__row_highlight_bg(const optics_ui_theme *t) {
    if (!t)
        return 0;
    return (t->color_hover & 0xff000000u) != 0 ? t->color_hover : t->color_active;
}

/* Scale a baseline control height (authored at 14px / 1.0x text_scale) with
 * the active theme font size and accessibility text scale, while guaranteeing
 * minimum vertical breathing room around glyphs (ADR-0194). Explicit caller
 * heights bypass this helper; pattern defaults must route through it. */
static inline float optics_ui__control_height(const optics_ui *ui, float base_px) {
    const float theme_font = (ui && ui->theme.font_size > 0.0f) ? ui->theme.font_size : 14.0f;
    const float font_px = optics_ui__font_px(ui, theme_font);
    const float scaled = roundf(base_px * (font_px / 14.0f));
    const float floor_px = ceilf(font_px + 8.0f);
    return scaled > floor_px ? scaled : floor_px;
}

/* style resolution + cascade (style/style.c, ADR-0058/0061) — see the file
 * header for the resolution order contract. optics_ui__style_resolve consumes
 * the *effective* style (post-cascade); merge/effective are the per-field
 * cascade itself: per-call (optics_ui_box.style, staged as ui->next_style) over
 * the folded scope stack. Pure: no globals, no side effects beyond draining
 * next_style. */
optics_ui_style_resolved optics_ui__style_resolve(optics_ui *ui, const optics_ui_style *eff,
                                                  const optics_ui_theme *theme, uint32_t state);
optics_ui_style optics_ui__style_merge(const optics_ui_style *base, const optics_ui_style *over);
optics_ui_style optics_ui__style_scope_merged(const optics_ui *ui);
optics_ui_style optics_ui__style_effective(optics_ui *ui); /* drains ui->next_style */

/* True when the widget's skin actually consumes `hover_t`: either the resolved
 * hover colour is non-transparent, or a caller-installed skin override is active.
 * Skipping `hover_t` animation otherwise prevents phantom `anim_pending` / GPU
 * damage frames on every mouse crossing in hover-free minimalist themes. */
static inline bool optics_ui__tracks_hover(const optics_ui *ui, optics_ui_widget_kind kind,
                                           const optics_ui_style_resolved *rs) {
    if ((rs->bg_hover & 0xFF000000u) != 0)
        return true;
    return ui->skins[kind] != nullptr || ui->skins_userdata[kind] != nullptr;
}

/* premultiplied-colour linear lerp via gfx core */
static inline optics_gfx_color optics_ui__lerp_color(optics_gfx_color a, optics_gfx_color b,
                                                     float t) {
    optics_gfx_vec4 la = optics_gfx_color_to_linear(a);
    optics_gfx_vec4 lb = optics_gfx_color_to_linear(b);
    optics_gfx_vec4 r = {
        la.x + (lb.x - la.x) * t,
        la.y + (lb.y - la.y) * t,
        la.z + (lb.z - la.z) * t,
        la.w + (lb.w - la.w) * t,
    };
    return optics_gfx_color_from_linear(r);
}

/* Retarget a straight-sRGB colour to alpha `a`. Straight RGB stays untouched,
 * preserving full chroma precision down to a == 1. */
static inline optics_gfx_color optics_ui__color_alpha(optics_gfx_color c, uint8_t a) {
    if (((c >> 24) & 0xFFu) == 0 || a == 0)
        return 0;
    return ((uint32_t)a << 24) | (c & 0x00FFFFFFu);
}

/* Scale a straight-sRGB colour's alpha channel by `o` (clamped 0..1) — the
 * fade bake behind optics_ui_set_opacity. Straight RGB is preserved verbatim. */
static inline optics_gfx_color optics_ui__opacity_color(optics_gfx_color c, float o) {
    if (o <= 0.0f)
        return 0;
    if (o >= 1.0f)
        return c;
    uint32_t a = (uint32_t)((float)((c >> 24) & 0xFFu) * o + 0.5f);
    return a == 0 ? 0 : ((a << 24) | (c & 0x00FFFFFFu));
}

#endif
