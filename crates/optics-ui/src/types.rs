//! Small value types shared across the safe surface: geometry, colour, the
//! interaction response, and placement options.

use optics_ui_sys as sys;

/// An axis-aligned rectangle in UI-space (logical) pixels. Mirrors `optics_gfx_rect`.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Rect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl Rect {
    pub const ZERO: Rect = Rect {
        x: 0.0,
        y: 0.0,
        w: 0.0,
        h: 0.0,
    };

    pub(crate) fn from_raw(r: sys::optics_gfx_rect) -> Rect {
        Rect {
            x: r.x,
            y: r.y,
            w: r.w,
            h: r.h,
        }
    }

    pub(crate) fn to_raw(self) -> sys::optics_gfx_rect {
        sys::optics_gfx_rect {
            x: self.x,
            y: self.y,
            w: self.w,
            h: self.h,
        }
    }

    pub fn raw(self) -> sys::optics_gfx_rect {
        self.to_raw()
    }
}

/// A straight-sRGB colour with an 8-bit linear alpha channel, packed into a
/// `u32` (`0xAARRGGBB`). Mirrors `optics_gfx_color`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Color(pub sys::optics_gfx_color);

impl Color {
    pub const TRANSPARENT: Color = Color(0);

    pub fn rgb(r: u8, g: u8, b: u8) -> Color {
        Color::rgba(r, g, b, 255)
    }

    pub fn rgba(r: u8, g: u8, b: u8, a: u8) -> Color {
        // SAFETY: pure packing function, no state.
        Color(unsafe { sys::optics_gfx_color_rgba(r, g, b, a) })
    }

    pub fn from_rgba(r: u8, g: u8, b: u8, a: u8) -> Color {
        Self::rgba(r, g, b, a)
    }

    pub fn with_alpha(self, a: u8) -> Color {
        if a == 0 {
            Color::TRANSPARENT
        } else {
            Color(((a as u32) << 24) | (self.0 & 0x00FF_FFFF))
        }
    }

    pub fn components(self) -> (u8, u8, u8, u8) {
        let r = ((self.0 >> 16) & 0xFF) as u8;
        let g = ((self.0 >> 8) & 0xFF) as u8;
        let b = (self.0 & 0xFF) as u8;
        let a = ((self.0 >> 24) & 0xFF) as u8;
        (r, g, b, a)
    }

    pub fn r(self) -> u8 {
        ((self.0 >> 16) & 0xFF) as u8
    }

    pub fn g(self) -> u8 {
        ((self.0 >> 8) & 0xFF) as u8
    }

    pub fn b(self) -> u8 {
        (self.0 & 0xFF) as u8
    }

    pub fn a(self) -> u8 {
        ((self.0 >> 24) & 0xFF) as u8
    }

    /// Interpolate between `self` and `other` in premultiplied linear light
    /// (matching `optics_ui__lerp_color`) with `t` clamped to `[0.0, 1.0]`.
    /// Preserves exact hue when fading to/from `Color::TRANSPARENT`.
    #[must_use]
    pub fn lerp(self, other: Color, t: f32) -> Color {
        let t = if t.is_nan() { 0.0 } else { t.clamp(0.0, 1.0) };
        if t <= 0.0 {
            return self;
        }
        if t >= 1.0 {
            return other;
        }
        // SAFETY: pure math functions, no state.
        let la = unsafe { sys::optics_gfx_color_to_linear(self.0) };
        let lb = unsafe { sys::optics_gfx_color_to_linear(other.0) };
        let mixed = sys::optics_gfx_vec4 {
            x: la.x + (lb.x - la.x) * t,
            y: la.y + (lb.y - la.y) * t,
            z: la.z + (lb.z - la.z) * t,
            w: la.w + (lb.w - la.w) * t,
        };
        Color(unsafe { sys::optics_gfx_color_from_linear(mixed) })
    }

    pub fn raw(self) -> sys::optics_gfx_color {
        self.0
    }

    pub fn from_raw(raw: sys::optics_gfx_color) -> Self {
        Self(raw)
    }
}

#[cfg(test)]
mod color_tests {
    use super::Color;

