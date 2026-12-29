use crate::{Color, Shadow, sys};

/// A complete palette. Transparent colors are literal. To customize a few
/// tokens, start with [`Theme::light`] or [`Theme::dark`].
#[derive(Debug, Clone, Copy)]
pub struct Theme(pub(crate) sys::optics_ui_theme);

impl Theme {
    pub fn light() -> Theme {
        Theme(unsafe { sys::optics_ui_theme_default() })
    }

    pub fn dark() -> Theme {
        Theme(unsafe { sys::optics_ui_theme_dark() })
    }

    pub fn from_raw(raw: sys::optics_ui_theme) -> Theme {
        Theme(raw)
    }

    pub fn raw(&self) -> sys::optics_ui_theme {
        self.0
    }

    pub fn with_bg(mut self, color: Color) -> Theme {
        self.0.color_bg = color.raw();
        self
    }

    pub fn with_fg(mut self, color: Color) -> Theme {
        self.0.color_fg = color.raw();
        self
    }

    pub fn with_accent(mut self, color: Color) -> Theme {
        self.0.color_accent = color.raw();
        self
    }

    pub fn with_border(mut self, color: Color) -> Theme {
        self.0.color_border = color.raw();
        self
    }

    pub fn with_hover(mut self, color: Color) -> Theme {
        self.0.color_hover = color.raw();
        self
    }

    pub fn with_active(mut self, color: Color) -> Theme {
        self.0.color_active = color.raw();
        self
    }

    pub fn with_surface(mut self, color: Color) -> Theme {
        self.0.color_surface = color.raw();
        self
    }

    pub fn with_surface_sunken(mut self, color: Color) -> Theme {
        self.0.color_surface_sunken = color.raw();
        self
    }

    pub fn with_surface_elevated(mut self, color: Color) -> Theme {
        self.0.color_surface_elevated = color.raw();
        self
    }

    pub fn with_disabled(mut self, color: Color) -> Theme {
        self.0.color_disabled = color.raw();
        self
    }

    pub fn with_error(mut self, color: Color) -> Theme {
        self.0.color_error = color.raw();
        self
    }

    pub fn with_success(mut self, color: Color) -> Theme {
        self.0.color_success = color.raw();
        self
    }

    pub fn with_warning(mut self, color: Color) -> Theme {
        self.0.color_warning = color.raw();
        self
    }

    /// The elevation every floating surface casts (menus, popups, toasts,
    /// the command palette). `Shadow::NONE` disables it.
    pub fn with_overlay_shadow(mut self, shadow: Shadow) -> Theme {
        self.0.shadow_overlay = shadow.to_raw();
        self
    }

    pub fn with_slider_track_color(mut self, color: Color) -> Theme {
        self.0.color_slider_track = color.raw();
        self
    }

    pub fn with_slider_fill_color(mut self, color: Color) -> Theme {
        self.0.color_slider_fill = color.raw();
        self
    }

    pub fn with_slider_knob_color(mut self, color: Color) -> Theme {
        self.0.color_slider_knob = color.raw();
        self
    }

    pub fn with_slider_track_thickness(mut self, thickness: f32) -> Theme {
        self.0.slider_track_thickness = thickness;
        self
    }

    pub fn with_slider_knob_size(mut self, size: f32) -> Theme {
        self.0.slider_knob_size = size;
        self
    }

    pub fn with_scrollbar_track_color(mut self, color: Color) -> Theme {
        self.0.color_scrollbar_track = color.raw();
        self
    }

    pub fn with_scrollbar_thumb_color(mut self, color: Color) -> Theme {
        self.0.color_scrollbar_thumb = color.raw();
        self
    }

    pub fn with_scrollbar_thumb_hover_color(mut self, color: Color) -> Theme {
        self.0.color_scrollbar_thumb_hover = color.raw();
        self
    }

    pub fn with_scrollbar_thumb_active_color(mut self, color: Color) -> Theme {
        self.0.color_scrollbar_thumb_active = color.raw();
        self
    }

    pub fn with_scrollbar_auto_hide(mut self, enabled: bool) -> Theme {
        self.0.scrollbar_auto_hide = enabled;
        self
    }

    pub fn with_scrollbar_width(mut self, width: f32) -> Theme {
        self.0.scrollbar_width = width;
        self
    }

    pub fn with_scrollbar_radius(mut self, radius: f32) -> Theme {
        self.0.scrollbar_radius = radius;
        self
    }

    pub fn with_scrollbar_min_thumb_h(mut self, min_h: f32) -> Theme {
        self.0.scrollbar_min_thumb_h = min_h;
        self
    }

    pub fn with_scrollbar_edge_inset(mut self, inset: f32) -> Theme {
        self.0.scrollbar_edge_inset = inset;
        self
    }

    pub fn with_scrollbar_content_gap(mut self, gap: f32) -> Theme {
        self.0.scrollbar_content_gap = gap;
        self
    }

