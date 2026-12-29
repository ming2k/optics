use crate::{
    Align, ButtonBuilder, ButtonVariant, Color, CornerRadii, Frame, IconId, ImageBuilder, Insets,
    LabelBuilder, LabelOpts, LayoutOpts, PlaceOpts, Response, ScrollBuilder, SelectableBuilder,
    SelectableOpts, SliderOpts, Style, TextSpan, VectorIcon, ViewportBuilder, cstr, patterns, sys,
};

impl<'frame> Frame<'frame> {
    /// Fluent builder for a self-contained scrollable viewport container.
    #[inline]
    pub fn scroll_area<'a>(&'a mut self, id: &'a str) -> ScrollBuilder<'a, 'frame> {
        ScrollBuilder::new(self, id)
    }

    /// Fluent builder for an embedded immutable [`optics_gfx::DisplayList`]
    /// viewport (ADR-0181).
    #[inline]
    pub fn viewport<'a>(
        &'a mut self,
        id: &'a str,
        list: Option<&'a optics_gfx::DisplayList>,
        revision: u64,
    ) -> ViewportBuilder<'a, 'frame> {
        ViewportBuilder::new(self, id, list, revision)
    }

    /// Fluent builder for a self-contained text label (zero push/pop boilerplate).
    #[inline]
    pub fn text<'a>(&'a mut self, text: &'a str) -> LabelBuilder<'a, 'frame> {
        LabelBuilder::new(self, text)
    }

    /// Register a vector icon on this frame's context — the same registry as
    /// [`crate::Ui::register_icon`], valid during a frame. Register once (e.g. on the
    /// first frame) and keep the [`IconId`]; registration allocates.
    pub fn register_icon(&mut self, icon: &VectorIcon) -> Option<IconId> {
        icon.register(self.ui)
    }

    /// Fluent builder for a label made of styled spans (ADR-0204): bold,
    /// italic, monospace code chips, colours and sizes within one paragraph
    /// that wraps, aligns and ellipsizes like any label.
    ///
    /// ```rust
    /// # use optics_ui::{Frame, TextSpan};
    /// # fn example(f: &mut Frame<'_>) {
    /// f.rich_text(&[TextSpan::new("Run "), TextSpan::new("cargo test").mono(),
    ///               TextSpan::new(" first").bold()]).wrap(true).show();
    /// # }
    /// ```
    pub fn rich_text<'a>(&'a mut self, spans: &[TextSpan<'_>]) -> LabelBuilder<'a, 'frame> {
        LabelBuilder::rich(self, spans)
    }

    /// The scroll offset of the area `id` in this scope, or `None` when no
    /// such area exists yet.
    pub fn scroll_offset(&self, id: &str) -> Option<(f32, f32)> {
        let c = cstr(id);
        let (mut x, mut y) = (0.0f32, 0.0f32);
        let opts = sys::optics_ui_scroll_offset_opts {
            id: c.as_ptr(),
            out_x: &mut x,
            out_y: &mut y,
        };
        // SAFETY: the frame's ui is live; the out pointers outlive the call.
        unsafe { sys::optics_ui_scroll_offset(self.ui as *const sys::optics_ui, &opts) }
            .then_some((x, y))
    }

    /// Move the scroll area `id` in this scope; the next layout clamps the
    /// offset to its content.
    pub fn scroll_to(&mut self, id: &str, x: f32, y: f32) {
        let c = cstr(id);
        let opts = sys::optics_ui_scroll_to_opts {
            id: c.as_ptr(),
            x,
            y,
        };
        // SAFETY: the frame's ui is live for the frame.
        unsafe { sys::optics_ui_scroll_to(self.ui, &opts) };
    }

    /// Fluent builder for a self-contained action button.
    #[inline]
    pub fn action<'a>(&'a mut self, label: &'a str) -> ButtonBuilder<'a, 'frame> {
        ButtonBuilder::new_label(self, label)
    }

    /// Fluent builder for an icon-only action button with stable id.
    #[inline]
    pub fn icon_action<'a>(
        &'a mut self,
        id: &'a str,
        icon: impl Into<sys::optics_ui_icon_id>,
    ) -> ButtonBuilder<'a, 'frame> {
        ButtonBuilder::new_icon(self, id, icon.into())
    }

    /// Fluent builder for a self-contained selectable list item.
    #[inline]
    pub fn item<'a>(&'a mut self, label: &'a str) -> SelectableBuilder<'a, 'frame> {
        SelectableBuilder::new(self, label)
    }

    /// Draw an icon glyph at `size` logical pixels. Accepts built-in [`crate::Icon`]
    /// or any custom ID returned by [`crate::Ui::register_icon`].
    pub fn icon(&mut self, id: impl Into<sys::optics_ui_icon_id>, size: f32) {
        let opts = sys::optics_ui_icon_opts {
            id: id.into(),
            size,
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_icon(self.ui, &opts);
        }
    }

    /// Fluent safe builder for a raster texture widget (`optics_ui_image`).
    #[inline]
    pub fn picture<'a>(&'a mut self, image: &'a optics_gfx::Image) -> ImageBuilder<'a, 'frame> {
        ImageBuilder::new(self, image)
    }

    /// Draw a borrowed image into the current layout box.
    ///
    /// # Safety
    ///
    /// `image` must be a live `optics_gfx_image` owned by the device backing this
    /// `Ui`, and it must stay alive (and unmodified) for the duration of the
    /// call. A null pointer is accepted by the C layer as "no image", but
    /// passing a dangling or already-released handle is undefined behaviour.
    pub unsafe fn image(&mut self, image: *mut sys::optics_gfx_image, w: f32, h: f32) {
        let opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw a borrowed image into the current layout box, multiplied by `tint`.
    ///
    /// # Safety
    ///
    /// Same contract as [`Self::image`]: `image` must be a live `optics_gfx_image`
    /// owned by this `Ui`'s device, alive and unmodified for the whole call.
    pub unsafe fn image_tinted(
        &mut self,
        image: *mut sys::optics_gfx_image,
        w: f32,
        h: f32,
        tint: Color,
    ) {
        let opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            tint: tint.raw(),
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw a borrowed image clipped to a rounded rectangle of `radius`
    /// logical px (artwork, avatars). A radius of `w.min(h) / 2` draws a
    /// circle or a pill.
    ///
    /// # Safety
    ///
    /// Same contract as [`Self::image`]: `image` must be a live `optics_gfx_image`
    /// owned by this `Ui`'s device, alive and unmodified for the whole call.
    pub unsafe fn image_rounded(
        &mut self,
        image: *mut sys::optics_gfx_image,
        w: f32,
        h: f32,
        radius: f32,
    ) {
        let mut opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            ..Default::default()
        };
        opts.box_.style.corner_radius = radius.max(0.0);
        opts.box_.style.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_CORNER_RADIUS as u32;
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw an icon-only button. Accepts built-in [`crate::Icon`] or any registered
    /// `optics_ui_icon_id`; `active` highlights the selected/toggled state.
    pub fn icon_button(&mut self, id: impl Into<sys::optics_ui_icon_id>, active: bool) -> bool {
        let opts = sys::optics_ui_button_opts {
            icon: id.into(),
            active,
            ..Default::default()
        };
        unsafe { sys::optics_ui_button(self.ui, &opts).clicked }
    }

    /// Draw an icon-only button with an explicit variant and optional hover tooltip.
    pub fn icon_button_with(
        &mut self,
        id: impl Into<sys::optics_ui_icon_id>,
        active: bool,
        variant: ButtonVariant,
        tooltip: Option<&str>,
    ) -> bool {
        let c_tip = tooltip.map(cstr);
        let opts = sys::optics_ui_button_opts {
            box_: sys::optics_ui_box {
                tooltip: c_tip.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
                ..Default::default()
            },
            icon: id.into(),
            variant: variant.raw(),
            active,
            ..Default::default()
        };
        unsafe { sys::optics_ui_button(self.ui, &opts).clicked }
    }

    pub fn button(&mut self, label: &str) -> bool {
        self.button_with_variant(label, ButtonVariant::Default)
    }

    /// Renders a button and returns its full [`Response`] (including its
    /// resolved screen-space `rect` for anchoring popups and tooltips).
    pub fn button_response(&mut self, label: &str) -> Response {
        self.button_with_variant_response(label, ButtonVariant::Default)
    }

    pub fn button_with_variant(&mut self, label: &str, variant: ButtonVariant) -> bool {
        self.button_with_variant_response(label, variant).clicked
    }

    /// Renders a styled button and returns its full [`Response`].
    pub fn button_with_variant_response(
        &mut self,
        label: &str,
        variant: ButtonVariant,
    ) -> Response {
        let c = cstr(label);
        let opts = sys::optics_ui_button_opts {
            label: c.as_ptr(),
            variant: variant.raw(),
            ..Default::default()
        };
        Response::from_raw(unsafe { sys::optics_ui_button(self.ui, &opts) })
    }

    /// Status pill (ADR-0188 components): a styled label, still ROLE_LABEL.
    pub fn badge(&mut self, text: &str, tone: u32, quiet: bool) {
        let c = cstr(text);
        let opts = sys::optics_ui_badge_opts {
            box_: sys::optics_ui_box::default(),
            text: c.as_ptr(),
            tone,
            size: 0.0,
            quiet,
        };
        unsafe { sys::optics_ui_badge(self.ui, &opts) };
    }

    /// Determinate progress bar (ADR-0188 components). `value` is clamped to
    /// [0, 1]; the node is announced as ROLE_PROGRESS with its percentage.
    pub fn progress(&mut self, value: f32, width: f32, height: f32) {
        let opts = sys::optics_ui_progress_opts {
            box_: sys::optics_ui_box {
                width,
                height,
                ..Default::default()
            },
            value,
            label: std::ptr::null(),
            value_text: std::ptr::null(),
            thickness: 0.0,
            indeterminate: false,
        };
        unsafe { sys::optics_ui_progress(self.ui, &opts) };
    }

    pub fn checkbox(&mut self, label: &str, value: &mut bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: value as *mut bool,
            ..Default::default()
        };
        unsafe { sys::optics_ui_checkbox(self.ui, &opts).changed }
    }

    pub fn switch(&mut self, label: &str, value: &mut bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: value as *mut bool,
            appearance: sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_SWITCH,
            ..Default::default()
        };
        unsafe { sys::optics_ui_checkbox(self.ui, &opts).changed }
    }

    pub fn radio(&mut self, label: &str, value: &mut i32, option: i32) -> bool {
        let c = cstr(label);
        let mut is_on = *value == option;
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: &mut is_on as *mut bool,
            appearance: sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_RADIO,
            ..Default::default()
        };
        let r = unsafe { sys::optics_ui_checkbox(self.ui, &opts) };
        if r.changed && is_on {
            *value = option;
            true
        } else {
            false
        }
    }

    pub fn slider(&mut self, label: &str, value: &mut f32, min: f32, max: f32) -> bool {
        self.slider_with(label, value, min, max, &SliderOpts::default())
    }

    pub fn slider_with(
        &mut self,
        label: &str,
        value: &mut f32,
        min: f32,
        max: f32,
        opts: &SliderOpts,
    ) -> bool {
        let c = cstr(label);
        let raw = sys::optics_ui_slider_opts {
            label: c.as_ptr(),
            value: value as *mut f32,
            min,
            max,
            step: if opts.step.is_finite() && opts.step > 0.0 {
                opts.step
            } else {
                0.0
            },
            axis: if opts.vertical {
                sys::optics_ui_axis::OPTICS_UI_COLUMN
            } else {
                sys::optics_ui_axis::OPTICS_UI_ROW
            },
            ..Default::default()
        };
        unsafe { sys::optics_ui_slider(self.ui, &raw).changed }
    }

    pub fn dropdown(&mut self, label: &str, selected: &mut i32, items: &[&str]) -> bool {
        let mut changed = false;
        let menu_id = format!("{}_dropdown_menu", label);
        let curr_label = if *selected >= 0 && (*selected as usize) < items.len() {
            items[*selected as usize]
        } else {
            label
        };
        let trigger = self.action(curr_label).id(label).show();
        if trigger.clicked {
            self.place_toggle(&menu_id);
        }
        if !self.place_is_open(&menu_id) {
            return false;
        }
        let theme = self.theme();
        let popup_r = if theme.corner_radius() > 0.0 {
            theme.corner_radius() + 2.0
        } else {
            6.0
        };
        let mut opts = PlaceOpts::anchored(trigger.rect);
        opts.layout = LayoutOpts {
            min_width: trigger.rect.w,
            bg: theme.surface_elevated(),
            border: theme.border(),
            border_width: theme.border_width(),
            corner_radii: CornerRadii::uniform(popup_r),
            shadow: theme.overlay_shadow(),
            padding: Insets::all(4.0),
            gap: 2.0,
            ..Default::default()
        };
        self.place(&menu_id, &opts, |frame| {
            for (i, &item) in items.iter().enumerate() {
                if frame.selectable(item, *selected == i as i32) {
                    *selected = i as i32;
                    changed = true;
                    frame.place_close(&menu_id);
                }
            }
        });
        changed
    }

    pub fn setting_switch(
        &mut self,
        id: &str,
        label: &str,
        description: &str,
        value: &mut bool,
        disabled: bool,
    ) -> Response {
        let (resp, _) = self.row().id(id).cross(Align::Center).show(|frame| {
            frame.column().flex(1.0).show(|frame| {
                frame.label(label);
                if !description.is_empty() {
                    let muted_color = frame.theme().fg().with_alpha(160);
                    frame.push_style(Style::new().with_fg(muted_color));
                    frame.label_with(
                        description,
                        &LabelOpts {
                            size: frame.theme().font_size_sm(),
                            ..Default::default()
                        },
                    );
                    frame.pop_style();
                }
            });
            if !disabled {
                frame.switch(label, value);
            }
        });
        resp
    }

    /// Renders a native segmented control across an array of textual options.
    pub fn segmented(&mut self, id: &str, selected: &mut usize, items: &[&str]) -> bool {
        // Labels-only control: no item array is built, so this path allocates
        // nothing at all.
        patterns::SegmentedControl::new(id).show_labels(self, items, selected)
    }

    /// Renders a settings-row pattern containing a label, description, and segmented control.
    pub fn setting_segmented(
        &mut self,
        id: &str,
        label: &str,
        description: &str,
        selected: &mut usize,
        items: &[&str],
    ) -> bool {
        let mut changed = false;
        self.row().id(id).cross(Align::Center).show(|frame| {
            frame.column().flex(1.0).show(|frame| {
                frame.label(label);
                if !description.is_empty() {
                    let muted_color = frame.theme().fg().with_alpha(160);
                    frame.push_style(Style::new().with_fg(muted_color));
                    frame.label_with(
                        description,
                        &LabelOpts {
                            size: frame.theme().font_size_sm(),
                            ..Default::default()
                        },
                    );
                    frame.pop_style();
                }
            });
            changed = frame.segmented(id, selected, items);
        });
        changed
    }

    pub fn label(&mut self, text: &str) {
        self.label_with(text, &LabelOpts::default());
    }

    pub fn label_with(&mut self, text: &str, opts: &LabelOpts) {
        let c = cstr(text);
        let raw = sys::optics_ui_label_opts {
            box_: sys::optics_ui_box {
                max_width: if opts.max_width.is_finite() && opts.max_width > 0.0 {
                    opts.max_width
                } else {
                    0.0
                },
                ..Default::default()
            },
            text: c.as_ptr(),
            size: if opts.size.is_finite() && opts.size > 0.0 {
                opts.size
            } else {
                0.0
            },
            weight: if opts.weight.is_finite() && opts.weight > 0.0 {
                opts.weight
            } else {
                0.0
            },
            wrap: opts.wrap,
            align: opts.align.raw(),
            overflow: opts.overflow.raw(),
            justify: opts.justify,
            spans: std::ptr::null(),
            span_count: 0,
            line_gap: if opts.line_gap.is_finite() && opts.line_gap > 0.0 {
                opts.line_gap
            } else {
                0.0
            },
            out_hovered_span: std::ptr::null_mut(),
            out_clicked_span: std::ptr::null_mut(),
        };
        unsafe {
            sys::optics_ui_label(self.ui, &raw);
        }
    }

    pub fn heading(&mut self, text: &str, level: i32) {
        let theme = self.theme();
        let size = match level {
            1 => theme.0.font_size_h1,
            2 => theme.0.font_size_h2,
            3 => theme.0.font_size_h3,
            _ => theme.0.font_size_h3,
        };
        self.label_with(
            text,
            &LabelOpts {
                size,
                weight: theme.0.font_weight_bold,
                ..Default::default()
            },
        );
    }

    pub fn selectable(&mut self, label: &str, selected: bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            selected,
            ..Default::default()
        };
        unsafe { sys::optics_ui_selectable(self.ui, &opts).clicked }
    }

    /// Build a selectable row with full orthogonal options (icon, cursor, ellipsis).
    pub fn selectable_with(
        &mut self,
        label: &str,
        selected: bool,
        opts: &SelectableOpts,
    ) -> Response {
        let c = cstr(label);
        let raw = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            selected,
            icon: opts
                .icon
                .unwrap_or(sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE),
            icon_size: if opts.icon_size.is_finite() && opts.icon_size > 0.0 {
                opts.icon_size
            } else {
                0.0
            },
            cursor: opts.cursor.raw(),
            overflow: opts.overflow.raw(),
            ..Default::default()
        };
        let r = unsafe { sys::optics_ui_selectable(self.ui, &raw) };
        Response::from_raw(r)
    }

    pub fn selectable_with_icon(
        &mut self,
        label: &str,
        icon: impl Into<sys::optics_ui_icon_id>,
        selected: bool,
        icon_size: f32,
    ) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            icon: icon.into(),
            selected,
            icon_size,
            ..Default::default()
        };
        unsafe { sys::optics_ui_selectable(self.ui, &opts).clicked }
    }
}
