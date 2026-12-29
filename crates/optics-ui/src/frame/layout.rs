use crate::{
    Align, BorderEdges, Color, CornerRadii, Frame, Insets, LayoutOpts, PlaceOpts, Rect, Response,
    Shadow, Style, cstr, layout, sys,
};

impl<'frame> Frame<'frame> {
    // ---- containers -------------------------------------------------------

    /// Start a horizontal flex container (row) with a fluent builder.
    #[inline]
    pub fn row(&mut self) -> FlexBuilder<'_, 'frame> {
        FlexBuilder::new(self, false)
    }

    /// Start a vertical flex container (column) with a fluent builder.
    #[inline]
    pub fn column(&mut self) -> FlexBuilder<'_, 'frame> {
        FlexBuilder::new(self, true)
    }

    /// Start a 2D grid container with a fluent builder (ADR-0104).
    #[inline]
    pub fn grid(&mut self, columns: u32) -> GridBuilder<'_, 'frame> {
        GridBuilder::new(self, columns)
    }

    /// Start a multi-line wrapping flex container (flow/wrap) with a fluent builder (ADR-0105).
    #[inline]
    pub fn wrap(&mut self) -> FlexBuilder<'_, 'frame> {
        let mut b = FlexBuilder::new(self, false);
        b.opts.wrap = true;
        b
    }

    /// Start an in-tree stack (layering) container with a fluent builder (ADR-0105).
    #[inline]
    pub fn stack(&mut self) -> StackBuilder<'_, 'frame> {
        StackBuilder::new(self)
    }

    /// Set the number of columns spanned by the next widget or container.
    #[inline]
    pub fn col_span(&mut self, span: u32) {
        unsafe { sys::optics_ui_col_span(self.ui, span) };
    }

    /// Set the number of rows spanned by the next widget or container.
    #[inline]
    pub fn row_span(&mut self, span: u32) {
        unsafe { sys::optics_ui_row_span(self.ui, span) };
    }

    /// Set explicit 1-based grid position (col, row) for the next widget or container.
    #[inline]
    pub fn grid_at(&mut self, col: i32, row: i32) {
        unsafe { sys::optics_ui_grid_at(self.ui, col, row) };
    }

    /// Center `body` on both axes inside a `width` × `height` box: a
    /// fixed-size row with both [`FlexBuilder::align`] and
    /// [`FlexBuilder::cross`] set to [`Align::Center`].
    pub fn centered<R>(
        &mut self,
        width: f32,
        height: f32,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> R {
        self.row()
            .width(width)
            .height(height)
            .align(Align::Center)
            .items_center()
            .show_flat(body)
    }

    /// Open a flex container configured via a [`FlexBuilder`].
    pub(crate) fn show_flex<R>(
        &mut self,
        is_col: bool,
        opts: &LayoutOpts,
        id: Option<(&str, &str)>,
        tooltip: Option<&str>,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> (Response, R) {
        let c_tip = tooltip.map(cstr);
        if let Some((id_str, label_str)) = id {
            let id = cstr(id_str);
            let label = cstr(label_str);
            let mut layout = opts.to_raw();
            layout.box_.id = id.as_ptr();
            layout.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            let raw_opts = sys::optics_ui_pressable_opts {
                layout,
                label: label.as_ptr(),
                // An interactive column must stay a column: the pressable
                // used to be row-only, which silently re-laid out every
                // `column().id(..)` horizontally.
                axis: if is_col {
                    sys::optics_ui_axis::OPTICS_UI_COLUMN
                } else {
                    sys::optics_ui_axis::OPTICS_UI_ROW
                },
                ..Default::default()
            };
            let response =
                Response::from_raw(unsafe { sys::optics_ui_pressable_begin(self.ui, &raw_opts) });
            struct PressableGuard(*mut sys::optics_ui);
            impl Drop for PressableGuard {
                fn drop(&mut self) {
                    unsafe { sys::optics_ui_pressable_end(self.0) };
                }
            }
            let _guard = PressableGuard(self.ui);
            let result = body(self);
            drop(_guard);
            (response, result)
        } else if is_col {
            let mut raw_opts = opts.to_raw();
            raw_opts.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            unsafe { sys::optics_ui_column_begin(self.ui, &raw_opts) };
            struct CloseGuard(*mut sys::optics_ui);
            impl Drop for CloseGuard {
                fn drop(&mut self) {
                    unsafe { sys::optics_ui_close(self.0) };
                }
            }
            let _guard = CloseGuard(self.ui);
            let r = body(self);
            drop(_guard);
            (Response::default(), r)
        } else {
            let mut raw_opts = opts.to_raw();
            raw_opts.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            unsafe { sys::optics_ui_row_begin(self.ui, &raw_opts) };
            struct CloseGuard(*mut sys::optics_ui);
            impl Drop for CloseGuard {
                fn drop(&mut self) {
                    unsafe { sys::optics_ui_close(self.0) };
                }
            }
            let _guard = CloseGuard(self.ui);
            let r = body(self);
            drop(_guard);
            (Response::default(), r)
        }
    }

    /// A fixed empty gap along the main axis.
    pub fn spacer(&mut self, size: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_spacer(self.ui, size) };
    }

    /// A horizontal rule.
    pub fn separator(&mut self) {
        unsafe {
            sys::optics_ui_separator(self.ui, std::ptr::null());
        }
    }

    /// Fix the next node's size (pass 0 for an axis to keep its intrinsic size).
    pub fn size_next(&mut self, w: f32, h: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_size(self.ui, w, h) };
    }

