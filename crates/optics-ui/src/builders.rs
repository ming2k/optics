//! Fluent, self-contained widget builders backed 1:1 by C23 `optics_ui_box`
//! descriptors (ADR-0082, ADR-0181).
//!
//! Every layout hint (`id`, `flex`, `width`, `height`, `style`, `tooltip`,
//! `disabled`) travels directly on the widget's single descriptor rather than
//! through floating `push_id` / `size_next` / `flex` / `push_style` state.

use crate::types::{clamp_curvature, raw_corner_radii};
use crate::{
    Align, BorderEdges, ButtonVariant, CSTR_INLINE, Color, CornerRadii, CursorHint, CursorPolicy,
    FontFamily, Frame, Insets, NulTerminated, Response, Style, TextBuf, TextOverflow, cstr,
};
use optics_ui_sys as sys;

#[inline]
fn finite_pos(v: f32) -> f32 {
    if v.is_finite() && v > 0.0 { v } else { 0.0 }
}

fn fill_box(
    box_: &mut sys::optics_ui_box,
    id: &Option<NulTerminated<CSTR_INLINE>>,
    tooltip: &Option<NulTerminated<CSTR_INLINE>>,
    style: Option<Style>,
) {
    if let Some(c) = id {
        box_.id = c.as_ptr();
    }
    if let Some(c) = tooltip {
        box_.tooltip = c.as_ptr();
    }
    if let Some(st) = style {
        box_.style = st.raw();
    }
}

/// One styled piece of rich text (ADR-0204): its text and how it differs
/// from the label it belongs to. Unset fields inherit the label's style.
#[derive(Debug, Clone, Copy, Default)]
pub struct TextSpan<'a> {
    pub text: &'a str,
    /// Logical px; `0.0` = the label's size.
    pub size: f32,
    /// CSS weight; `0.0` = the label's weight.
    pub weight: f32,
    /// `TRANSPARENT` = the label's foreground.
    pub color: Color,
    /// Fill behind the run's line box (code chips, highlights); `TRANSPARENT` = none.
    pub background: Color,
    /// `None` = the frame's family.
    pub family: Option<FontFamily>,
    pub italic: bool,
    /// Draw a baseline-aligned underline (IME preedit, links, emphasis).
    pub underline: bool,
}

impl<'a> TextSpan<'a> {
    pub fn new(text: &'a str) -> Self {
        Self {
            text,
            ..Self::default()
        }
    }
    pub fn bold(mut self) -> Self {
        self.weight = 700.0;
        self
    }
    pub fn weight(mut self, weight: f32) -> Self {
        self.weight = weight;
        self
    }
    pub fn italic(mut self) -> Self {
        self.italic = true;
        self
    }
    pub fn underline(mut self) -> Self {
        self.underline = true;
        self
    }
    pub fn mono(mut self) -> Self {
        self.family = Some(FontFamily::Mono);
        self
    }
    pub fn family(mut self, family: FontFamily) -> Self {
        self.family = Some(family);
        self
    }
    pub fn size(mut self, px: f32) -> Self {
        self.size = px;
        self
    }
    pub fn color(mut self, color: Color) -> Self {
        self.color = color;
        self
    }
    pub fn background(mut self, color: Color) -> Self {
        self.background = color;
        self
    }
}

/// Fluent builder for `optics_ui_label`: plain text from
/// [`Frame::text`], or styled spans from [`Frame::rich_text`].
pub struct LabelBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    text: std::borrow::Cow<'a, str>,
    spans: Vec<sys::optics_ui_text_span>,
    id: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    size: f32,
    weight: f32,
    family: Option<FontFamily>,
    wrap: bool,
    align: Align,
    overflow: TextOverflow,
    justify: bool,
}