    #[test]
    fn color_lerp_endpoints_midpoint_and_low_alpha_monotonicity() {
        let black = Color::rgb(0, 0, 0);
        let white = Color::rgb(255, 255, 255);
        assert_eq!(black.lerp(white, 0.0), black);
        assert_eq!(black.lerp(white, 1.0), white);
        assert_eq!(black.lerp(white, -1.0), black);
        assert_eq!(black.lerp(white, 2.0), white);
        assert_eq!(black.lerp(white, f32::NAN), black);

        // Linear-light midpoint of black and white is ~0.5 linear (~188 sRGB).
        let mid = black.lerp(white, 0.5);
        assert_eq!(mid.a(), 255);
        assert!((mid.r() as i32 - 188).abs() <= 1);
        assert!((mid.g() as i32 - 188).abs() <= 1);
        assert!((mid.b() as i32 - 188).abs() <= 1);

        // Fading from transparent preserves straight RGB hue and is strictly
        // monotonic in linear luminance (regression for 8-bit premul flicker).
        let wash = Color::rgba(120, 132, 162, 10);
        let mut prev_lin_sum = -1.0f32;
        for step in 0..=100 {
            let c = Color::TRANSPARENT.lerp(wash, step as f32 / 100.0);
            if c.a() > 0 {
                assert_eq!((c.r(), c.g(), c.b()), (120, 132, 162));
            }
            let lin = unsafe { crate::sys::optics_gfx_color_to_linear(c.0) };
            let sum = lin.x + lin.y + lin.z;
            assert!(
                sum >= prev_lin_sum - 1e-6,
                "non-monotonic luminance at step {step}: {sum} < {prev_lin_sum}"
            );
            prev_lin_sum = sum;
        }
    }
}

/// Widget-kind tags for skin replacement ([`crate::default_skin`],
/// ADR-0059). Re-exported from the raw bindings.
pub use sys::optics_ui_widget_kind as WidgetKind;

/// The per-kind content payload of a [`WidgetRecord`]. Raw bindgen layout.
pub use sys::optics_ui_widget_content as WidgetContent;

/// One wrapped/visible text line in a LABEL or TEXTEDIT record payload.
pub use sys::optics_ui_text_line as TextLine;

/// Which platform's text-editing keys the context honours (ADR-0202), as
/// returned by [`crate::Ui::key_convention`]. `Mac` binds Cmd as the shortcut
/// modifier and Option as the word modifier; `Pc` binds Ctrl for both. A
/// context created by this crate uses the platform's own convention.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeyConvention {
    Pc,
    Mac,
}

impl KeyConvention {
    /// The modifier bit app shortcuts should use so they match text editing:
    /// [`crate::mods::SUPER`] under `Mac`, [`crate::mods::CTRL`]
    /// under `Pc`.
    pub fn shortcut_mod(self) -> u32 {
        match self {
            Self::Mac => sys::OPTICS_UI_MOD_SUPER,
            Self::Pc => sys::OPTICS_UI_MOD_CTRL,
        }
    }

    pub(crate) fn from_raw(raw: sys::optics_ui_key_convention) -> Self {
        match raw {
            sys::optics_ui_key_convention::OPTICS_UI_KEYS_MAC => Self::Mac,
            _ => Self::Pc,
        }
    }
}

/// The semantic cursor hint returned by [`crate::Ui::cursor_hint`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u32)]
pub enum CursorHint {
    #[default]
    Default = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_DEFAULT as u32,
    Pointer = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_POINTER as u32,
    Text = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_TEXT as u32,
    ResizeNs = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NS as u32,
    ResizeEw = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_EW as u32,
    Grab = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRAB as u32,
    Grabbing = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRABBING as u32,
}

impl CursorHint {
    pub fn raw(&self) -> sys::optics_ui_cursor_hint {
        match self {
            Self::Pointer => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_POINTER,
            Self::Text => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_TEXT,
            Self::ResizeNs => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NS,
            Self::ResizeEw => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_EW,
            Self::Grab => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRAB,
            Self::Grabbing => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRABBING,
            Self::Default => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_DEFAULT,
        }
    }

    pub(crate) fn from_raw(raw: sys::optics_ui_cursor_hint) -> Self {
        match raw {
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_POINTER => Self::Pointer,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_TEXT => Self::Text,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NS => Self::ResizeNs,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_EW => Self::ResizeEw,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRAB => Self::Grab,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_GRABBING => Self::Grabbing,
            _ => Self::Default,
        }
    }
}
pub use sys::optics_ui_skin_fn as SkinFn;
pub use sys::optics_ui_style_resolved as StyleResolved;
pub use sys::optics_ui_widget_record as WidgetRecord;
pub use sys::optics_ui_widget_state as WidgetState;

/// Minimal built-in geometric chrome glyphs used by built-in UI patterns.
/// Application icons are registered per [`crate::Ui`] context via
/// [`crate::Ui::register_icon`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Icon {
    ChevronUp,
    ChevronDown,
    ChevronLeft,
    ChevronRight,
    /// Stroked check mark: the boolean-control glyph (measured checkboxes).
    Check,
}

impl Icon {
    pub fn raw(self) -> sys::optics_ui_icon_id {
        #[allow(clippy::wildcard_imports)]
        use sys::optics_ui_icon_id as ids;
        match self {
            Icon::ChevronUp => ids::OPTICS_UI_ICON_CHEVRON_UP,
            Icon::ChevronDown => ids::OPTICS_UI_ICON_CHEVRON_DOWN,
            Icon::ChevronLeft => ids::OPTICS_UI_ICON_CHEVRON_LEFT,
            Icon::ChevronRight => ids::OPTICS_UI_ICON_CHEVRON_RIGHT,
            Icon::Check => ids::OPTICS_UI_ICON_CHECK,
        }
    }
}

