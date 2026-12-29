use super::finite_pos;
use crate::layout::{clamp_curvature, raw_corner_radii};
use crate::{BorderEdges, Color, CornerRadii, CursorHint, Frame, Insets, Response, cstr, sys};

/// Fluent builder for `optics_ui_viewport` (ADR-0181).
///
/// The display list is only borrowed for the [`ViewportBuilder::show`] call:
/// ui takes its own reference for as long as the frame's commands live, so the
/// list may be dropped as soon as `show` returns. Content is clipped to the
/// viewport rect.
pub struct ViewportBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    id: &'a str,
    list: Option<&'a optics_gfx::DisplayList>,
    revision: u64,
    box_: sys::optics_ui_box,
    bg: Color,
    corner_radii: CornerRadii,
    corner_curvature: f32,
    border: Color,
    border_width: f32,
    border_edges: BorderEdges,
    cursor: CursorHint,
    focusable: bool,
}

impl<'a, 'frame> ViewportBuilder<'a, 'frame> {
    pub(crate) fn new(
        frame: &'a mut Frame<'frame>,
        id: &'a str,
        list: Option<&'a optics_gfx::DisplayList>,
        revision: u64,
    ) -> Self {
        Self {
            frame,
            id,
            list,
            revision,
            box_: sys::optics_ui_box::default(),
            bg: Color::TRANSPARENT,
            corner_radii: CornerRadii::ZERO,
            corner_curvature: 0.0,
            border: Color::TRANSPARENT,
            border_width: 0.0,
            border_edges: BorderEdges::NONE,
            cursor: CursorHint::Default,
            focusable: false,
        }
    }

    #[inline]
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn size(mut self, w: f32, h: f32) -> Self {
        self.box_.width = finite_pos(w);
        self.box_.height = finite_pos(h);
        self
    }

    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.box_.width = finite_pos(w);
        self
    }

    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.box_.height = finite_pos(h);
        self
    }

    #[inline]
    pub fn min_size(mut self, w: f32, h: f32) -> Self {
        self.box_.min_width = finite_pos(w);
        self.box_.min_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.bg = color;
        self
    }

    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.corner_radii = radii.into();
        self
    }

    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.corner_curvature = curvature;
        self
    }

    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.border = color;
        self
    }

    #[inline]
    pub fn border_width(mut self, w: f32) -> Self {
        self.border_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn border_edges(mut self, edges: BorderEdges) -> Self {
        self.border_edges = edges;
        self
    }

    #[inline]
    pub fn cursor(mut self, cursor: CursorHint) -> Self {
        self.cursor = cursor;
        self
    }

    #[inline]
    pub fn focusable(mut self) -> Self {
        self.focusable = true;
        self
    }

    pub fn show(mut self) -> Response {
        let c_id = cstr(self.id);
        self.box_.id = c_id.as_ptr();
        let opts = sys::optics_ui_viewport_opts {
            box_: self.box_,
            list: self.list.map_or(std::ptr::null(), |dl| dl.as_raw().cast()),
            revision: self.revision,
            bg: self.bg.raw(),
            corner_radii: raw_corner_radii(self.corner_radii),
            corner_curvature: clamp_curvature(self.corner_curvature),
            border: self.border.raw(),
            border_width: self.border_width,
            border_edges: self.border_edges.0,
            cursor: self.cursor.raw(),
            focusable: self.focusable,
        };
        Response::from_raw(unsafe { sys::optics_ui_viewport(self.frame.as_raw(), &opts) })
    }
}

/// Which edge a scroll area holds while its content changes size
/// (`optics_ui_scroll_anchor`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ScrollAnchor {
    /// The offset stays put; growth appears below the fold.
    #[default]
    Start,
    /// While resting at the end the view follows it as content grows (chat
    /// transcripts, logs). Scrolling away detaches; scrolling back to the
    /// end re-attaches. A new area starts at the end.
    End,
}

/// Fluent builder for `optics_ui_scroll_begin/end`.
pub struct ScrollBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    id: &'a str,
    box_: sys::optics_ui_box,
    padding: Insets,
    autohide: bool,
    anchor: ScrollAnchor,
}

impl<'a, 'frame> ScrollBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, id: &'a str) -> Self {
        Self {
            frame,
            id,
            box_: sys::optics_ui_box::default(),
            padding: Insets::ZERO,
            autohide: false,
            anchor: ScrollAnchor::Start,
        }
    }

    #[inline]
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.box_.width = finite_pos(w);
        self
    }

    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.box_.height = finite_pos(h);
        self
    }

    #[inline]
    pub fn padding(mut self, p: f32) -> Self {
        self.padding = Insets::all(p);
        self
    }

    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.padding = Insets::xy(h, v);
        self
    }

    #[inline]
    pub fn padding_insets(mut self, insets: Insets) -> Self {
        self.padding = insets;
        self
    }

    #[inline]
    pub fn autohide(mut self, enabled: bool) -> Self {
        self.autohide = enabled;
        self
    }

    /// Keep the view on an edge as content changes size; see [`ScrollAnchor`].
    #[inline]
    pub fn anchor(mut self, anchor: ScrollAnchor) -> Self {
        self.anchor = anchor;
        self
    }

    pub fn show<R>(mut self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let c_id = cstr(self.id);
        self.box_.id = c_id.as_ptr();
        let opts = sys::optics_ui_scroll_opts {
            box_: self.box_,
            padding: self.padding.to_raw(),
            autohide: self.autohide,
            anchor: match self.anchor {
                ScrollAnchor::Start => sys::optics_ui_scroll_anchor::OPTICS_UI_SCROLL_ANCHOR_START,
                ScrollAnchor::End => sys::optics_ui_scroll_anchor::OPTICS_UI_SCROLL_ANCHOR_END,
            },
        };
        let ui = self.frame.as_raw();
        unsafe { sys::optics_ui_scroll_begin(ui, &opts) };
        struct ScrollGuard(*mut sys::optics_ui);
        impl Drop for ScrollGuard {
            fn drop(&mut self) {
                unsafe { sys::optics_ui_scroll_end(self.0) };
            }
        }
        let _guard = ScrollGuard(ui);
        body(self.frame)
    }
}
