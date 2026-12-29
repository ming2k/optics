//! Small value types shared across the safe surface: geometry, colour, the
//! interaction response, and placement options.

use crate::{TextOverflow, sys};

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

/// Widget-kind tags for skin replacement ([`crate::default_skin`],
/// ADR-0059). Re-exported from the raw bindings.
pub use sys::optics_ui_widget_kind as WidgetKind;

/// One borrowed composition interval emitted to a text field skin.
pub use sys::optics_ui_preedit_mark as PreeditMark;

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
    Busy = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_BUSY as u32,
    Crosshair = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_CROSSHAIR as u32,
    NotAllowed = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_NOT_ALLOWED as u32,
    ResizeNwse = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NWSE as u32,
    ResizeNesw = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NESW as u32,
    Move = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_MOVE as u32,
    Copy = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_COPY as u32,
    ZoomIn = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_IN as u32,
    ZoomOut = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_OUT as u32,
    Hidden = sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_HIDDEN as u32,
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
            Self::Busy => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_BUSY,
            Self::Crosshair => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_CROSSHAIR,
            Self::NotAllowed => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_NOT_ALLOWED,
            Self::ResizeNwse => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NWSE,
            Self::ResizeNesw => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NESW,
            Self::Move => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_MOVE,
            Self::Copy => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_COPY,
            Self::ZoomIn => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_IN,
            Self::ZoomOut => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_OUT,
            Self::Hidden => sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_HIDDEN,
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
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_BUSY => Self::Busy,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_CROSSHAIR => Self::Crosshair,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_NOT_ALLOWED => Self::NotAllowed,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NWSE => Self::ResizeNwse,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_RESIZE_NESW => Self::ResizeNesw,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_MOVE => Self::Move,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_COPY => Self::Copy,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_IN => Self::ZoomIn,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_ZOOM_OUT => Self::ZoomOut,
            sys::optics_ui_cursor_hint::OPTICS_UI_CURSOR_HIDDEN => Self::Hidden,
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
    /// Extra inter-line leading in logical px (scaled with text scale; `<= 0.0`
    /// keeps the engine default).
    pub line_gap: f32,
}

/// Default hover cursor for controls and optional override for a selectable row.
///
/// [`CursorPolicy::Auto`] uses the context policy on a row and the hand at
/// context level. See [`crate::Frame::set_control_cursor_policy`].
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
    /// Single-line secret input with masked text and protected editing.
    pub password: bool,
    /// Show the password for this frame while retaining its protections.
    pub reveal_password: bool,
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
    /// Extra right inset for a single-line field accessory, in logical pixels.
    pub trailing_inset: f32,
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