impl<'a, 'frame> LabelBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, text: &'a str) -> Self {
        Self::with_text(frame, std::borrow::Cow::Borrowed(text), Vec::new())
    }

    /// Concatenate `spans` into one text with a span table over it.
    pub(crate) fn rich(frame: &'a mut Frame<'frame>, spans: &[TextSpan<'_>]) -> Self {
        let mut text = String::with_capacity(spans.iter().map(|s| s.text.len()).sum());
        let mut table = Vec::with_capacity(spans.len());
        for span in spans {
            text.push_str(span.text);
            table.push(sys::optics_ui_text_span {
                byte_end: text.len(),
                size: finite_pos(span.size),
                weight: finite_pos(span.weight),
                color: span.color.raw(),
                background: span.background.raw(),
                family: span.family.map_or(
                    sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_DEFAULT,
                    FontFamily::raw,
                ),
                italic: span.italic,
                underline: span.underline,
            });
        }
        Self::with_text(frame, std::borrow::Cow::Owned(text), table)
    }

    fn with_text(
        frame: &'a mut Frame<'frame>,
        text: std::borrow::Cow<'a, str>,
        spans: Vec<sys::optics_ui_text_span>,
    ) -> Self {
        Self {
            frame,
            text,
            spans,
            id: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            size: 0.0,
            weight: 0.0,
            family: None,
            wrap: false,
            align: Align::Start,
            overflow: TextOverflow::Clip,
            justify: false,
        }
    }

    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some(id);
        self
    }

    #[inline]
    pub fn size(mut self, px: f32) -> Self {
        self.size = finite_pos(px);
        self
    }

    #[inline]
    pub fn weight(mut self, w: f32) -> Self {
        self.weight = finite_pos(w);
        self
    }

    /// Select a built-in or custom-registered [`FontFamily`] for this text run (ADR-0208).
    #[inline]
    pub fn family(mut self, family: FontFamily) -> Self {
        self.family = Some(family);
        self
    }

    #[inline]
    pub fn color(mut self, c: Color) -> Self {
        let st = self.style.unwrap_or_default().with_fg(c).with_padding(0.0);
        self.style = Some(st);
        self
    }

    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.style = Some(style);
        self
    }

    #[inline]
    pub fn wrap(mut self, enabled: bool) -> Self {
        self.wrap = enabled;
        self
    }

    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.box_.max_width = finite_pos(w);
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
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.align = align;
        self
    }

    #[inline]
    pub fn ellipsis(mut self) -> Self {
        self.overflow = TextOverflow::Ellipsis;
        self
    }

    /// Justify wrapped lines at their break opportunities (ADR-0186).
    pub fn justify(mut self) -> Self {
        self.justify = true;
        self
    }

    pub fn show(mut self) -> Response {
        let prev_family = self.family.map(|fam| {
            let prev = self.frame.text_family();
            self.frame.set_text_family(fam);
            prev
        });
        let c_text = cstr(&self.text);
        let c_id = self.id.map(cstr);
        fill_box(&mut self.box_, &c_id, &None, self.style);
        let opts = sys::optics_ui_label_opts {
            box_: self.box_,
            text: c_text.as_ptr(),
            size: self.size,
            weight: self.weight,
            wrap: self.wrap,
            align: self.align.raw(),
            overflow: self.overflow.raw(),
            justify: self.justify,
            spans: if self.spans.is_empty() {
                std::ptr::null()
            } else {
                self.spans.as_ptr()
            },
            span_count: u32::try_from(self.spans.len()).unwrap_or(0),
        };
        let resp = Response::from_raw(unsafe { sys::optics_ui_label(self.frame.as_raw(), &opts) });
        if let Some(prev) = prev_family {
            self.frame.set_text_family(prev);
        }
        resp
    }
}

/// Fluent builder for `optics_ui_button`.
pub struct ButtonBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    label: Option<&'a str>,
    id: Option<&'a str>,
    tooltip: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    icon: sys::optics_ui_icon_id,
    variant: ButtonVariant,
    active: bool,
}

impl<'a, 'frame> ButtonBuilder<'a, 'frame> {
    pub(crate) fn new_label(frame: &'a mut Frame<'frame>, label: &'a str) -> Self {
        Self {
            frame,
            label: Some(label),
            id: None,
            tooltip: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            variant: ButtonVariant::Default,
            active: false,
        }
    }

