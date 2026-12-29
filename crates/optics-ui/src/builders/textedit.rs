use super::{fill_box, finite_pos};
use crate::{Frame, Response, Style, TextBuf, cstr, sys};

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
    reveal_password: bool,
    select_all_on_focus: bool,
    readonly: bool,
    accept_tab: bool,
    submit_on_enter: bool,
    rest_at_end: bool,
    leading_icon: sys::optics_ui_icon_id,
    leading_icon_size: f32,
    trailing_inset: f32,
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
            reveal_password: false,
            select_all_on_focus: false,
            readonly: false,
            accept_tab: false,
            submit_on_enter: false,
            rest_at_end: false,
            leading_icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            leading_icon_size: 0.0,
            trailing_inset: 0.0,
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

    /// Reserve additional logical pixels inside the right edge of a single-line
    /// field. The text and caret stay clear of an overlaid accessory.
    #[inline]
    pub fn trailing_inset(mut self, px: f32) -> Self {
        self.trailing_inset = finite_pos(px);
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

    /// Show a password for this frame without enabling clipboard export,
    /// edit history, accessibility values or IME surrounding text.
    /// Ignored unless [`Self::password`] is enabled.
    #[inline]
    pub fn reveal_password(mut self, reveal: bool) -> Self {
        self.reveal_password = reveal;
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
        self.style = Some(self.style.map_or(style, |base| base.merge(style)));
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
            reveal_password: self.reveal_password,
            select_all_on_focus: self.select_all_on_focus,
            readonly: self.readonly,
            accept_tab: self.accept_tab,
            submit_on_enter: self.submit_on_enter,
            rest_at_end: self.rest_at_end,
            leading_icon: self.leading_icon,
            leading_icon_size: self.leading_icon_size,
            trailing_inset: self.trailing_inset,
        };
        Response::from_raw(unsafe { sys::optics_ui_textedit(self.frame.as_raw(), &opts) })
    }
}