    /// Give the next node a main-axis grow factor (0 = don't grow). Use it to
    /// fill remaining space (e.g. a flexible spacer, or the main content area
    /// beside a fixed-width sidebar).
    pub fn flex(&mut self, grow: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_flex(self.ui, grow) };
    }

    /// Push a style override for child widgets built within this scope.
    pub fn push_style(&mut self, style: Style) {
        unsafe { sys::optics_ui_push_style(self.ui, style.0) };
    }

    /// Pop the most recent style override pushed with [`Frame::push_style`].
    pub fn pop_style(&mut self) {
        unsafe { sys::optics_ui_pop_style(self.ui) };
    }

    pub fn scroll<R>(&mut self, id: &str, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let c = cstr(id);
        let opts = sys::optics_ui_scroll_opts {
            box_: sys::optics_ui_box {
                id: c.as_ptr(),
                ..Default::default()
            },
            ..Default::default()
        };
        unsafe { sys::optics_ui_scroll_begin(self.ui, &opts) };
        struct ScrollGuard(*mut sys::optics_ui);
        impl Drop for ScrollGuard {
            fn drop(&mut self) {
                unsafe { sys::optics_ui_scroll_end(self.0) };
            }
        }
        let _guard = ScrollGuard(self.ui);
        body(self)
    }

    pub fn place<R>(
        &mut self,
        id: &str,
        opts: &PlaceOpts,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> Option<R> {
        let c = cstr(id);
        let mut raw = opts.to_raw();
        raw.layout.box_.id = c.as_ptr();
        let open = unsafe { sys::optics_ui_place_begin(self.ui, &raw) };
        if open {
            struct PlaceGuard(*mut sys::optics_ui);
            impl Drop for PlaceGuard {
                fn drop(&mut self) {
                    unsafe { sys::optics_ui_place_end(self.0) };
                }
            }
            let _guard = PlaceGuard(self.ui);
            Some(body(self))
        } else {
            None
        }
    }

    pub fn place_open(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_open(self.ui, c.as_ptr()) };
    }

    pub fn place_close(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_close(self.ui, c.as_ptr()) };
    }

    pub fn place_toggle(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_toggle(self.ui, c.as_ptr()) };
    }

    pub fn place_is_open(&self, id: &str) -> bool {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_is_open(self.ui as *const sys::optics_ui, c.as_ptr()) }
    }

    pub fn place_close_all(&mut self) {
        unsafe { sys::optics_ui_place_close_all(self.ui) };
    }

    pub fn node_bounds(&self, id: &str) -> Option<Rect> {
        let c = cstr(id);
        let raw_id = unsafe { sys::optics_ui_current_id(self.ui, c.as_ptr()) };
        if raw_id == 0 {
            return None;
        }
        let node = unsafe { sys::optics_ui_find(self.ui, raw_id) };
        if node.is_null() {
            return None;
        }
        Some(Rect::from_raw(unsafe { sys::optics_ui_node_bounds(node) }))
    }
}