impl From<Icon> for sys::optics_ui_icon_id {
    fn from(icon: Icon) -> Self {
        icon.raw()
    }
}

/// Font family selection.
///
/// Built-in families resolve to system defaults (`Sans`, `Serif`, `Mono`);
/// custom families are registered at runtime via [`crate::Ui::register_font_family`]
/// or [`crate::Ui::register_font`] (ADR-0208).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum FontFamily {
    #[default]
    Sans,
    Serif,
    Mono,
    /// A custom typeface family registered on the active [`crate::Ui`] context.
    Custom(u32),
}

impl FontFamily {
    pub(crate) fn raw(self) -> sys::optics_ui_text_family {
        match self {
            FontFamily::Sans => sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_SANS,
            FontFamily::Serif => sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_SERIF,
            FontFamily::Mono => sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_MONO,
            FontFamily::Custom(id) => sys::optics_ui_text_family(id),
        }
    }

    pub(crate) fn from_raw(raw: sys::optics_ui_text_family) -> Self {
        match raw {
            sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_SANS => FontFamily::Sans,
            sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_SERIF => FontFamily::Serif,
            sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_MONO => FontFamily::Mono,
            other if other.0 >= sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_CUSTOM_BASE.0 => {
                FontFamily::Custom(other.0)
            }
            _ => FontFamily::Sans,
        }
    }
}

/// One font face (TTF/OTF/TTC bytes) supplied to [`crate::Ui::register_font_family`].
#[derive(Debug, Clone, Copy)]
pub struct FontFaceDesc<'a> {
    /// Raw font file bytes; copied by the engine during registration.
    pub bytes: &'a [u8],
    /// Face index inside a TTC archive (`0` for single-face TTF/OTF files).
    pub face_index: u32,
    /// CSS weight (`100.0..=900.0`), or `0.0` to infer from the font's OS/2 table.
    pub weight: f32,
    /// `true` for italic / oblique faces.
    pub italic: bool,
}

impl<'a> FontFaceDesc<'a> {
    /// Convenience constructor for a single-face TTF/OTF with auto-inferred weight & style.
    #[must_use]
    pub const fn new(bytes: &'a [u8]) -> Self {
        Self {
            bytes,
            face_index: 0,
            weight: 0.0,
            italic: false,
        }
    }

    #[must_use]
    pub const fn with_weight(mut self, weight: f32) -> Self {
        self.weight = weight;
        self
    }

    #[must_use]
    pub const fn with_italic(mut self, italic: bool) -> Self {
        self.italic = italic;
        self
    }
}

/// Text metrics.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct TextMetrics {
    pub width: f32,
    pub height: f32,
    pub baseline: f32,
}

impl TextMetrics {
    pub(crate) fn from_raw(m: sys::optics_ui_text_metrics) -> Self {
        Self {
            width: m.width,
            height: m.height,
            baseline: m.baseline,
        }
    }
}

/// Button styling variant.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ButtonVariant {
    #[default]
    Default,
    Primary,
    Subtle,
    Link,
}

impl ButtonVariant {
    pub fn raw(self) -> sys::optics_ui_button_variant {
        match self {
            ButtonVariant::Default => sys::optics_ui_button_variant::OPTICS_UI_BUTTON_DEFAULT,
            ButtonVariant::Primary => sys::optics_ui_button_variant::OPTICS_UI_BUTTON_PRIMARY,
            ButtonVariant::Subtle => sys::optics_ui_button_variant::OPTICS_UI_BUTTON_SUBTLE,
            ButtonVariant::Link => sys::optics_ui_button_variant::OPTICS_UI_BUTTON_LINK,
        }
    }
}

/// Checkbox appearance styling.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum CheckboxAppearance {
    #[default]
    Box,
    Switch,
    Radio,
}

impl CheckboxAppearance {
    pub fn raw(self) -> sys::optics_ui_checkbox_appearance {
        match self {
            CheckboxAppearance::Box => sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_BOX,
            CheckboxAppearance::Switch => {
                sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_SWITCH
            }
            CheckboxAppearance::Radio => {
                sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_RADIO
            }
        }
    }
}

/// Flex alignment along the cross axis (ADR-0028).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Align {
    Start,
    Center,
    End,
    #[default]
    Stretch,
}

impl Align {
    pub(crate) fn raw(self) -> sys::optics_ui_align {
        match self {
            Align::Start => sys::optics_ui_align::OPTICS_UI_START,
            Align::Center => sys::optics_ui_align::OPTICS_UI_CENTER,
            Align::End => sys::optics_ui_align::OPTICS_UI_END,
            Align::Stretch => sys::optics_ui_align::OPTICS_UI_STRETCH,
        }
    }
}

