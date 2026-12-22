/* theme.c — default token sets (reference/api.md). */

#include "../internal.h"

optics_ui_theme optics_ui_theme_dark(void) {
    optics_ui_theme t = {};
    t.size = sizeof(optics_ui_theme);
    /* Zen dark mode — borderless Luminance-as-Elevation tonal ladder (ADR-0105):
     * sRGB has negligible headroom below a dark canvas, so instead of sinking
     * inputs and tracks toward black (where borderless edges dissolve into the
     * canvas), the canvas anchors at the floor (#16181d) and every interactive
     * surface steps cleanly upward:
     *   L0 canvas (#16181d) < L1 surface/sidebar (#20242d)
     *   < L2 input/track well (#272c37) < L3 elevated overlay (#303644)
     *   < L4 active/selected (#3f4658). */
    t.color_bg = optics_gfx_color_rgba(0x16, 0x18, 0x1d, 0xff); /* deep calm floor canvas */
    t.color_fg = optics_gfx_color_rgba(0xe6, 0xe8, 0xee, 0xff); /* soft off-white ink */
    t.color_accent =
        optics_gfx_color_rgba(0x3d, 0x6e, 0xe0, 0xff); /* calm blue, white text 4.7:1 */

    t.color_border = optics_gfx_color_rgba(0x33, 0x38, 0x46, 0xff); /* quiet hairline */
    t.color_hover = 0;                                              /* hover highlight opt-in */
    t.color_active = optics_gfx_color_rgba(0x3f, 0x46, 0x58, 0xff); /* L4 decisive selected */

    t.color_disabled = optics_gfx_color_rgba(0x7c, 0x84, 0x96, 0xff); /* muted slate */
    t.color_error = optics_gfx_color_rgba(0xe0, 0x5a, 0x5a, 0xff);    /* restrained crimson */
    t.color_success = optics_gfx_color_rgba(0x44, 0xb0, 0x72, 0xff);  /* calm sage-emerald */
    t.color_warning = optics_gfx_color_rgba(0xd4, 0x9a, 0x38, 0xff);  /* warm muted amber */
    t.shadow_overlay = (optics_ui_shadow){
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba_premul(0, 0, 0, 0x54)};

    t.color_surface = optics_gfx_color_rgba(0x20, 0x24, 0x2d, 0xff);          /* L1 sidebar/btn */
    t.color_surface_sunken = optics_gfx_color_rgba(0x27, 0x2c, 0x37, 0xff);   /* L2 input/track */
    t.color_surface_elevated = optics_gfx_color_rgba(0x30, 0x36, 0x44, 0xff); /* L3 overlay */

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
    t.scrollbar_edge_inset = 4.0f;
    t.scrollbar_content_gap = 8.0f;
    /* Colors are PREMULTIPLIED (see optics_gfx_color): a translucent white
     * must go through _premul, or its RGB stays 255 and the "subtle" thumb
     * composites as an opaque white slab over the content. */
    t.color_scrollbar_track = 0;
    t.color_scrollbar_thumb = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x22);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x3d);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba_premul(0xff, 0xff, 0xff, 0x5c);
    /* Thin tracks (sliders, progress bars, off-switches) lift above the dark
     * canvas instead of sinking toward black, where sRGB headroom is exhausted. */
    t.color_slider_track = optics_gfx_color_rgba(0x32, 0x37, 0x45, 0xff);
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
    t.color_hover = 0; /* hover highlight opt-in */
    t.color_active = optics_gfx_color_rgba(0xd0, 0xd5, 0xe0, 0xff);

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
    t.color_surface_sunken = optics_gfx_color_rgba(0xe5, 0xe8, 0xef, 0xff);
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
    t.scrollbar_edge_inset = 4.0f;
    t.scrollbar_content_gap = 8.0f;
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