/// A zero-allocation fluent builder for Flexbox containers (rows, columns, and
/// custom layout boxes).
///
/// Combines layout options, visual styling (background, border, radius), and
/// optional interactive target semantics (`id` / pressable) into a single,
/// unified container primitive.
pub struct FlexBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    is_col: bool,
    opts: LayoutOpts,
    id: Option<(&'a str, &'a str)>,
    tooltip: Option<&'a str>,
}

impl<'a, 'frame> FlexBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, is_col: bool) -> Self {
        Self {
            frame,
            is_col,
            opts: LayoutOpts::new(),
            id: None,
            tooltip: None,
        }
    }

    /// Main-axis distribution of the children: `Start` (default) packs them
    /// first, `Center` centres them, `End` packs them last.
    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align;
        self
    }

    /// This container's own placement inside its parent, overriding the
    /// parent's `align` (main axis) and `cross` for this item only.
    #[inline]
    pub fn self_align(mut self, main: Option<Align>, cross: Option<Align>) -> Self {
        self.opts.self_align = main;
        self.opts.self_cross = cross;
        self
    }

    /// Per-call style atoms, e.g. [`Style::with_bg_hover`] /
    /// [`Style::with_bg_pressed`] for an interactive row's hover feedback.
    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.opts.style = style;
        self
    }

    /// Hover tooltip for the container.
    #[inline]
    pub fn tooltip(mut self, tip: &'a str) -> Self {
        self.tooltip = Some(tip);
        self
    }

    /// Disable the container and everything in it (non-interactive, dimmed).
    #[inline]
    pub fn disabled(mut self, disabled: bool) -> Self {
        self.opts.disabled = disabled;
        self
    }

    /// Validation-error styling.
    #[inline]
    pub fn error(mut self, error: bool) -> Self {
        self.opts.error = error;
        self
    }

    /// Set main-axis gap between children in logical px.
    #[inline]
    pub fn gap(mut self, px: f32) -> Self {
        self.opts.gap = px;
        self
    }

    /// Set padding in logical px. Accepts `f32` (uniform), `(f32, f32)` `(h, v)`,
    /// `[f32; 4]` `[t, r, b, l]`, or [`Insets`].
    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into();
        self
    }

    /// Set horizontal and vertical padding in logical px.
    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v);
        self
    }

    /// Align children to the start along the cross-axis.
    #[inline]
    pub fn items_start(mut self) -> Self {
        self.opts.cross = Align::Start;
        self
    }

    /// Center children along the cross-axis.
    #[inline]
    pub fn items_center(mut self) -> Self {
        self.opts.cross = Align::Center;
        self
    }

    /// Align children to the end along the cross-axis.
    #[inline]
    pub fn items_end(mut self) -> Self {
        self.opts.cross = Align::End;
        self
    }

    /// Stretch children to fill the cross-axis.
    #[inline]
    pub fn items_stretch(mut self) -> Self {
        self.opts.cross = Align::Stretch;
        self
    }

    /// Set cross-axis alignment.
    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align;
        self
    }

    /// Set flex grow factor.
    #[inline]
    pub fn flex(mut self, factor: f32) -> Self {
        self.opts.flex = factor;
        self
    }

    /// Set background fill color.
    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color;
        self
    }

    /// Set independent per-corner radii `(tl, tr, br, bl)` in logical px.
    /// Accepts `f32` (uniform), `[f32; 4]`, or [`CornerRadii`].
    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = radii.into();
        self
    }

    /// Set continuous corner curvature (`0.0` = circular arc, `1.0` = G2 squircle).
    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = curvature;
        self
    }

    /// Set border stroke color.
    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color;
        self
    }

    /// Set border stroke width in logical px.
    #[inline]
    pub fn border_width(mut self, w: f32) -> Self {
        self.opts.border_width = w;
        self
    }

    /// Restrict border stroke to specific container edges.
    #[inline]
    pub fn border_edges(mut self, edges: BorderEdges) -> Self {
        self.opts.border_edges = edges;
        self
    }

    /// Set optional soft elevation drop shadow under the container background.
    #[inline]
    pub fn shadow(mut self, shadow: Shadow) -> Self {
        self.opts.shadow = shadow;
        self
    }

    /// Set explicit width in logical px.
    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.width = w;
        self
    }

    /// Set explicit height in logical px.
    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.height = h;
        self
    }

    /// Set minimum resolved width in logical px.
    #[inline]
    pub fn min_width(mut self, w: f32) -> Self {
        self.opts.min_width = w;
        self
    }

    /// Set minimum resolved height in logical px.
    #[inline]
    pub fn min_height(mut self, h: f32) -> Self {
        self.opts.min_height = h;
        self
    }

    /// Set maximum resolved width in logical px.
    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.opts.max_width = w;
        self
    }

    /// Set maximum resolved height in logical px.
    #[inline]
    pub fn max_height(mut self, h: f32) -> Self {
        self.opts.max_height = h;
        self
    }

    /// Set columns spanned in an enclosing 2D grid.
    #[inline]
    pub fn col_span(mut self, span: i32) -> Self {
        self.opts.col_span = span;
        self
    }

    /// Set rows spanned in an enclosing 2D grid.
    #[inline]
    pub fn row_span(mut self, span: i32) -> Self {
        self.opts.row_span = span;
        self
    }

    /// Set explicit 1-based grid position (col, row).
    #[inline]
    pub fn grid_at(mut self, col: i32, row: i32) -> Self {
        self.opts.grid_col = col;
        self.opts.grid_row = row;
        self
    }

    /// Apply all options from a [`LayoutOpts`] descriptor.
    #[inline]
    pub fn with_opts(mut self, opts: &LayoutOpts) -> Self {
        self.opts = *opts;
        self
    }

    /// Assign an interaction ID to turn this container into an interactive
    /// click/hover target.
    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some((id, ""));
        self
    }

    /// Assign an interaction ID and accessibility label.
    #[inline]
    pub fn id_label(mut self, id: &'a str, label: &'a str) -> Self {
        self.id = Some((id, label));
        self
    }

    /// Enable or disable multi-line wrapping (ADR-0105).
    #[inline]
    pub fn wrapping(mut self, enabled: bool) -> Self {
        self.opts.wrap = enabled;
        self
    }

    /// Set vertical gap between wrapped lines in logical px (ADR-0105).
    #[inline]
    pub fn row_gap(mut self, gap: f32) -> Self {
        self.opts.row_gap = gap;
        self
    }

    /// Open the container scope, execute `body` with the child frame, and
    /// return a tuple of `(Response, R)`.
    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> (Response, R) {
        self.frame
            .show_flex(self.is_col, &self.opts, self.id, self.tooltip, body)
    }

    /// Open the container scope, execute `body`, and return only the closure result `R`.
    #[inline]
    pub fn show_flat<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        self.show(body).1
    }

    /// Render an empty container node and return its interaction response.
    #[inline]
    pub fn empty(self) -> Response {
        self.show(|_| ()).0
    }
}

