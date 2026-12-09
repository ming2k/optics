/* theme.c — default token sets (reference/api.md). */

#include "../internal.h"

optics_ui_theme optics_ui_theme_dark(void) {
    optics_ui_theme t = {};
    t.size = sizeof(optics_ui_theme);
    /* Zen dark mode: soft charcoal-grey canvas (#1e2026) instead of near-black
     * to reduce halation/eye strain and leave clear tonal headroom both below
     * (sunken wells) and above (resting controls, hover, active). */
    t.color_bg = optics_gfx_color_rgba(0x1e, 0x20, 0x26, 0xff); /* soft charcoal canvas */
    t.color_fg = optics_gfx_color_rgba(0xe6, 0xe8, 0xee, 0xff); /* soft off-white ink */
    t.color_accent =
        optics_gfx_color_rgba(0x3d, 0x6e, 0xe0, 0xff); /* calm blue, white text 4.7:1 */

    t.color_border = optics_gfx_color_rgba(0x36, 0x3a, 0x46, 0xff); /* quiet hairline */
    t.color_hover = 0; /* hover highlight opt-in (see optics_ui_theme_classic) */
    t.color_active = optics_gfx_color_rgba(0x3e, 0x43, 0x50, 0xff); /* pressed / selected surface */

    t.color_disabled = optics_gfx_color_rgba(0x7c, 0x84, 0x96, 0xff); /* muted slate */
    t.color_error = optics_gfx_color_rgba(0xe0, 0x5a, 0x5a, 0xff);    /* restrained crimson */
    t.color_success = optics_gfx_color_rgba(0x44, 0xb0, 0x72, 0xff);  /* calm sage-emerald */
    t.color_warning = optics_gfx_color_rgba(0xd4, 0x9a, 0x38, 0xff);  /* warm muted amber */
    t.shadow_overlay = (optics_ui_shadow){
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba_premul(0, 0, 0, 0x54)};

    t.color_surface = optics_gfx_color_rgba(0x2a, 0x2d, 0x36, 0xff);
    /* A borderless design language draws control boundaries with surface
     * steps, not strokes (ADR-0105): the sunken well sits clearly below the
     * charcoal canvas so inputs, checkboxes, radios and tracks read at a glance. */
    t.color_surface_sunken = optics_gfx_color_rgba(0x13, 0x15, 0x1a, 0xff);
    t.color_surface_elevated = optics_gfx_color_rgba(0x2f, 0x33, 0x3e, 0xff);

    t.padding = 12.0f;
    t.gap = 8.0f;
    t.corner_radius = 6.0f;
    t.border_width = 0.0f;

    t.font = nullptr;
    t.font_size = 14.0f;
    t.icon_size = 0.0f;
    t.font_size_title = 28.0f;
    t.font_size_h1 = 22.0f;
    t.font_size_h2 = 18.0f;
    t.font_size_h3 = 15.0f;
    t.font_weight = 400.0f;
    t.font_weight_bold = 600.0f;

    /* Bare translucent pill thumb, no track gutter. */
    t.scrollbar_width = 6.0f;
    t.scrollbar_radius = 3.0f;
    t.scrollbar_min_thumb_h = 32.0f;
    /* Colors are PREMULTIPLIED (see optics_gfx_color): a translucent white
     * must go through _premul, or its RGB stays 255 and the "subtle" thumb
     * composites as an opaque white slab over the content. */
    t.color_scrollbar_track = 0;
    t.color_scrollbar_thumb = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x22);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x3d);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x5c);
    /* Thin tracks (sliders, progress bars, off-switches) lift above the dark
     * canvas instead of sinking toward black, where sRGB headroom is exhausted. */
    t.color_slider_track = optics_gfx_color_rgba(0x36, 0x3b, 0x47, 0xff);
    t.color_slider_fill = t.color_accent;
    t.color_slider_knob = t.color_fg;
    t.slider_track_thickness = 6.0f;
    t.slider_knob_size = 14.0f;

    return t;
}

optics_ui_theme optics_ui_theme_default(void) {
    optics_ui_theme t = {};
    t.size = sizeof(optics_ui_theme);
    /* Zen light mode: clean alabaster canvas with crisp tonal steps for
     * borderless controls and pure white elevated overlays. */
    t.color_bg = optics_gfx_color_rgba(0xf8, 0xf9, 0xfb, 0xff);
    t.color_fg = optics_gfx_color_rgba(0x16, 0x18, 0x1d, 0xff);
    t.color_accent = optics_gfx_color_rgba(0x3b, 0x6c, 0xe0, 0xff);

    t.color_border = optics_gfx_color_rgba(0xd8, 0xdc, 0xe3, 0xff);
    t.color_hover = 0; /* hover highlight opt-in (see optics_ui_theme_classic) */
    t.color_active = optics_gfx_color_rgba(0xd6, 0xda, 0xe3, 0xff);

    t.color_disabled = optics_gfx_color_rgba(0x8a, 0x92, 0xa1, 0xff);
    t.color_error = optics_gfx_color_rgba(0xcc, 0x3d, 0x3d, 0xff);
    t.color_success = optics_gfx_color_rgba(0x2c, 0x8c, 0x56, 0xff);
    t.color_warning = optics_gfx_color_rgba(0xb8, 0x7a, 0x1a, 0xff);
    t.shadow_overlay =
        (optics_ui_shadow){.offset_y = 8.0f,
                           .blur = 20.0f,
                           .color = optics_gfx_color_rgba_premul(0x0f, 0x17, 0x2a, 0x24)};

    t.color_surface = optics_gfx_color_rgba(0xec, 0xee, 0xf3, 0xff);
    /* See the dark theme note: the well must read against the canvas. */
    t.color_surface_sunken = optics_gfx_color_rgba(0xe7, 0xea, 0xf0, 0xff);
    t.color_surface_elevated = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff);

    t.padding = 12.0f;
    t.gap = 8.0f;
    t.corner_radius = 6.0f;
    t.border_width = 0.0f;

    t.font = nullptr;
    t.font_size = 14.0f;
    t.icon_size = 0.0f;
    t.font_size_title = 28.0f;
    t.font_size_h1 = 22.0f;
    t.font_size_h2 = 18.0f;
    t.font_size_h3 = 15.0f;
    t.font_weight = 400.0f;
    t.font_weight_bold = 600.0f;

    t.scrollbar_width = 6.0f;
    t.scrollbar_radius = 3.0f;
    t.scrollbar_min_thumb_h = 32.0f;
    t.color_scrollbar_track = 0;
    t.color_scrollbar_thumb = optics_gfx_color_rgba_premul(0x16, 0x18, 0x1d, 0x20);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba_premul(0x16, 0x18, 0x1d, 0x38);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba_premul(0x16, 0x18, 0x1d, 0x52);
    t.color_slider_track = optics_gfx_color_rgba(0xd8, 0xdc, 0xe6, 0xff);
    t.color_slider_fill = t.color_accent;
    t.color_slider_knob = t.color_fg;
    t.slider_track_thickness = 6.0f;
    t.slider_knob_size = 14.0f;

    return t;
}

optics_ui_theme optics_ui_theme_classic(bool dark) {
    optics_ui_theme t = dark ? optics_ui_theme_dark() : optics_ui_theme_default();
    t.color_hover = dark ? optics_gfx_color_rgba(0x34, 0x38, 0x43, 0xff)
                         : optics_gfx_color_rgba(0xe2, 0xe5, 0xec, 0xff);
    t.border_width = 1.0f;
    t.focus_ring_width = 1.5f;
    return t;
}
