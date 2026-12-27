/* theme.c — Presets, theme updates and equality. */

#include "../internal.h"

optics_ui_theme optics_ui_theme_dark(void) {
    optics_ui_theme t = {};
    /* Neutral controls and groups share one hue. Recess the input well
     * below both the canvas and controls so borderless fields remain visible
     * even outside a group (ADR-0105). */
    t.color_bg = optics_gfx_color_rgba(0x15, 0x15, 0x19, 0xff);
    t.color_fg = optics_gfx_color_rgba(0xf4, 0xf6, 0xfc, 0xff);
    t.color_accent = optics_gfx_color_rgba(0x66, 0x9c, 0xff, 0xff);
    t.color_border = optics_gfx_color_rgba(0x34, 0x34, 0x38, 0xff);
    t.color_hover = 0; /* hover highlight opt-in */
    t.color_active = optics_gfx_color_rgba(0x3c, 0x3c, 0x40, 0xff);
    t.color_disabled = optics_gfx_color_rgba(0x92, 0x92, 0x96, 0xff);
    t.color_error = optics_gfx_color_rgba(0xff, 0x80, 0x7f, 0xff);
    t.color_success = optics_gfx_color_rgba(0x40, 0xd2, 0x68, 0xff);
    t.color_warning = optics_gfx_color_rgba(0xff, 0xa6, 0x26, 0xff);
    t.shadow_overlay = (optics_ui_shadow){
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba(0x00, 0x00, 0x00, 0x78)};

    t.color_surface = optics_gfx_color_rgba(0x28, 0x28, 0x2c, 0xff);
    t.color_surface_sunken = optics_gfx_color_rgba(0x0c, 0x0c, 0x10, 0xff);
    t.color_surface_elevated = optics_gfx_color_rgba(0x1e, 0x1e, 0x22, 0xff);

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
    t.color_slider_track = t.color_active;
    t.color_slider_fill = t.color_accent;
    t.color_slider_knob = t.color_fg;
    t.slider_track_thickness = 6.0f;
    t.slider_knob_size = 14.0f;

    return t;
}

optics_ui_theme optics_ui_theme_default(void) {
    optics_ui_theme t = {};
    t.color_bg = optics_gfx_color_rgba(0xf3, 0xf5, 0xf9, 0xff);
    t.color_fg = optics_gfx_color_rgba(0x1d, 0x21, 0x2c, 0xff);
    t.color_accent = optics_gfx_color_rgba(0x2b, 0x65, 0xe8, 0xff);
    t.color_border = optics_gfx_color_rgba(0xd5, 0xd6, 0xdb, 0xff);
    t.color_hover = 0; /* hover highlight opt-in */
    t.color_active = optics_gfx_color_rgba(0xd3, 0xd3, 0xd5, 0xff);
    t.color_disabled = optics_gfx_color_rgba(0x76, 0x76, 0x79, 0xff);
    t.color_error = optics_gfx_color_rgba(0xba, 0x00, 0x25, 0xff);
    t.color_success = optics_gfx_color_rgba(0x00, 0x6a, 0x2c, 0xff);
    t.color_warning = optics_gfx_color_rgba(0x90, 0x48, 0x00, 0xff);
    t.shadow_overlay = (optics_ui_shadow){
        .offset_y = 8.0f, .blur = 20.0f, .color = optics_gfx_color_rgba(0x00, 0x00, 0x00, 0x2e)};

    t.color_surface = optics_gfx_color_rgba(0xea, 0xea, 0xec, 0xff);
    t.color_surface_sunken = optics_gfx_color_rgba(0xdf, 0xdf, 0xe1, 0xff);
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
    t.color_scrollbar_thumb = optics_gfx_color_rgba(0x1d, 0x21, 0x2c, 0x20);
    t.color_scrollbar_thumb_hover = optics_gfx_color_rgba(0x1d, 0x21, 0x2c, 0x38);
    t.color_scrollbar_thumb_active = optics_gfx_color_rgba(0x1d, 0x21, 0x2c, 0x52);
    t.color_slider_track = t.color_active;
    t.color_slider_fill = t.color_accent;
    t.color_slider_knob = t.color_accent;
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

/* Padding bytes are unspecified after assignment or a by-value call
 * (C23 6.2.6.1p6). Compare theme fields individually. */
bool optics_ui__theme_equal(const optics_ui_theme *a, const optics_ui_theme *b) {
    static_assert(sizeof(optics_ui_theme) -
                          (offsetof(optics_ui_theme, focus_ring_width) + sizeof(float)) <
                      alignof(optics_ui_theme),
                  "optics_ui__theme_equal must be updated when optics_ui_theme grows");
    return a->color_bg == b->color_bg && a->color_fg == b->color_fg &&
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
    optics_ui__theme_normalize(&theme);
    if (ui->building && !optics_ui__theme_equal(&ui->theme, &theme))
        ui->theme_changed_this_frame = true;
    ui->theme = theme;
}

optics_ui_theme optics_ui_get_theme(const optics_ui *ui) {
    return ui ? ui->theme : optics_ui_theme_default();
}