/// Drop information from a drag-and-drop target check.
#[derive(Debug, Clone, Default)]
pub struct DndDropInfo {
    pub is_hovered: bool,
    pub is_dropped: bool,
    pub action: u32,
    pub payload: Option<String>,
}

/// Eased interaction progress for a retained node (`hover_t` / `active_t` in
/// `[0.0, 1.0]`), queried before building a custom container or control.
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct NodeMotion {
    pub hover_t: f32,
    pub active_t: f32,
}

impl NodeMotion {
    pub(crate) fn from_raw(m: sys::optics_ui_node_motion) -> NodeMotion {
        NodeMotion {
            hover_t: m.hover_t,
            active_t: m.active_t,
        }
    }
}

/// The interaction result of the most recently built widget.
#[derive(Debug, Clone, Copy, Default)]
pub struct Response {
    pub rect: Rect,
    pub hovered: bool,
    pub pressed: bool,
    pub clicked: bool,
    pub right_clicked: bool,
    pub focused: bool,
    pub focus_visible: bool,
    pub changed: bool,
    pub submitted: bool,
    pub tabbed: bool,
    pub id: u64,
    pub state: u32,
    pub hover_t: f32,
    pub active_t: f32,
}

impl Response {
    pub(crate) fn from_raw(r: sys::optics_ui_response) -> Response {
        Response {
            rect: Rect::from_raw(r.rect),
            hovered: r.hovered,
            pressed: r.pressed,
            clicked: r.clicked,
            right_clicked: r.right_clicked,
            focused: r.focused,
            focus_visible: (r.state
                & (sys::optics_ui_widget_state::OPTICS_UI_STATE_FOCUS_VISIBLE as u32))
                != 0,
            changed: r.changed,
            submitted: r.submitted,
            tabbed: r.tabbed,
            id: r.id,
            state: r.state,
            hover_t: r.hover_t,
            active_t: r.active_t,
        }
    }
}

/// Visual theme token dictionary (ADR-0032).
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

    pub fn raw(self) -> sys::optics_ui_style {
        self.0
    }

    pub fn from_raw(raw: sys::optics_ui_style) -> Style {
        Style(raw)
    }
}

/// A closed z band for an absolutely-placed subtree ([`crate::Frame::place`], ADR-0060).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Band {
    Backdrop,
    Base,
    Chrome,
    #[default]
    Popup,
    Modal,
    Tooltip,
    Notify,
}

impl Band {
    pub(crate) fn raw(self) -> sys::optics_ui_band {
        match self {
            Band::Backdrop => sys::optics_ui_band::OPTICS_UI_BAND_BACKDROP,
            Band::Base => sys::optics_ui_band::OPTICS_UI_BAND_BASE,
            Band::Chrome => sys::optics_ui_band::OPTICS_UI_BAND_CHROME,
            Band::Popup => sys::optics_ui_band::OPTICS_UI_BAND_POPUP,
            Band::Modal => sys::optics_ui_band::OPTICS_UI_BAND_MODAL,
            Band::Tooltip => sys::optics_ui_band::OPTICS_UI_BAND_TOOLTIP,
            Band::Notify => sys::optics_ui_band::OPTICS_UI_BAND_NOTIFY,
        }
    }
}

/// Placement mode for `optics_ui_place`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum PlaceMode {
    Exact,
    #[default]
    Anchored,
    Centered,
    Tooltip,
    Backdrop,
}

impl PlaceMode {
    pub(crate) fn raw(self) -> sys::optics_ui_place_mode {
        match self {
            PlaceMode::Exact => sys::optics_ui_place_mode::OPTICS_UI_PLACE_EXACT,
            PlaceMode::Anchored => sys::optics_ui_place_mode::OPTICS_UI_PLACE_ANCHORED,
            PlaceMode::Centered => sys::optics_ui_place_mode::OPTICS_UI_PLACE_CENTERED,
            PlaceMode::Tooltip => sys::optics_ui_place_mode::OPTICS_UI_PLACE_TOOLTIP,
            PlaceMode::Backdrop => sys::optics_ui_place_mode::OPTICS_UI_PLACE_BACKDROP,
        }
    }
}

pub(crate) fn raw_corner_radii(r: optics_gfx::CornerRadii) -> sys::optics_gfx_corner_radii {
    let raw = r.to_raw();
    sys::optics_gfx_corner_radii {
        tl: raw.tl,
        tr: raw.tr,
        br: raw.br,
        bl: raw.bl,
    }
}

pub(crate) fn clamp_curvature(curvature: f32) -> f32 {
    if curvature.is_finite() {
        curvature.clamp(0.0, 1.0)
    } else {
        0.0
    }
}

/// Per-edge spacing in logical pixels (top, right, bottom, left; ADR-0180).
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Insets {
    pub top: f32,
    pub right: f32,
    pub bottom: f32,
    pub left: f32,
}

impl Insets {
    pub const ZERO: Insets = Insets {
        top: 0.0,
        right: 0.0,
        bottom: 0.0,
        left: 0.0,
    };