    pub fn with_font_size(mut self, size: f32) -> Theme {
        self.0.font_size = size;
        self
    }

    pub fn with_icon_size(mut self, size: f32) -> Theme {
        self.0.icon_size = size;
        self
    }

    pub fn icon_size(&self) -> f32 {
        self.0.icon_size
    }

    pub fn with_font_size_sm(mut self, size: f32) -> Theme {
        self.0.font_size_h3 = size;
        self
    }

    pub fn with_font_size_lg(mut self, size: f32) -> Theme {
        self.0.font_size_title = size;
        self
    }

    pub fn font_size_sm(&self) -> f32 {
        self.0.font_size_h3
    }

    pub fn font_size_lg(&self) -> f32 {
        self.0.font_size_title
    }

    pub fn with_padding(mut self, padding: f32) -> Theme {
        self.0.padding = padding;
        self
    }

    pub fn with_gap(mut self, gap: f32) -> Theme {
        self.0.gap = gap;
        self
    }

    pub fn with_corner_radius(mut self, radius: f32) -> Theme {
        self.0.corner_radius = radius;
        self
    }

    pub fn with_border_width(mut self, width: f32) -> Theme {
        self.0.border_width = width;
        self
    }

    pub fn with_focus_ring_width(mut self, width: f32) -> Theme {
        self.0.focus_ring_width = width;
        self
    }

    pub fn bg(&self) -> Color {
        Color::from_raw(self.0.color_bg)
    }

    pub fn fg(&self) -> Color {
        Color::from_raw(self.0.color_fg)
    }

    pub fn accent(&self) -> Color {
        Color::from_raw(self.0.color_accent)
    }

    pub fn border(&self) -> Color {
        Color::from_raw(self.0.color_border)
    }

    pub fn hover(&self) -> Color {
        Color::from_raw(self.0.color_hover)
    }

    pub fn active(&self) -> Color {
        Color::from_raw(self.0.color_active)
    }

    pub fn disabled(&self) -> Color {
        Color::from_raw(self.0.color_disabled)
    }

    pub fn error(&self) -> Color {
        Color::from_raw(self.0.color_error)
    }

    pub fn success(&self) -> Color {
        Color::from_raw(self.0.color_success)
    }

    pub fn warning(&self) -> Color {
        Color::from_raw(self.0.color_warning)
    }

    pub fn surface(&self) -> Color {
        Color::from_raw(self.0.color_surface)
    }

    pub fn surface_sunken(&self) -> Color {
        Color::from_raw(self.0.color_surface_sunken)
    }

    pub fn surface_elevated(&self) -> Color {
        Color::from_raw(self.0.color_surface_elevated)
    }

    pub fn overlay_shadow(&self) -> Shadow {
        Shadow::from_raw(self.0.shadow_overlay)
    }

    pub fn font_size(&self) -> f32 {
        self.0.font_size
    }

    pub fn corner_radius(&self) -> f32 {
        self.0.corner_radius
    }

    pub fn border_width(&self) -> f32 {
        self.0.border_width
    }

    pub fn focus_ring_width(&self) -> f32 {
        self.0.focus_ring_width
    }

    pub fn padding(&self) -> f32 {
        self.0.padding
    }

    pub fn gap(&self) -> f32 {
        self.0.gap
    }

    pub fn scrollbar_width(&self) -> f32 {
        self.0.scrollbar_width
    }

    pub fn scrollbar_radius(&self) -> f32 {
        self.0.scrollbar_radius
    }

    pub fn scrollbar_min_thumb_h(&self) -> f32 {
        self.0.scrollbar_min_thumb_h
    }

    pub fn scrollbar_edge_inset(&self) -> f32 {
        self.0.scrollbar_edge_inset
    }

    pub fn scrollbar_content_gap(&self) -> f32 {
        self.0.scrollbar_content_gap
    }

    pub fn scrollbar_auto_hide(&self) -> bool {
        self.0.scrollbar_auto_hide
    }

    pub fn slider_track_thickness(&self) -> f32 {
        self.0.slider_track_thickness
    }

    pub fn slider_knob_size(&self) -> f32 {
        self.0.slider_knob_size
    }
}

impl Default for Theme {
    /// The Rust-side default is the dark theme. `Theme::default()` therefore
    /// means exactly `Default::default()` — there is no second, inherent
    /// `default()` that shadows the trait and returns something else.
    /// (The C entry point `optics_ui_theme_default` is the *light* theme; use
    /// [`Theme::light`] when that is what is meant.)
    fn default() -> Self {
        Theme::dark()
    }
}

/// A set of style overrides.
#[derive(Debug, Clone, Copy, Default)]
pub struct Style(pub(crate) sys::optics_ui_style);

impl Style {
    pub fn new() -> Style {
        Style::default()
    }