/// Fluent builder for in-tree layering stack containers (ADR-0105).
pub struct StackBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    opts: LayoutOpts,
}

impl<'a, 'frame> StackBuilder<'a, 'frame> {
    #[inline]
    pub fn new(frame: &'a mut Frame<'frame>) -> Self {
        Self {
            frame,
            opts: LayoutOpts {
                cross: Align::Start,
                ..LayoutOpts::default()
            },
        }
    }

    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align;
        self
    }

    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align;
        self
    }

    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into();
        self
    }

    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v);
        self
    }

    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color;
        self
    }

    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = radii.into();
        self
    }

    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = curvature;
        self
    }

    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color;
        self
    }

    #[inline]
    pub fn border_width(mut self, w: f32) -> Self {
        self.opts.border_width = w;
        self
    }

    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.width = w;
        self
    }

    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.height = h;
        self
    }

    #[inline]
    pub fn with_opts(mut self, opts: &LayoutOpts) -> Self {
        self.opts = *opts;
        self
    }

    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let raw = self.opts.to_raw();
        let ui = self.frame.ui;
        unsafe { sys::optics_ui_stack_begin(ui, &raw) };
        struct StackGuard(*mut sys::optics_ui);
        impl Drop for StackGuard {
            fn drop(&mut self) {
                unsafe { sys::optics_ui_stack_end(self.0) };
            }
        }
        let _guard = StackGuard(ui);
        body(self.frame)
    }
}

/// Fluent builder for 2D grid containers (ADR-0104).
pub struct GridBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    opts: sys::optics_ui_grid_opts,
}