    #[inline]
    pub const fn all(v: f32) -> Self {
        Self {
            top: v,
            right: v,
            bottom: v,
            left: v,
        }
    }

    #[inline]
    pub const fn xy(h: f32, v: f32) -> Self {
        Self {
            top: v,
            right: h,
            bottom: v,
            left: h,
        }
    }

    #[inline]
    pub const fn trbl(top: f32, right: f32, bottom: f32, left: f32) -> Self {
        Self {
            top,
            right,
            bottom,
            left,
        }
    }

    pub(crate) fn to_raw(self) -> sys::optics_ui_insets {
        let pos = |v: f32| if v.is_finite() && v > 0.0 { v } else { 0.0 };
        sys::optics_ui_insets {
            top: pos(self.top),
            right: pos(self.right),
            bottom: pos(self.bottom),
            left: pos(self.left),
        }
    }
}

impl From<f32> for Insets {
    #[inline]
    fn from(v: f32) -> Self {
        Self::all(v)
    }
}

impl From<(f32, f32)> for Insets {
    #[inline]
    fn from((h, v): (f32, f32)) -> Self {
        Self::xy(h, v)
    }
}

impl From<[f32; 4]> for Insets {
    #[inline]
    fn from([t, r, b, l]: [f32; 4]) -> Self {
        Self::trbl(t, r, b, l)
    }
}

/// Selective container border edge mask (ADR-0180).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct BorderEdges(pub u32);

impl BorderEdges {
    pub const NONE: Self = Self(0);
    pub const TOP: Self = Self(sys::optics_ui_edge::OPTICS_UI_EDGE_TOP as u32);
    pub const RIGHT: Self = Self(sys::optics_ui_edge::OPTICS_UI_EDGE_RIGHT as u32);
    pub const BOTTOM: Self = Self(sys::optics_ui_edge::OPTICS_UI_EDGE_BOTTOM as u32);
    pub const LEFT: Self = Self(sys::optics_ui_edge::OPTICS_UI_EDGE_LEFT as u32);
    pub const ALL: Self = Self(sys::optics_ui_edge::OPTICS_UI_EDGE_ALL as u32);

    #[inline]
    pub const fn union(self, other: Self) -> Self {
        Self(self.0 | other.0)
    }
}

impl std::ops::BitOr for BorderEdges {
    type Output = Self;
    #[inline]
    fn bitor(self, rhs: Self) -> Self {
        Self(self.0 | rhs.0)
    }
}

/// Soft elevation drop shadow for containers and overlays (ADR-0180).
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Shadow {
    pub offset_x: f32,
    pub offset_y: f32,
    pub blur: f32,
    pub spread: f32,
    pub color: Color,
}

impl Shadow {
    pub const NONE: Self = Self {
        offset_x: 0.0,
        offset_y: 0.0,
        blur: 0.0,
        spread: 0.0,
        color: Color::TRANSPARENT,
    };

    #[inline]
    pub fn new(offset_x: f32, offset_y: f32, blur: f32, spread: f32, color: Color) -> Self {
        Self {
            offset_x,
            offset_y,
            blur,
            spread,
            color,
        }
    }

    pub(crate) fn from_raw(raw: sys::optics_ui_shadow) -> Self {
        Self {
            offset_x: raw.offset_x,
            offset_y: raw.offset_y,
            blur: raw.blur,
            spread: raw.spread,
            color: Color::from_raw(raw.color),
        }
    }

    pub(crate) fn to_raw(self) -> sys::optics_ui_shadow {
        let fin = |v: f32| if v.is_finite() { v } else { 0.0 };
        sys::optics_ui_shadow {
            offset_x: fin(self.offset_x),
            offset_y: fin(self.offset_y),
            blur: fin(self.blur).max(0.0),
            spread: fin(self.spread),
            color: self.color.raw(),
        }
    }
}

/// Single-line text overflow policy for labels and selectables (ADR-0180).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum TextOverflow {
    #[default]
    Clip,
    Ellipsis,
}

impl TextOverflow {
    /// Read the policy a [`WidgetContent`] carries (e.g. to forward it from a
    /// custom skin through [`crate::SkinTextOpts::overflow`]).
    pub fn from_raw(raw: sys::optics_ui_text_overflow) -> Self {
        match raw {
            sys::optics_ui_text_overflow::OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS => {
                TextOverflow::Ellipsis
            }
            _ => TextOverflow::Clip,
        }
    }

    pub(crate) fn raw(self) -> sys::optics_ui_text_overflow {
        match self {
            TextOverflow::Clip => sys::optics_ui_text_overflow::OPTICS_UI_TEXT_OVERFLOW_CLIP,
            TextOverflow::Ellipsis => {
                sys::optics_ui_text_overflow::OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS
            }
        }
    }
}

