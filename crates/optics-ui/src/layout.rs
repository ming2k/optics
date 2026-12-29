use crate::{Align, Color, Rect, Style, sys};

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

#[inline]
pub(crate) fn finite_pos(v: f32) -> f32 {
    if v.is_finite() && v > 0.0 { v } else { 0.0 }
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
    /// Read the policy a [`crate::WidgetContent`] carries (e.g. to forward it from a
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

    /// Hit-transparent tooltip anchored to `rect` (`Band::Tooltip`,
    /// `PlaceMode::Tooltip`, `Align::Center`), flipping above on bottom
    /// overflow and clamping inside the viewport margin. Set `.interactive = true`
    /// to opt a rich hover-card into pointer hit-testing.
    #[must_use]
    pub fn tooltip(rect: Rect) -> Self {
        Self {
            band: Band::Tooltip,
            mode: PlaceMode::Tooltip,
            anchor_align: Align::Center,
            rect,
            transient: false,
            interactive: false,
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
