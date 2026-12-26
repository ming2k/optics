//! Display lists and the encoder that records them.

use super::*;

/// An immutable, relocatable display list owning all command payloads (ADR-0088 / ADR-0090).
///
/// Produced exclusively by consuming an [`Encoder`]. Safe to share across threads or retain across frames.
#[derive(Debug)]
pub struct DisplayList {
    raw: *mut sys::optics_gfx_display_list,
}

impl DisplayList {
    pub(crate) unsafe fn from_raw(raw: *mut sys::optics_gfx_display_list) -> Self {
        Self { raw }
    }

    pub fn as_raw(&self) -> *mut sys::optics_gfx_display_list {
        self.raw
    }

    /// Number of serialized commands in this list.
    pub fn command_count(&self) -> u32 {
        if self.raw.is_null() {
            0
        } else {
            unsafe { sys::optics_gfx_display_list_command_count(self.raw) }
        }
    }

    /// Total byte size of serialized command payloads.
    pub fn size(&self) -> usize {
        if self.raw.is_null() {
            0
        } else {
            unsafe { sys::optics_gfx_display_list_size(self.raw) }
        }
    }

    /// Bit set of dynamic image input slots this list (including children) uses.
    pub fn input_mask(&self) -> u64 {
        if self.raw.is_null() {
            0
        } else {
            unsafe { sys::optics_gfx_display_list_input_mask(self.raw) }
        }
    }

    /// Pinned image-content bytes retained by this list, including children.
    pub fn retained_bytes(&self) -> usize {
        if self.raw.is_null() {
            0
        } else {
            unsafe { sys::optics_gfx_display_list_retained_bytes(self.raw) }
        }
    }
}

/// One execution binding for a dynamic image input slot (ADR-0090).
pub struct DisplayListBinding<'a> {
    pub slot: u32,
    pub image: &'a Image,
    pub sampler: Option<&'a Sampler>,
}

impl Clone for DisplayList {
    fn clone(&self) -> Self {
        if self.raw.is_null() {
            Self {
                raw: std::ptr::null_mut(),
            }
        } else {
            unsafe { Self::from_raw(sys::optics_gfx_display_list_retain(self.raw)) }
        }
    }
}

impl Drop for DisplayList {
    fn drop(&mut self) {
        if !self.raw.is_null() {
            unsafe { sys::optics_gfx_display_list_release(self.raw) };
        }
    }
}

// SAFETY: `optics_gfx_display_list` is immutable after `optics_gfx_encoder_finish`
// and uses atomic reference counting (`retain`/`release`), so handles may be
// transferred and shared across threads safely (ADR-0090).
unsafe impl Send for DisplayList {}
unsafe impl Sync for DisplayList {}

/// A pure CPU, memory-only command encoder operating on an arena/buffer (ADR-0088 / ADR-0090).
///
/// Records draw and state commands concurrently on any thread with zero GPU dependencies.
/// Consumed into an immutable [`DisplayList`] via [`Encoder::finish`].
pub struct Encoder {
    raw: *mut sys::optics_gfx_encoder,
    owned: bool,
}

impl Encoder {
    /// Borrow the raw encoder for unsafe integration (e.g. a `-sys` crate that
    /// records into an encoder it does not own).
    pub fn as_raw(&self) -> *mut sys::optics_gfx_encoder {
        self.raw
    }
}

impl Encoder {
    /// Create a borrowed view over a raw `optics_gfx_encoder` pointer.
    ///
    /// # Safety
    /// `raw` must point to a live `optics_gfx_encoder`. The returned view does not
    /// destroy the encoder on drop.
    pub unsafe fn borrow_raw(raw: *mut sys::optics_gfx_encoder) -> Encoder {
        Encoder { raw, owned: false }
    }

    /// Create a new command encoder with the default budget (64 MiB).
    pub fn new() -> Result<Self, Error> {
        Self::with_limits(0, 0)
    }

    /// Bound owned storage and expanded execution, including shared children.
    /// A zero limit selects the C library default.
    pub fn with_limits(max_bytes: usize, max_commands: u32) -> Result<Self, Error> {
        Self::with_budget(max_bytes, max_commands, 0)
    }

