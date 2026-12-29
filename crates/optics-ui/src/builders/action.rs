use super::{fill_box, finite_pos};
use crate::{ButtonVariant, CursorPolicy, Frame, Response, Style, TextOverflow, cstr, sys};

/// Fluent builder for `optics_ui_button`.
pub struct ButtonBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    label: Option<&'a str>,
    id: Option<&'a str>,
    tooltip: Option<&'a str>,
    style: Option<Style>,
    box_: sys::optics_ui_box,
    icon: sys::optics_ui_icon_id,
    image: Option<&'a optics_gfx::Image>,
    variant: ButtonVariant,
    active: bool,
    skip_tab: bool,
    overflow: TextOverflow,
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
            image: None,
            variant: ButtonVariant::Default,
            active: false,
            skip_tab: false,
            overflow: TextOverflow::Clip,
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
            image: None,
            variant: ButtonVariant::Subtle,
            active: false,
            skip_tab: false,
            overflow: TextOverflow::Clip,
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

    /// Optional raster image drawn inside the button (takes precedence over `icon`).
    #[inline]
    pub fn image(mut self, image: &'a optics_gfx::Image) -> Self {
        self.image = Some(image);
        self
    }

    /// Keep the button clickable while excluding it from keyboard Tab order
    /// (e.g. inline field accessories such as a password reveal or clear button).
    #[inline]
    pub fn skip_tab(mut self, skip: bool) -> Self {
        self.skip_tab = skip;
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
    pub fn min_width(mut self, w: f32) -> Self {
        self.box_.min_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.box_.max_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn min_height(mut self, h: f32) -> Self {
        self.box_.min_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn max_height(mut self, h: f32) -> Self {
        self.box_.max_height = finite_pos(h);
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

    #[inline]
    pub fn ellipsis(mut self) -> Self {
        self.overflow = TextOverflow::Ellipsis;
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
            image: self
                .image
                .map_or(std::ptr::null_mut(), optics_gfx::Image::as_raw),
            variant: self.variant.raw(),
            active: self.active,
            mouse_button: 0,
            skip_tab: self.skip_tab,
            overflow: self.overflow.raw(),
        };
        Response::from_raw(unsafe { sys::optics_ui_button(self.frame.as_raw(), &opts) })
    }
}

/// Fluent builder for `optics_ui_selectable`.
pub struct SelectableBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    label: &'a str,
    id: Option<&'a str>,
    tooltip: Option<&'a str>,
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
            tooltip: None,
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
    pub fn tooltip(mut self, tip: &'a str) -> Self {
        self.tooltip = Some(tip);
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
    pub fn min_width(mut self, w: f32) -> Self {
        self.box_.min_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.box_.max_width = finite_pos(w);
        self
    }

    #[inline]
    pub fn min_height(mut self, h: f32) -> Self {
        self.box_.min_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn max_height(mut self, h: f32) -> Self {
        self.box_.max_height = finite_pos(h);
        self
    }

    #[inline]
    pub fn flex(mut self, grow: f32) -> Self {
        self.box_.flex = finite_pos(grow);
        self
    }

    /// Force the hand cursor even if the context uses the arrow for controls.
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
        self.style = Some(self.style.map_or(style, |base| base.merge(style)));
        self
    }

    pub fn show(mut self) -> Response {
        let c_label = cstr(self.label);
        let c_id = self.id.map(cstr);
        let c_tip = self.tooltip.map(cstr);
        fill_box(&mut self.box_, &c_id, &c_tip, self.style);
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