/// General layout configuration for containers: the Rust mirror of
/// `optics_ui_layout_opts` together with its `optics_ui_box`, flattened.
///
/// Every C field is mirrored except the two borrowed strings (`box.id`,
/// `box.tooltip`), which builders pass alongside. The conversion to C is an
/// exhaustive struct literal, so a field added to either C struct fails the
/// Rust build instead of being dropped silently (ADR-0203).
#[derive(Debug, Clone, Copy)]
pub struct LayoutOpts {
    // ---- optics_ui_box: geometry, constraints, item overrides, style ----
    pub flex: f32,
    pub width: f32,
    pub height: f32,
    pub min_width: f32,
    pub max_width: f32,
    pub min_height: f32,
    pub max_height: f32,
    pub col_span: i32,
    pub row_span: i32,
    pub grid_col: i32,
    pub grid_row: i32,
    /// This container's own main-axis placement inside its parent
    /// (`None` = the parent's `align`).
    pub self_align: Option<Align>,
    /// This container's own cross-axis placement inside its parent
    /// (`None` = the parent's `cross`).
    pub self_cross: Option<Align>,
    pub disabled: bool,
    pub error: bool,
    /// Per-call style atoms (hover / pressed backgrounds, outline, …).
    pub style: Style,
    // ---- optics_ui_layout_opts: the container itself ----
    pub gap: f32,
    pub padding: Insets,
    /// Main-axis distribution of the children (`Start` packs them first).
    pub align: Align,
    /// Cross-axis alignment of the children (`Stretch` fills).
    pub cross: Align,
    pub bg: Color,
    /// Per-corner radii in clockwise order (`tl, tr, br, bl`). Zero means sharp corners.
    pub corner_radii: optics_gfx::CornerRadii,
    /// Corner curvature blend: `0.0` = circular arc (default), `1.0` = G2 squircle.
    pub corner_curvature: f32,
    pub border: Color,
    pub border_width: f32,
    pub border_edges: BorderEdges,
    pub shadow: Shadow,
    pub wrap: bool,
    pub row_gap: f32,
}

impl Default for LayoutOpts {
    /// Children pack from the start and stretch across the cross axis.
    fn default() -> Self {
        Self {
            flex: 0.0,
            width: 0.0,
            height: 0.0,
            min_width: 0.0,
            max_width: 0.0,
            min_height: 0.0,
            max_height: 0.0,
            col_span: 0,
            row_span: 0,
            grid_col: 0,
            grid_row: 0,
            self_align: None,
            self_cross: None,
            disabled: false,
            error: false,
            style: Style::default(),
            gap: 0.0,
            padding: Insets::ZERO,
            align: Align::Start,
            cross: Align::Stretch,
            bg: Color::TRANSPARENT,
            corner_radii: optics_gfx::CornerRadii::default(),
            corner_curvature: 0.0,
            border: Color::TRANSPARENT,
            border_width: 0.0,
            border_edges: BorderEdges::NONE,
            shadow: Shadow::NONE,
            wrap: false,
            row_gap: 0.0,
        }
    }
}

fn finite_pos(v: f32) -> f32 {
    if v.is_finite() && v > 0.0 { v } else { 0.0 }
}

/// An item override: `START` is the C "inherit" sentinel, so `Start` cannot
/// be requested explicitly as an override and maps to inherit as well.
fn align_override(a: Option<Align>) -> sys::optics_ui_align {
    a.map_or(sys::optics_ui_align::OPTICS_UI_START, Align::raw)
}

impl LayoutOpts {
    pub fn new() -> Self {
        Self::default()
    }

    /// The `optics_ui_box` part; `id` and `tooltip` are left null for the
    /// builder to fill.
    pub(crate) fn box_raw(&self) -> sys::optics_ui_box {
        sys::optics_ui_box {
            id: std::ptr::null(),
            flex: finite_pos(self.flex),
            width: finite_pos(self.width),
            height: finite_pos(self.height),
            min_width: finite_pos(self.min_width),
            min_height: finite_pos(self.min_height),
            max_width: finite_pos(self.max_width),
            max_height: finite_pos(self.max_height),
            col_span: self.col_span.max(0),
            row_span: self.row_span.max(0),
            grid_col: self.grid_col.max(0),
            grid_row: self.grid_row.max(0),
            align: align_override(self.self_align),
            cross: align_override(self.self_cross),
            disabled: self.disabled,
            error: self.error,
            tooltip: std::ptr::null(),
            style: self.style.raw(),
        }
    }

    pub(crate) fn to_raw(self) -> sys::optics_ui_layout_opts {
        sys::optics_ui_layout_opts {
            box_: self.box_raw(),
            gap: finite_pos(self.gap),
            padding: self.padding.to_raw(),
            align: self.align.raw(),
            cross: self.cross.raw(),
            bg: self.bg.raw(),
            corner_radii: raw_corner_radii(self.corner_radii),
            corner_curvature: clamp_curvature(self.corner_curvature),
            border: self.border.raw(),
            border_width: finite_pos(self.border_width),
            border_edges: self.border_edges.0,
            shadow: self.shadow.to_raw(),
            wrap: self.wrap,
            row_gap: finite_pos(self.row_gap),
        }
    }
}

