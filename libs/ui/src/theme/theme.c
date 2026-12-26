/* theme.c — Default tokens, size-aware theme updates and equality. */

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
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba(0, 0, 0, 0x54)};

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
    /* Straight sRGB `optics_gfx_color`: RGB holds full-precision sRGB while
     * alpha controls linear-light translucency during blending. */
    t.color_scrollbar_track = 0;
    t.color_scrollbar_thumb = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0x22);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0x3d);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0x5c);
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
    t.shadow_overlay = (optics_ui_shadow){
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba(0x0f, 0x17, 0x2a, 0x24)};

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
    t.color_scrollbar_thumb = optics_gfx_color_rgba(0x16, 0x18, 0x1d, 0x20);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba(0x16, 0x18, 0x1d, 0x38);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba(0x16, 0x18, 0x1d, 0x52);
    t.color_slider_track = optics_gfx_color_rgba(0xd8, 0xdc, 0xe6, 0xff);
    t.color_slider_fill = t.color_accent;
    t.color_slider_knob = t.color_fg;
    t.slider_track_thickness = 6.0f;
    t.slider_knob_size = 14.0f;

    return t;
}

static bool optics_ui__float_equal(float a, float b) {
    return a == b || (isnan(a) && isnan(b));
}

static bool optics_ui__shadow_equal(optics_ui_shadow a, optics_ui_shadow b) {
    return optics_ui__float_equal(a.offset_x, b.offset_x) &&
           optics_ui__float_equal(a.offset_y, b.offset_y) &&
           optics_ui__float_equal(a.blur, b.blur) && optics_ui__float_equal(a.spread, b.spread) &&
           a.color == b.color;
}

/* Field-wise theme equality. optics_ui_theme carries alignment padding (8-byte
 * aligned for `font`, fields end on a 4-byte boundary); struct assignment and
 * by-value calls do not preserve padding bytes (C23 6.2.6.1p6), so memcmp
 * produces spurious mismatches. */
bool optics_ui__theme_equal(const optics_ui_theme *a, const optics_ui_theme *b) {
    static_assert(sizeof(optics_ui_theme) -
                          (offsetof(optics_ui_theme, focus_ring_width) + sizeof(float)) <
                      alignof(optics_ui_theme),
                  "optics_ui__theme_equal must be updated when optics_ui_theme grows");
    return a->size == b->size && a->color_bg == b->color_bg && a->color_fg == b->color_fg &&
           a->color_accent == b->color_accent && a->color_border == b->color_border &&
           a->color_hover == b->color_hover && a->color_active == b->color_active &&
           a->color_disabled == b->color_disabled && a->color_error == b->color_error &&
           a->color_surface == b->color_surface &&
           a->color_surface_sunken == b->color_surface_sunken &&
           a->color_surface_elevated == b->color_surface_elevated &&
           optics_ui__float_equal(a->padding, b->padding) &&
           optics_ui__float_equal(a->gap, b->gap) &&
           optics_ui__float_equal(a->corner_radius, b->corner_radius) &&
           optics_ui__float_equal(a->border_width, b->border_width) && a->font == b->font &&
           optics_ui__float_equal(a->font_size, b->font_size) &&
           optics_ui__float_equal(a->icon_size, b->icon_size) &&
           optics_ui__float_equal(a->font_size_title, b->font_size_title) &&
           optics_ui__float_equal(a->font_size_h1, b->font_size_h1) &&
           optics_ui__float_equal(a->font_size_h2, b->font_size_h2) &&
           optics_ui__float_equal(a->font_size_h3, b->font_size_h3) &&
           optics_ui__float_equal(a->font_weight, b->font_weight) &&
           optics_ui__float_equal(a->font_weight_bold, b->font_weight_bold) &&
           optics_ui__float_equal(a->scrollbar_width, b->scrollbar_width) &&
           optics_ui__float_equal(a->scrollbar_radius, b->scrollbar_radius) &&
           optics_ui__float_equal(a->scrollbar_min_thumb_h, b->scrollbar_min_thumb_h) &&
           optics_ui__float_equal(a->scrollbar_edge_inset, b->scrollbar_edge_inset) &&
           optics_ui__float_equal(a->scrollbar_content_gap, b->scrollbar_content_gap) &&
           a->color_scrollbar_track == b->color_scrollbar_track &&
           a->color_scrollbar_thumb == b->color_scrollbar_thumb &&
           a->color_scrollbar_thumb_hover == b->color_scrollbar_thumb_hover &&
           a->color_scrollbar_thumb_active == b->color_scrollbar_thumb_active &&
           a->scrollbar_auto_hide == b->scrollbar_auto_hide &&
           optics_ui__float_equal(a->slider_track_thickness, b->slider_track_thickness) &&
           optics_ui__float_equal(a->slider_knob_size, b->slider_knob_size) &&
           a->color_slider_track == b->color_slider_track &&
           a->color_slider_fill == b->color_slider_fill &&
           a->color_slider_knob == b->color_slider_knob && a->color_success == b->color_success &&
           a->color_warning == b->color_warning &&
           optics_ui__shadow_equal(a->shadow_overlay, b->shadow_overlay) &&
           optics_ui__float_equal(a->focus_ring_width, b->focus_ring_width);
}