    pub(crate) fn new_icon(
        frame: &'a mut Frame<'frame>,
        id: &'a str,
        icon: sys::optics_ui_icon_id,
    ) -> Self {
        Self {
            frame,
            label: None,
            id: Some(id),
            tooltip: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            icon,
            variant: ButtonVariant::Subtle,
            active: false,
        }
    }

    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some(id);
        self
    }

    #[inline]
    pub fn label(mut self, label: &'a str) -> Self {
        self.label = Some(label);
        self
    }

    #[inline]
    pub fn icon(mut self, icon: impl Into<sys::optics_ui_icon_id>) -> Self {
        self.icon = icon.into();
        self
    }

    #[inline]
    pub fn variant(mut self, variant: ButtonVariant) -> Self {
        self.variant = variant;
        self
    }

    #[inline]
    pub fn primary(mut self) -> Self {
        self.variant = ButtonVariant::Primary;
        self
    }

    #[inline]
    pub fn subtle(mut self) -> Self {
        self.variant = ButtonVariant::Subtle;
        self
    }

    #[inline]
    pub fn link(mut self) -> Self {
        self.variant = ButtonVariant::Link;
        self
    }

    #[inline]
    pub fn active(mut self, active: bool) -> Self {
        self.active = active;
        self
    }

    #[inline]
    pub fn disabled(mut self, disabled: bool) -> Self {
        self.box_.disabled = disabled;
        self
    }

    #[inline]
    pub fn tooltip(mut self, tip: &'a str) -> Self {
        self.tooltip = Some(tip);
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
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.style = Some(style);
        self
    }

    pub fn show(mut self) -> Response {
        let c_label = self.label.map(cstr);
        let c_id = self.id.map(cstr);
        let c_tip = self.tooltip.map(cstr);
        fill_box(&mut self.box_, &c_id, &c_tip, self.style);
        let opts = sys::optics_ui_button_opts {
            box_: self.box_,
            label: c_label.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            icon: self.icon,
            image: std::ptr::null_mut(),
            variant: self.variant.raw(),
            active: self.active,
            mouse_button: 0,
            skip_tab: false,
        };
        Response::from_raw(unsafe { sys::optics_ui_button(self.frame.as_raw(), &opts) })
    }
}

/// Fluent builder for `optics_ui_selectable`.
pub struct SelectableBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    label: &'a str,
    id: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    selected: bool,
    icon: sys::optics_ui_icon_id,
    icon_size: f32,
    cursor: CursorPolicy,
    overflow: TextOverflow,
}

impl<'a, 'frame> SelectableBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, label: &'a str) -> Self {
        Self {
            frame,
            label,
            id: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            selected: false,
            icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            icon_size: 0.0,
            cursor: CursorPolicy::Auto,
            overflow: TextOverflow::Clip,
        }
    }

    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some(id);
        self
    }

    #[inline]
    pub fn selected(mut self, selected: bool) -> Self {
        self.selected = selected;
        self
    }

    #[inline]
    pub fn icon(mut self, icon: impl Into<sys::optics_ui_icon_id>, size: f32) -> Self {
        self.icon = icon.into();
        self.icon_size = finite_pos(size);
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
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    /// Force the hand cursor (the default: `CursorPolicy::Auto` already asks
    /// for it while the row is hovered).
    #[inline]
    pub fn pointer(mut self) -> Self {
        self.cursor = CursorPolicy::Pointer;
        self
    }

    /// Keep the standard desktop arrow: a row that selects data rather than
    /// navigating.
    #[inline]
    pub fn arrow(mut self) -> Self {
        self.cursor = CursorPolicy::Arrow;
        self
    }

    #[inline]
    pub fn cursor(mut self, cursor: CursorPolicy) -> Self {
        self.cursor = cursor;
        self
    }

    #[inline]
    pub fn ellipsis(mut self) -> Self {
        self.overflow = TextOverflow::Ellipsis;
        self
    }

    #[inline]
    pub fn disabled(mut self, disabled: bool) -> Self {
        self.box_.disabled = disabled;
        self
    }

    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.style = Some(style);
        self
    }

    pub fn show(mut self) -> Response {
        let c_label = cstr(self.label);
        let c_id = self.id.map(cstr);
        fill_box(&mut self.box_, &c_id, &None, self.style);
        let opts = sys::optics_ui_selectable_opts {
            box_: self.box_,
            label: c_label.as_ptr(),
            selected: self.selected,
            icon: self.icon,
            icon_size: self.icon_size,
            cursor: self.cursor.raw(),
            overflow: self.overflow.raw(),
        };
        Response::from_raw(unsafe { sys::optics_ui_selectable(self.frame.as_raw(), &opts) })
    }
}