/// Placement options for absolute overlays: the Rust mirror of
/// `optics_ui_place_opts`. The placed container's geometry and style live in
/// `layout` like any container's; its id is passed to [`crate::Frame::place`].
#[derive(Debug, Clone, Copy, Default)]
pub struct PlaceOpts {
    pub layout: LayoutOpts,
    pub band: Band,
    pub mode: PlaceMode,
    pub anchor_align: Align,
    pub rect: Rect,
    pub bounds: Rect,
    pub transient: bool,
    pub interactive: bool,
    /// When `true`, skip clamping the solved rect onto the placement area so
    /// off-canvas sheets, curtains, and drawers can translate smoothly across
    /// display edges while remaining clipped by `bounds` / `clip_begin`.
    pub unclamped: bool,
}

impl PlaceOpts {
    /// Transient interactive popup anchored to `rect` (`Band::Popup`,
    /// `PlaceMode::Anchored`, `Align::Start`). Prefer this constructor over
    /// `PlaceOpts { mode: PlaceMode::Anchored, ..Default::default() }` so the
    /// anchor rectangle can never be accidentally omitted.
    #[must_use]
    pub fn anchored(rect: Rect) -> Self {
        Self {
            band: Band::Popup,
            mode: PlaceMode::Anchored,
            anchor_align: Align::Start,
            rect,
            transient: true,
            interactive: true,
            ..Self::default()
        }
    }

    /// Overlay placed at an explicit viewport rectangle (`PlaceMode::Exact`).
    #[must_use]
    pub fn exact(rect: Rect) -> Self {
        Self {
            mode: PlaceMode::Exact,
            rect,
            ..Self::default()
        }
    }

    pub(crate) fn to_raw(self) -> sys::optics_ui_place_opts {
        sys::optics_ui_place_opts {
            layout: self.layout.to_raw(),
            band: self.band.raw(),
            mode: self.mode.raw(),
            anchor_align: self.anchor_align.raw(),
            rect: self.rect.to_raw(),
            bounds: self.bounds.to_raw(),
            transient: self.transient,
            interactive: self.interactive,
            unclamped: self.unclamped,
        }
    }
}

/// Orthogonal options for [`crate::Frame::label_with`].
#[derive(Debug, Clone, Copy, Default)]
pub struct LabelOpts {
    /// Font size in logical px (`0.0` = theme default).
    pub size: f32,
    /// Font weight (`0.0` = regular, `300`..`700` CSS weight tiers).
    pub weight: f32,
    /// Enable word wrapping within `max_width`.
    pub wrap: bool,
    /// Maximum wrapped or ellipsized width in logical px (`0.0` = container constraint).
    pub max_width: f32,
    /// Horizontal alignment of wrapped lines.
    pub align: Align,
    /// Single-line overflow policy (`Clip` or `Ellipsis`).
    pub overflow: TextOverflow,
    /// Justify wrapped lines at their UAX#14 break opportunities (ADR-0186).
    pub justify: bool,
}

/// Hover cursor a selectable row asks for.
///
/// [`CursorPolicy::Auto`] follows the interaction seam: any interactive widget
/// under the pointer asks for the hand, so a row is a clickable row. Use
/// [`CursorPolicy::Arrow`] for rows that select data (a file list, a table row)
/// rather than navigate.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum CursorPolicy {
    #[default]
    Auto,
    Arrow,
    Pointer,
}

impl CursorPolicy {
    pub fn raw(self) -> sys::optics_ui_cursor_policy {
        #[allow(clippy::wildcard_imports)]
        use sys::optics_ui_cursor_policy as raw;
        match self {
            CursorPolicy::Auto => raw::OPTICS_UI_CURSOR_POLICY_AUTO,
            CursorPolicy::Arrow => raw::OPTICS_UI_CURSOR_POLICY_ARROW,
            CursorPolicy::Pointer => raw::OPTICS_UI_CURSOR_POLICY_POINTER,
        }
    }
}

/// Orthogonal options for [`crate::Frame::selectable_with`].
#[derive(Debug, Clone, Copy, Default)]
pub struct SelectableOpts {
    pub icon: Option<sys::optics_ui_icon_id>,
    pub icon_size: f32,
    pub cursor: CursorPolicy,
    pub overflow: TextOverflow,
}

/// Orthogonal options for [`crate::Frame::slider_with`].
#[derive(Debug, Clone, Copy, Default)]
pub struct SliderOpts {
    /// Discrete step size (`0.0` = continuous).
    pub step: f32,
    /// Vertical slider orientation when `true`; horizontal when `false`.
    pub vertical: bool,
}