/* Keep the default values of tokens outside the caller's declared prefix.
 * Inside the prefix zero is meaningful, including transparent colours
 * (ADR-0032, ADR-0196). */
static optics_ui_theme optics_ui__theme_copy_in(const optics_ui_theme *src) {
    optics_ui_theme t = optics_ui_theme_default();
    if (!src->size)
        return t;
    size_t n = src->size;
    if (n > sizeof(optics_ui_theme))
        n = sizeof(optics_ui_theme);
    memcpy(&t, src, n);
    /* The library's notion of the layout wins from here on. */
    t.size = sizeof(optics_ui_theme);
    return t;
}

static void optics_ui__theme_normalize(optics_ui_theme *t) {
    if (t->font_size_title <= 0.0f)
        t->font_size_title = t->font_size * (24.0f / 14.0f);
    if (t->font_size_h1 <= 0.0f)
        t->font_size_h1 = t->font_size * (20.0f / 14.0f);
    if (t->font_size_h2 <= 0.0f)
        t->font_size_h2 = t->font_size * (16.0f / 14.0f);
    if (t->font_size_h3 <= 0.0f)
        t->font_size_h3 = t->font_size;
    if (t->font_weight <= 0.0f)
        t->font_weight = 400.0f;
    if (t->font_weight_bold <= 0.0f)
        t->font_weight_bold = 700.0f;
    if (t->scrollbar_width <= 0.0f)
        t->scrollbar_width = 8.0f;
    if (t->scrollbar_radius < 0.0f)
        t->scrollbar_radius = t->scrollbar_width * 0.5f;
    if (t->scrollbar_min_thumb_h <= 0.0f)
        t->scrollbar_min_thumb_h = 28.0f;
    if (t->scrollbar_edge_inset < 0.0f || !isfinite(t->scrollbar_edge_inset))
        t->scrollbar_edge_inset = 0.0f;
    if (t->scrollbar_content_gap < 0.0f || !isfinite(t->scrollbar_content_gap))
        t->scrollbar_content_gap = 0.0f;
    if (t->slider_track_thickness <= 0.0f)
        t->slider_track_thickness = 6.0f;
    if (t->slider_knob_size <= 0.0f)
        t->slider_knob_size = 14.0f;
}

void optics_ui_set_theme(optics_ui *ui, optics_ui_theme theme) {
    if (!ui)
        return;
    optics_ui_theme next = optics_ui__theme_copy_in(&theme);
    optics_ui__theme_normalize(&next);
    if (ui->building && !optics_ui__theme_equal(&ui->theme, &next))
        ui->theme_changed_this_frame = true;
    ui->theme = next;
}

optics_ui_theme optics_ui_get_theme(const optics_ui *ui) {
    /* By-value return cannot clamp against the caller's layout (the
     * library cannot know it), so the guard works the other way: the
     * caller copies the prefix it knows and must consult .size. The
     * returned struct always carries the library's current
     * sizeof(optics_ui_theme) so a mismatch is detectable rather than silent. */
    optics_ui_theme t = ui ? ui->theme : optics_ui_theme_default();
    t.size = sizeof(optics_ui_theme);
    return t;
}
