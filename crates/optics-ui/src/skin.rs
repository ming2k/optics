use crate::{Color, CornerRadii, Rect, SkinFn, TextOverflow, WidgetKind, cstr, layout, sys};

/// The built-in default skin for a widget kind (ADR-0059). Useful for
/// wrapping: a custom skin can call the default to keep the stock chrome
/// and then add its own. Returns `None` for kinds outside the enum.
pub fn default_skin(kind: WidgetKind) -> SkinFn {
    // SAFETY: pure table lookup.
    unsafe { sys::optics_ui_default_skin(kind) }
}

/// Push a filled rect from inside a skin (ADR-0059). `rel` is node-local;
/// a zero w/h spans the full node box.
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
/// Borrow a node's retained skin scratch (ADR-0061): four floats, zeroed on
/// the node's first touch, living and dying with the node. Mechanism, not
/// animation — a caller-owned skin stores its own state (a spring's
/// position/velocity) here; the library never integrates anything.
///
/// # Safety
/// `node` must be a live ui node obtained inside the current frame (e.g.
/// the node passed to a skin callback); the returned pointer is valid until
/// the node is reclaimed by the store GC.
pub unsafe fn skin_scratch(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node) -> *mut f32 {
    // SAFETY: forwarded contract — the caller guarantees a live node.
    unsafe { sys::optics_ui_skin_scratch(ui, node) }
}

/// Push a filled rounded rect from inside a skin.
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_rect(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    corner_radii: impl Into<CornerRadii>,
    corner_curvature: f32,
) {
    let opts = sys::optics_ui_skin_rect_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        corner_radii: layout::raw_corner_radii(corner_radii.into()),
        corner_curvature: layout::clamp_curvature(corner_curvature),
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_rect(ui, &opts) };
}

/// Push a border stroke from inside a skin. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_border(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    corner_radii: impl Into<CornerRadii>,
    corner_curvature: f32,
    width: f32,
) {
    let opts = sys::optics_ui_skin_border_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        corner_radii: layout::raw_corner_radii(corner_radii.into()),
        corner_curvature: layout::clamp_curvature(corner_curvature),
        width,
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_border(ui, &opts) };
}

/// Text emitted by a skin through [`skin_text`]. Mirrors
/// `optics_ui_skin_text_opts`.
#[derive(Debug, Clone, Copy, Default)]
pub struct SkinTextOpts<'a> {
    /// Node-local placement. A negative `w`/`h` centres the run in the
    /// resolved node rect at render time.
    pub rel: Rect,
    pub color: Color,
    pub text: &'a str,
    pub size_px: f32,
    /// `0.0` = theme default weight.
    pub weight: f32,
    /// [`TextOverflow::Ellipsis`] fits the run after layout to the solved
    /// node width minus [`SkinTextOpts::fit_inset`] (ADR-0180).
    pub overflow: TextOverflow,
    /// Horizontal node-box space the run may not occupy (padding, icon column).
    pub fit_inset: f32,
}

/// Push text from inside a skin. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call; ui copies the text into its frame arena.
pub unsafe fn skin_text(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    opts: &SkinTextOpts<'_>,
) {
    let c = cstr(opts.text);
    let finite = |v: f32| if v.is_finite() && v > 0.0 { v } else { 0.0 };
    let opts = sys::optics_ui_skin_text_opts {
        node,
        rel: opts.rel.to_raw(),
        color: opts.color.raw(),
        utf8: c.as_ptr(),
        size_px: opts.size_px,
        weight: opts.weight,
        overflow: opts.overflow.raw(),
        fit_inset: finite(opts.fit_inset),
    };
    // SAFETY: forwarded contract from the caller; c outlives the call.
    unsafe { sys::optics_ui_skin_text(ui, &opts) };
}

/// Push a vector icon glyph from inside a skin. `icon` is a raw
/// `optics_ui_icon_id`, so runtime-registered glyphs ([`crate::Ui::register_icon`])
/// work alongside the built-in [`crate::Icon`] set. Same contract as
/// [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_icon(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    stroke: f32,
    icon: sys::optics_ui_icon_id,
) {
    let opts = sys::optics_ui_skin_icon_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        stroke,
        icon,
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_icon(ui, &opts) };
}

/// Push a nested logical clip from inside a skin (e.g. per-cell clips in a
/// table skin). Balanced with [`skin_clip_pop`]; the rect is intersected
/// with the enclosing clip at render time. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_clip_push(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node, rel: Rect) {
    let opts = sys::optics_ui_skin_clip_push_opts {
        node,
        rel: rel.to_raw(),
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_clip_push(ui, &opts) };
}

/// Pop a clip pushed with [`skin_clip_push`]. Same contract as
/// [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call, and every pop must balance an earlier push.
pub unsafe fn skin_clip_pop(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node) {
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_clip_pop(ui, node) };
}