/// Orthogonal options for [`crate::Frame::textedit`].
#[derive(Debug, Clone, Copy, Default)]
pub struct TextEditOpts<'a> {
    /// Optional placeholder hint shown when the buffer is empty.
    pub placeholder: Option<&'a str>,
    /// Multi-line editor when `true`; single-line field when `false`.
    pub multiline: bool,
    /// Visible row count for multi-line editors (`0` = default).
    pub rows: u32,
    /// Mask characters for secret input.
    pub password: bool,
    /// Select the entire buffer when focused.
    pub select_all_on_focus: bool,
    /// Prevent edits while allowing selection and copy.
    pub readonly: bool,
    /// Intercept Tab (`Response::tabbed` set, Tab key consumed).
    pub accept_tab: bool,
    /// Single-line: Return sets `Response::submitted` and consumes Return.
    pub submit_on_enter: bool,
    /// Single-line, unfocused: a value wider than the field shows its end
    /// (e.g. a path's leaf) instead of its start.
    pub rest_at_end: bool,
    /// Leading adornment: a glyph inside the field's own chrome. The field
    /// reserves its box plus `gap` out of the text viewport, so caret,
    /// selection, scroll and IME geometry start after it (ADR-0196).
    pub leading_icon: Option<sys::optics_ui_icon_id>,
    /// Adornment box size; `<= 0.0` uses the resolved icon-size token.
    pub leading_icon_size: f32,
}

/// Fixed-capacity resources a frame can exhaust (`optics_ui_overflow`). When
/// one runs out, the work that did not fit is dropped and its bit is raised.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Overflow(pub u32);

impl Overflow {
    pub const NONE: Self = Self(0);
    /// Per-frame arena: draw commands, strings or text lines were dropped.
    pub const ARENA: Self = Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_ARENA as u32);
    /// The persistent allocator failed: a node or exit snapshot was not retained.
    pub const MEMORY: Self = Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_MEMORY as u32);
    /// Id scopes nested deeper than the id stack.
    pub const ID_STACK: Self = Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_ID_STACK as u32);
    /// Containers nested deeper than the container stack.
    pub const CONTAINER_STACK: Self =
        Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_CONTAINER_STACK as u32);
    /// Style scopes nested deeper than the style stack.
    pub const STYLE_STACK: Self =
        Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_STYLE_STACK as u32);
    /// Clip scopes nested deeper than the clip stack.
    pub const CLIP_STACK: Self =
        Self(sys::optics_ui_overflow::OPTICS_UI_OVERFLOW_CLIP_STACK as u32);

    #[inline]
    pub const fn is_empty(self) -> bool {
        self.0 == 0
    }

    #[inline]
    pub const fn contains(self, other: Self) -> bool {
        self.0 & other.0 == other.0
    }
}

/// Diagnostics and counters for the frame just built (`optics_ui_stats`).
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Stats {
    pub live_nodes: u32,
    pub node_capacity: u32,
    pub damage_rects: u32,
    pub arena_used: usize,
    pub arena_capacity: usize,
    pub style_depth: u32,
    pub open_overlays: u32,
    /// Resources the frame exhausted.
    pub overflow: Overflow,
    /// Sibling id collisions; each dropped the later widget. Two siblings
    /// collide only when they share an explicit id or an interactive
    /// widget's label (ADR-0203).
    pub duplicate_count: u32,
    /// The first collision's id (`Ui::find`-able: the surviving node) and
    /// its parent's id; 0 when there was none.
    pub duplicate_id: u64,
    pub duplicate_parent_id: u64,
    pub generation: u64,
    pub presented_generation: u64,
    pub pending_announcements: u32,
    pub focused_id: u64,
    pub active_id: u64,
    pub text_glyphs: u32,
    pub text_atlas_pages: u32,
    pub text_atlas_uploads: u64,
    pub pending_feedback: u32,
}

impl Stats {
    /// Exhaustive destructuring: a field added to `optics_ui_stats` fails
    /// the build here until it is mirrored.
    pub(crate) fn from_raw(raw: sys::optics_ui_stats) -> Self {
        let sys::optics_ui_stats {
            struct_size: _,
            live_nodes,
            node_capacity,
            damage_rects,
            arena_used,
            arena_capacity,
            style_depth,
            open_overlays,
            overflow,
            duplicate_count,
            duplicate_id,
            duplicate_parent_id,
            generation,
            presented_generation,
            pending_announcements,
            focused_id,
            active_id,
            text_glyphs,
            text_atlas_pages,
            text_atlas_uploads,
            pending_feedback,
        } = raw;
        Self {
            live_nodes,
            node_capacity,
            damage_rects,
            arena_used,
            arena_capacity,
            style_depth,
            open_overlays,
            overflow: Overflow(overflow),
            duplicate_count,
            duplicate_id,
            duplicate_parent_id,
            generation,
            presented_generation,
            pending_announcements,
            focused_id,
            active_id,
            text_glyphs,
            text_atlas_pages,
            text_atlas_uploads,
            pending_feedback,
        }
    }
}