impl<'a, 'frame> GridBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, columns: u32) -> Self {
        let mut opts: sys::optics_ui_grid_opts = unsafe { std::mem::zeroed() };
        opts.columns = columns.max(1) as std::os::raw::c_int;
        opts.cross = sys::optics_ui_align::OPTICS_UI_STRETCH;
        Self { frame, opts }
    }

    /// Set horizontal gap between columns in logical px.
    #[inline]
    pub fn col_gap(mut self, px: f32) -> Self {
        self.opts.col_gap = layout::finite_pos(px);
        self
    }

    /// Set vertical gap between rows in logical px.
    #[inline]
    pub fn row_gap(mut self, px: f32) -> Self {
        self.opts.row_gap = layout::finite_pos(px);
        self
    }

    /// Set both column and row gaps to the same value.
    #[inline]
    pub fn gap(mut self, px: f32) -> Self {
        let g = layout::finite_pos(px);
        self.opts.col_gap = g;
        self.opts.row_gap = g;
        self
    }

    /// Set container padding in logical px. Accepts `f32`, `(f32, f32)`, `[f32; 4]`, or [`Insets`].
    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into().to_raw();
        self
    }

    /// Set horizontal and vertical container padding in logical px.
    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v).to_raw();
        self
    }

    /// Set uniform row height (0 = content-measured).
    #[inline]
    pub fn row_height(mut self, px: f32) -> Self {
        self.opts.row_height = layout::finite_pos(px);
        self
    }

    /// Set cross-axis alignment.
    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align.raw();
        self
    }

    /// Set cell horizontal alignment.
    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align.raw();
        self
    }

    /// Set columns spanned in an enclosing grid.
    #[inline]
    pub fn col_span(mut self, span: i32) -> Self {
        self.opts.box_.col_span = span.max(0);
        self
    }

    /// Set rows spanned in an enclosing grid.
    #[inline]
    pub fn row_span(mut self, span: i32) -> Self {
        self.opts.box_.row_span = span.max(0);
        self
    }

    /// Set explicit 1-based grid position (col, row).
    #[inline]
    pub fn grid_at(mut self, col: i32, row: i32) -> Self {
        self.opts.box_.grid_col = col.max(0);
        self.opts.box_.grid_row = row.max(0);
        self
    }

    /// Set explicit width in logical px.
    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.box_.width = layout::finite_pos(w);
        self
    }

    /// Set explicit height in logical px.
    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.box_.height = layout::finite_pos(h);
        self
    }

    /// Set flex grow factor.
    #[inline]
    pub fn flex(mut self, factor: f32) -> Self {
        self.opts.box_.flex = layout::finite_pos(factor);
        self
    }

    /// Set background fill color.
    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color.raw();
        self
    }

    /// Set independent per-corner radii `(tl, tr, br, bl)` in logical px.
    /// Accepts `f32` (uniform), `[f32; 4]`, or [`CornerRadii`].
    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = layout::raw_corner_radii(radii.into());
        self
    }

    /// Set continuous corner curvature (`0.0` = circular arc, `1.0` = G2 squircle).
    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = layout::clamp_curvature(curvature);
        self
    }

    /// Set border stroke color.
    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color.raw();
        self
    }

    /// Set border stroke width in logical px.
    #[inline]
    pub fn border_width(mut self, width: f32) -> Self {
        self.opts.border_width = layout::finite_pos(width);
        self
    }

    /// Restrict border stroke to specific edges.
    #[inline]
    pub fn border_edges(mut self, edges: BorderEdges) -> Self {
        self.opts.border_edges = edges.0;
        self
    }

    /// Set optional soft elevation drop shadow under the grid background.
    #[inline]
    pub fn shadow(mut self, shadow: Shadow) -> Self {
        self.opts.shadow = shadow.to_raw();
        self
    }

    /// Execute the body within the grid container.
    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let ui = self.frame.ui;
        unsafe { sys::optics_ui_grid_begin(ui, &self.opts) };
        struct GridGuard(*mut sys::optics_ui);
        impl Drop for GridGuard {
            fn drop(&mut self) {
                unsafe { sys::optics_ui_grid_end(self.0) };
            }
        }
        let _guard = GridGuard(ui);
        body(self.frame)
    }
}