/// Fluent builder for `optics_ui_textedit`.
pub struct TextEditBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    id: &'a str,
    buf: &'a mut TextBuf,
    placeholder: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    multiline: bool,
    rows: u32,
    password: bool,
    select_all_on_focus: bool,
    readonly: bool,
    accept_tab: bool,
    submit_on_enter: bool,
    rest_at_end: bool,
    leading_icon: sys::optics_ui_icon_id,
    leading_icon_size: f32,
}

impl<'a, 'frame> TextEditBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, id: &'a str, buf: &'a mut TextBuf) -> Self {
        Self {
            frame,
            id,
            buf,
            placeholder: None,
            style: None,
            box_: sys::optics_ui_box::default(),
            multiline: false,
            rows: 0,
            password: false,
            select_all_on_focus: false,
            readonly: false,
            accept_tab: false,
            submit_on_enter: false,
            rest_at_end: false,
            leading_icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            leading_icon_size: 0.0,
        }
    }

    /// A glyph inside the field's own chrome, before the text. The field
    /// reserves its box plus `gap` out of the text viewport, so caret,
    /// selection, scroll and IME geometry all start after it; `size <= 0.0`
    /// uses the resolved icon-size token.
    #[inline]
    pub fn leading(mut self, icon: impl Into<sys::optics_ui_icon_id>, size: f32) -> Self {
        self.leading_icon = icon.into();
        self.leading_icon_size = size;
        self
    }

    /// Corner-radius atom. A pill field sets a radius at least half its
    /// height; the skin clamps anything larger to that.
    #[inline]
    pub fn radius(mut self, radius: f32) -> Self {
        let style = self.style.unwrap_or_default().with_corner_radius(radius);
        self.style = Some(style);
        self
    }

    #[inline]
    pub fn placeholder(mut self, text: &'a str) -> Self {
        self.placeholder = Some(text);
        self
    }

    #[inline]
    pub fn multiline(mut self, enabled: bool) -> Self {
        self.multiline = enabled;
        self
    }

    #[inline]
    pub fn rows(mut self, rows: u32) -> Self {
        self.rows = rows;
        self
    }

    #[inline]
    pub fn password(mut self, enabled: bool) -> Self {
        self.password = enabled;
        self
    }

    #[inline]
    pub fn readonly(mut self, enabled: bool) -> Self {
        self.readonly = enabled;
        self
    }

    #[inline]
    pub fn select_all_on_focus(mut self, enabled: bool) -> Self {
        self.select_all_on_focus = enabled;
        self
    }

    #[inline]
    pub fn accept_tab(mut self, enabled: bool) -> Self {
        self.accept_tab = enabled;
        self
    }

    #[inline]
    pub fn submit_on_enter(mut self, enabled: bool) -> Self {
        self.submit_on_enter = enabled;
        self
    }

    /// Single-line, unfocused: show the end of an overflowing value.
    #[inline]
    pub fn rest_at_end(mut self, enabled: bool) -> Self {
        self.rest_at_end = enabled;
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
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.style = Some(style);
        self
    }

    pub fn show(mut self) -> Response {
        let c_id = Some(cstr(self.id));
        let c_ph = self.placeholder.map(cstr);
        fill_box(&mut self.box_, &c_id, &None, self.style);
        let (ptr, cap) = self.buf.raw_parts_mut();
        let opts = sys::optics_ui_textedit_opts {
            box_: self.box_,
            buf: ptr,
            cap,
            placeholder: c_ph.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            multiline: self.multiline,
            rows: self.rows,
            password: self.password,
            select_all_on_focus: self.select_all_on_focus,
            readonly: self.readonly,
            accept_tab: self.accept_tab,
            submit_on_enter: self.submit_on_enter,
            rest_at_end: self.rest_at_end,
            leading_icon: self.leading_icon,
            leading_icon_size: self.leading_icon_size,
        };
        Response::from_raw(unsafe { sys::optics_ui_textedit(self.frame.as_raw(), &opts) })
    }
}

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
        unsafe { sys::optics_ui_scroll_begin(self.frame.as_raw(), &opts) };
        let r = body(self.frame);
        unsafe { sys::optics_ui_scroll_end(self.frame.as_raw()) };
        r
    }
}