    pub fn with_bg(mut self, color: Color) -> Style {
        self.0.bg = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_BG as u32;
        self
    }

    pub fn with_fg(mut self, color: Color) -> Style {
        self.0.fg = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_FG as u32;
        self
    }

    pub fn with_accent(mut self, color: Color) -> Style {
        self.0.accent = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_ACCENT as u32;
        self
    }

    pub fn with_border(mut self, color: Color) -> Style {
        self.0.border = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_BORDER as u32;
        self
    }

    pub fn with_corner_radius(mut self, r: f32) -> Style {
        self.0.corner_radius = r;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_CORNER_RADIUS as u32;
        self
    }

    pub fn with_font_size(mut self, size: f32) -> Style {
        self.0.font_size = size;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_FONT_SIZE as u32;
        self
    }

    pub fn with_icon_size(mut self, size: f32) -> Style {
        self.0.icon_size = size;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_ICON_SIZE as u32;
        self
    }

    pub fn with_bg_hover(mut self, color: Color) -> Style {
        self.0.bg_hover = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_BG_HOVER as u32;
        self
    }

    pub fn with_bg_pressed(mut self, color: Color) -> Style {
        self.0.bg_pressed = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_BG_PRESSED as u32;
        self
    }

    pub fn with_border_width(mut self, width: f32) -> Style {
        self.0.border_width = width;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_BORDER_WIDTH as u32;
        self
    }

    pub fn with_padding(mut self, padding: f32) -> Style {
        self.0.padding = padding;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_PADDING as u32;
        self
    }

    pub fn with_gap(mut self, gap: f32) -> Style {
        self.0.gap = gap;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_GAP as u32;
        self
    }

    pub fn with_outline_color(mut self, color: Color) -> Style {
        self.0.outline_color = color.raw();
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_OUTLINE_COLOR as u32;
        self
    }

    pub fn with_outline_width(mut self, width: f32) -> Style {
        self.0.outline_width = width;
        self.0.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_OUTLINE_WIDTH as u32;
        self
    }

    /// Overlay every field set in `overrides` onto `self`, preserving fields
    /// that `overrides` left unset.
    #[must_use]
    pub fn merge(mut self, overrides: Style) -> Style {
        use sys::optics_ui_style_field as F;
        // Exhaustive destructure so adding a field to `optics_ui_style` in C
        // fails compilation here until `merge` handles it.
        let sys::optics_ui_style {
            fields,
            bg,
            bg_hover,
            bg_pressed,
            fg,
            border,
            accent,
            corner_radius,
            border_width,
            padding,
            gap,
            font_size,
            icon_size,
            outline_color,
            outline_width,
        } = overrides.0;
        if (fields & F::OPTICS_UI_STYLE_BG as u32) != 0 {
            self.0.bg = bg;
        }
        if (fields & F::OPTICS_UI_STYLE_BG_HOVER as u32) != 0 {
            self.0.bg_hover = bg_hover;
        }
        if (fields & F::OPTICS_UI_STYLE_BG_PRESSED as u32) != 0 {
            self.0.bg_pressed = bg_pressed;
        }
        if (fields & F::OPTICS_UI_STYLE_FG as u32) != 0 {
            self.0.fg = fg;
        }
        if (fields & F::OPTICS_UI_STYLE_BORDER as u32) != 0 {
            self.0.border = border;
        }
        if (fields & F::OPTICS_UI_STYLE_ACCENT as u32) != 0 {
            self.0.accent = accent;
        }
        if (fields & F::OPTICS_UI_STYLE_CORNER_RADIUS as u32) != 0 {
            self.0.corner_radius = corner_radius;
        }
        if (fields & F::OPTICS_UI_STYLE_BORDER_WIDTH as u32) != 0 {
            self.0.border_width = border_width;
        }
        if (fields & F::OPTICS_UI_STYLE_PADDING as u32) != 0 {
            self.0.padding = padding;
        }
        if (fields & F::OPTICS_UI_STYLE_GAP as u32) != 0 {
            self.0.gap = gap;
        }
        if (fields & F::OPTICS_UI_STYLE_FONT_SIZE as u32) != 0 {
            self.0.font_size = font_size;
        }
        if (fields & F::OPTICS_UI_STYLE_ICON_SIZE as u32) != 0 {
            self.0.icon_size = icon_size;
        }
        if (fields & F::OPTICS_UI_STYLE_OUTLINE_COLOR as u32) != 0 {
            self.0.outline_color = outline_color;
        }
        if (fields & F::OPTICS_UI_STYLE_OUTLINE_WIDTH as u32) != 0 {
            self.0.outline_width = outline_width;
        }
        self.0.fields |= fields;
        self
    }

    pub fn raw(self) -> sys::optics_ui_style {
        self.0
    }

    pub fn from_raw(raw: sys::optics_ui_style) -> Style {
        Style(raw)
    }
}