    /// As [`Encoder::with_limits`], plus the pinned image-content budget.
    /// A zero retained budget is unbounded.
    pub fn with_budget(
        max_bytes: usize,
        max_commands: u32,
        max_retained_bytes: usize,
    ) -> Result<Self, Error> {
        let desc = sys::optics_gfx_encoder_desc {
            max_bytes,
            max_commands,
            max_retained_bytes,
        };
        let mut raw = std::ptr::null_mut();
        Error::check(unsafe { sys::optics_gfx_encoder_create(&desc, &mut raw) })?;
        Ok(Self { raw, owned: true })
    }

    /// Retain a published child under the current transform and clip.
    /// Changes to state inside the child cannot leak into following commands.
    pub fn draw_display_list(&mut self, list: &DisplayList) -> Result<(), Error> {
        // SAFETY: self uniquely owns the recorder; list is a live immutable owner.
        Error::check(unsafe { sys::optics_gfx_encoder_draw_display_list(self.raw, list.raw) })
    }

    /// Fill an axis-aligned rectangle with a packed straight sRGB colour.
    pub fn fill_rect(&mut self, x: f32, y: f32, w: f32, h: f32, color: u32) {
        let geom = sys::optics_gfx_geometry {
            kind: sys::optics_gfx_geom_kind::OPTICS_GFX_GEOM_RECT,
            _pad: [0; 3],
            stroke: sys::optics_gfx_stroke_style {
                width: 0.0,
                ..Default::default()
            },
            __bindgen_anon_1: sys::optics_gfx_geometry__bindgen_ty_1 {
                rect: sys::optics_gfx_geom_rect_data {
                    rect: sys::optics_gfx_rect { x, y, w, h },
                },
            },
        };
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    /// Stroke an axis-aligned rectangle with a packed straight sRGB colour.
    pub fn stroke_rect(&mut self, x: f32, y: f32, w: f32, h: f32, color: u32, width: f32) {
        let geom = sys::optics_gfx_geometry {
            kind: sys::optics_gfx_geom_kind::OPTICS_GFX_GEOM_RECT,
            _pad: [0; 3],
            stroke: sys::optics_gfx_stroke_style {
                width,
                ..Default::default()
            },
            __bindgen_anon_1: sys::optics_gfx_geometry__bindgen_ty_1 {
                rect: sys::optics_gfx_geom_rect_data {
                    rect: sys::optics_gfx_rect { x, y, w, h },
                },
            },
        };
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    /// Fill a rounded rectangle or continuous-curvature squircle (`curvature` in `0.0..=1.0`).
    #[allow(clippy::too_many_arguments)]
    pub fn fill_rrect(
        &mut self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: impl Into<CornerRadii>,
        curvature: f32,
        color: u32,
    ) {
        let geom = Self::rrect_geom(x, y, w, h, radii.into(), curvature, 0.0);
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    /// Record an analytic outer-only Gaussian drop shadow for a rounded
    /// rectangle or squircle. Strictly transparent inside the caster silhouette.
    #[allow(clippy::too_many_arguments)]
    pub fn draw_rrect_shadow(
        &mut self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: impl Into<CornerRadii>,
        curvature: f32,
        offset_x: f32,
        offset_y: f32,
        blur: f32,
        spread: f32,
        color: u32,
    ) {
        let opts = sys::optics_gfx_rrect_shadow_opts {
            rect: sys::optics_gfx_rect { x, y, w, h },
            radii: radii.into().to_raw(),
            curvature,
            offset_x,
            offset_y,
            blur,
            spread,
            color,
        };
        unsafe { sys::optics_gfx_encoder_draw_rrect_shadow(self.raw, &opts) };
    }

    /// Stroke a rounded rectangle or continuous-curvature squircle (`curvature` in `0.0..=1.0`).
    #[allow(clippy::too_many_arguments)]
    pub fn stroke_rrect(
        &mut self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: impl Into<CornerRadii>,
        curvature: f32,
        color: u32,
        width: f32,
    ) {
        let geom = Self::rrect_geom(x, y, w, h, radii.into(), curvature, width);
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    fn rrect_geom(
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: CornerRadii,
        curvature: f32,
        stroke_width: f32,
    ) -> sys::optics_gfx_geometry {
        sys::optics_gfx_geometry {
            kind: sys::optics_gfx_geom_kind::OPTICS_GFX_GEOM_RRECT,
            _pad: [0; 3],
            stroke: sys::optics_gfx_stroke_style {
                width: stroke_width,
                ..Default::default()
            },
            __bindgen_anon_1: sys::optics_gfx_geometry__bindgen_ty_1 {
                rrect: sys::optics_gfx_geom_rrect_data {
                    rect: sys::optics_gfx_rect { x, y, w, h },
                    radii: radii.to_raw(),
                    curvature: if curvature.is_finite() {
                        curvature.clamp(0.0, 1.0)
                    } else {
                        0.0
                    },
                },
            },
        }
    }

    /// Record a path fill. The encoder copies the segments and brush before
    /// returning, so the arena can be reset before display-list playback.
    pub fn fill_path(&mut self, path: &Path<'_>, rule: FillRule, brush: &Brush) {
        self.draw_geometry(&path.geometry(rule, None), brush);
    }

    /// Record a path stroke, copying its segments, style and brush.
    pub fn stroke_path(&mut self, path: &Path<'_>, stroke: StrokeStyle, brush: &Brush) {
        self.draw_geometry(&path.geometry(FillRule::NonZero, Some(stroke)), brush);
    }

    fn draw_geometry(&mut self, geom: &sys::optics_gfx_geometry, brush: &Brush) {
        let opts = sys::optics_gfx_encoder_draw_geometry_opts {
            geom,
            brush: brush.as_raw(),
            slot: 0,
            use_slot: false,
        };
        // SAFETY: self uniquely borrows a live encoder; geom and brush outlive the call.
        unsafe { sys::optics_gfx_encoder_draw_geometry(self.raw, &opts) };
    }

    /// Record a rectangle whose image is bound at execution time by `slot`.
    /// The list carries no image reference for this draw.
    pub fn draw_image_slot(
        &mut self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        slot: u32,
        style: ImageStyle,
    ) {
        let geom = sys::optics_gfx_geometry {
            kind: sys::optics_gfx_geom_kind::OPTICS_GFX_GEOM_RECT,
            _pad: [0; 3],
            stroke: sys::optics_gfx_stroke_style {
                width: 0.0,
                ..Default::default()
            },
            __bindgen_anon_1: sys::optics_gfx_geometry__bindgen_ty_1 {
                rect: sys::optics_gfx_geom_rect_data {
                    rect: sys::optics_gfx_rect { x, y, w, h },
                },
            },
        };
        let brush = sys::optics_gfx_brush {
            kind: sys::optics_gfx_brush_kind::OPTICS_GFX_BRUSH_IMAGE_PATTERN,
            blend: style.blend.raw(),
            opacity: 1.0,
            __bindgen_anon_1: sys::optics_gfx_brush__bindgen_ty_1 {
                image: sys::optics_gfx_brush_image_data {
                    image: std::ptr::null_mut(),
                    sampler: std::ptr::null_mut(),
                    src_rect: sys::optics_gfx_rect {
                        x: 0.0,
                        y: 0.0,
                        w: 0.0,
                        h: 0.0,
                    },
                    opaque_only: false,
                    tint: style.tint,
                    clip_rect: sys::optics_gfx_rect {
                        x: 0.0,
                        y: 0.0,
                        w: 0.0,
                        h: 0.0,
                    },
                    clip_radii: CornerRadii::ZERO.to_raw(),
                    clip_curvature: 0.0,
                },
            },
        };
        let opts = sys::optics_gfx_encoder_draw_geometry_opts {
            geom: &geom,
            brush: &brush,
            slot,
            use_slot: true,
        };
        unsafe { sys::optics_gfx_encoder_draw_geometry(self.raw, &opts) };
    }

    /// Push canvas state (transform and scissor).
    pub fn save(&mut self) {
        unsafe { sys::optics_gfx_encoder_save(self.raw) };
    }

    /// Pop canvas state.
    pub fn restore(&mut self) {
        unsafe { sys::optics_gfx_encoder_restore(self.raw) };
    }

    /// Push a rectangular clip region.
    pub fn clip_rect(&mut self, rect: (f32, f32, f32, f32)) {
        let r = sys::optics_gfx_rect {
            x: rect.0,
            y: rect.1,
            w: rect.2,
            h: rect.3,
        };
        unsafe { sys::optics_gfx_encoder_clip_rect(self.raw, r) };
    }

    /// Push an isolated opacity layer (ADR-0091).
    pub fn save_layer(&mut self, bounds: Option<(f32, f32, f32, f32)>, opacity: f32) {
        let b = bounds.map(|(x, y, w, h)| sys::optics_gfx_rect { x, y, w, h });
        let b_ptr = b
            .as_ref()
            .map(|r| r as *const _)
            .unwrap_or(std::ptr::null());
        let opts = sys::optics_gfx_encoder_save_layer_opts {
            bounds: b_ptr,
            opacity,
            corner_radii: sys::optics_gfx_corner_radii {
                tl: 0.0,
                tr: 0.0,
                br: 0.0,
                bl: 0.0,
            },
            corner_curvature: 0.0,
        };
        unsafe { sys::optics_gfx_encoder_save_layer(self.raw, &opts) };
    }

    /// Push an isolated opacity layer masked to a rounded rectangle (with
    /// optional per-corner radii and squircle curvature) on restore.
    pub fn save_layer_rrect(
        &mut self,
        bounds: (f32, f32, f32, f32),
        opacity: f32,
        corner_radii: impl Into<crate::CornerRadii>,
        corner_curvature: f32,
    ) {
        let b = sys::optics_gfx_rect {
            x: bounds.0,
            y: bounds.1,
            w: bounds.2,
            h: bounds.3,
        };
        let cr = corner_radii.into();
        let opts = sys::optics_gfx_encoder_save_layer_opts {
            bounds: &b,
            opacity,
            corner_radii: sys::optics_gfx_corner_radii {
                tl: cr.tl,
                tr: cr.tr,
                br: cr.br,
                bl: cr.bl,
            },
            corner_curvature,
        };
        unsafe { sys::optics_gfx_encoder_save_layer(self.raw, &opts) };
    }

    /// Apply an affine translation.
    pub fn translate(&mut self, x: f32, y: f32) {
        let opts = sys::optics_gfx_encoder_translate_opts { x, y };
        unsafe { sys::optics_gfx_encoder_translate(self.raw, &opts) };
    }

    /// Apply an affine scale.
    pub fn scale(&mut self, sx: f32, sy: f32) {
        let opts = sys::optics_gfx_encoder_scale_opts { sx, sy };
        unsafe { sys::optics_gfx_encoder_scale(self.raw, &opts) };
    }

    /// Apply a rotation in radians.
    pub fn rotate(&mut self, radians: f32) {
        unsafe { sys::optics_gfx_encoder_rotate(self.raw, radians) };
    }

    /// Finish recording and publish an immutable, relocatable [`DisplayList`] (ADR-0090).
    ///
    /// Consumes the encoder. An encoder cannot be recorded into after finish:
    /// ```compile_fail
    /// use optics_gfx::Encoder;
    /// let mut encoder = Encoder::new().unwrap();
    /// let dl = encoder.finish().unwrap();
    /// encoder.save();
    /// let _ = dl;
    /// ```
    pub fn finish(mut self) -> Result<DisplayList, Error> {
        let mut dl = std::ptr::null_mut();
        let res = Error::check(unsafe { sys::optics_gfx_encoder_finish(self.raw, &mut dl) });
        if self.owned {
            unsafe { sys::optics_gfx_encoder_destroy(self.raw) };
        }
        self.raw = std::ptr::null_mut();
        res?;
        Ok(unsafe { DisplayList::from_raw(dl) })
    }
}

impl Drop for Encoder {
    fn drop(&mut self) {
        if self.owned && !self.raw.is_null() {
            unsafe { sys::optics_gfx_encoder_destroy(self.raw) };
        }
    }
}
