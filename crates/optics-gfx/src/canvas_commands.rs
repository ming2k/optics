//! Canvas drawing commands.

use super::*;

/// One pre-positioned glyph quad sampled from an R8 coverage atlas.
pub use sys::optics_gfx_glyph_quad as GlyphQuad;

/// Orthogonal configuration for [`CanvasCommands::draw_image_with`].
///
/// Any combination of sampler override, normalized source sub-rectangle,
/// destination rounded/squircle geometry, independent rounded/squircle clip,
/// tint, blend mode, and opaque-alpha override composes cleanly in one call.
#[derive(Clone, Copy, Debug)]
pub struct ImageDrawOpts<'a> {
    /// Custom sampler; `None` uses the canvas default (linear).
    pub sampler: Option<&'a Sampler>,
    /// Normalized source UV sub-rectangle `(u, v, du, dv)`; `None` samples the whole image.
    pub src: Option<(f32, f32, f32, f32)>,
    /// Independent clip rectangle `(x, y, w, h)` in canvas units; `None` disables independent clip.
    pub clip: Option<(f32, f32, f32, f32)>,
    /// Per-corner radii for `clip` when `clip.is_some()`.
    pub clip_radii: CornerRadii,
    /// Corner curvature (`0.0` = circular, `1.0` = G2 squircle) for `clip`.
    pub clip_curvature: f32,
    /// Per-corner radii for the destination rectangle.
    pub radii: CornerRadii,
    /// Corner curvature (`0.0` = circular, `1.0` = G2 squircle) for the destination rectangle.
    pub curvature: f32,
    /// Straight sRGB tint color (default: opaque white `0xFFFFFFFF`).
    pub tint: u32,
    /// Scalar opacity multiplier in `[0.0, 1.0]` applied on top of `tint` (default: `1.0`).
    pub opacity: f32,
    /// Fixed-function blend mode (default: [`BlendMode::SrcOver`]).
    pub blend: BlendMode,
    /// Force alpha to opaque (`1.0`), replacing destination with `Src` when drawing alpha-free RGB images.
    pub opaque_only: bool,
}

impl Default for ImageDrawOpts<'_> {
    fn default() -> Self {
        Self {
            sampler: None,
            src: None,
            clip: None,
            clip_radii: CornerRadii::ZERO,
            clip_curvature: 0.0,
            radii: CornerRadii::ZERO,
            curvature: 0.0,
            tint: 0xFFFFFFFF,
            opacity: 1.0,
            blend: BlendMode::SrcOver,
            opaque_only: false,
        }
    }
}

impl CanvasCommands<'_> {
    /// Submit a compiled DisplayList for hardware execution (ADR-0088 / ADR-0090).
    pub fn submit_display_list(&self, list: &DisplayList) -> Result<(), Error> {
        self.submit_display_list_bound(list, &[])
    }

    /// Submit a DisplayList after binding every dynamic image input slot.
    pub fn submit_display_list_bound(
        &self,
        list: &DisplayList,
        bindings: &[DisplayListBinding<'_>],
    ) -> Result<(), Error> {
        let binding_count = u32::try_from(bindings.len())
            .map_err(|_| Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_RANGE))?;
        let raw: Vec<sys::optics_gfx_display_list_binding> = bindings
            .iter()
            .map(|binding| sys::optics_gfx_display_list_binding {
                slot: binding.slot,
                image: binding.image.as_raw(),
                sampler: binding
                    .sampler
                    .map(|sampler| sampler.as_raw())
                    .unwrap_or(std::ptr::null_mut()),
            })
            .collect();
        let opts = sys::optics_gfx_canvas_submit_display_list_opts {
            list: list.as_raw(),
            bindings: raw.as_ptr(),
            binding_count,
        };
        Error::check(unsafe { sys::optics_gfx_canvas_submit_display_list(self.raw, &opts) })
    }

    /// Save the current transform/clip state onto the stack.
    pub fn save(&self) {
        unsafe { sys::optics_gfx_canvas_save(self.raw) };
    }

    /// Restore the transform/clip state saved by the matching [`save`](Self::save).
    pub fn restore(&self) {
        unsafe { sys::optics_gfx_canvas_restore(self.raw) };
    }

    /// Translate the coordinate system by `(x, y)`.
    pub fn translate(&self, x: f32, y: f32) {
        let opts = sys::optics_gfx_canvas_translate_opts { x, y };
        unsafe { sys::optics_gfx_canvas_translate(self.raw, &opts) };
    }

    /// Scale the coordinate system by `(sx, sy)`. Used to map a logical
    /// (DPI-independent) coordinate space onto the physical framebuffer: pair
    /// `scale(s, s)` with the text context's device scale `s` for crisp HiDPI text.
    pub fn scale(&self, sx: f32, sy: f32) {
        let opts = sys::optics_gfx_canvas_scale_opts { sx, sy };
        unsafe { sys::optics_gfx_canvas_scale(self.raw, &opts) };
    }

    /// Rotate subsequent drawing by `radians` around the current origin.
    pub fn rotate(&self, radians: f32) {
        unsafe { sys::optics_gfx_canvas_rotate(self.raw, radians) };
    }

    /// Intersect subsequent drawing with an axis-aligned clip rectangle.
    pub fn clip_rect(&self, x: f32, y: f32, w: f32, h: f32) {
        let rect = sys::optics_gfx_rect { x, y, w, h };
        unsafe { sys::optics_gfx_canvas_clip_rect(self.raw, rect) };
    }

    /// Fill a rectangle with a packed solid color.
    pub fn fill_rect(&self, x: f32, y: f32, w: f32, h: f32, color: u32) {
        self.fill_rect_brush((x, y, w, h), &Brush::solid(color));
    }

    fn fill_rect_brush(&self, bounds: (f32, f32, f32, f32), brush: &Brush) {
        self.draw_geometry(&rect_geometry(bounds, None, 0.0), brush);
    }

    fn draw_geometry(&self, geom: &sys::optics_gfx_geometry, brush: &Brush) {
        let opts = sys::optics_gfx_canvas_draw_geometry_opts {
            geom,
            brush: brush.as_raw(),
        };
        // SAFETY: the canvas session and the geometry and brush borrows are
        // valid for this synchronous draw.
        unsafe { sys::optics_gfx_canvas_draw_geometry(self.raw, &opts) };
    }

    /// Fill a rounded rectangle or continuous-curvature squircle with a packed
    /// solid color (analytic-AA SDF). Accepts `f32` (uniform), `[f32; 4]`, or
    /// [`CornerRadii`]; `curvature == 0.0` is circular, `1.0` is G2 squircle.
    #[allow(clippy::too_many_arguments)]
    pub fn fill_rrect(
        &self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: impl Into<CornerRadii>,
        curvature: f32,
        color: u32,
    ) {
        let geom = rect_geometry((x, y, w, h), Some((radii.into(), curvature)), 0.0);
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    /// Draw an analytic outer-only Gaussian drop shadow for a rounded rectangle
    /// or squircle in a single batched SDF draw call. Strictly transparent inside
    /// the caster silhouette so it never darkens translucent or image interiors.
    #[allow(clippy::too_many_arguments)]
    pub fn draw_rrect_shadow(
        &self,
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
        unsafe { sys::optics_gfx_canvas_draw_rrect_shadow(self.raw, &opts) };
    }

    /// Stroke an analytic rounded rectangle or continuous-curvature squircle
    /// with a straight sRGB colour.
    #[allow(clippy::too_many_arguments)]
    pub fn stroke_rrect(
        &self,
        x: f32,
        y: f32,
        w: f32,
        h: f32,
        radii: impl Into<CornerRadii>,
        curvature: f32,
        color: u32,
        width: f32,
    ) {
        let geom = rect_geometry((x, y, w, h), Some((radii.into(), curvature)), width);
        self.draw_geometry(&geom, &Brush::solid(color));
    }

    /// Fill `path` using the supplied fill rule and brush.
    pub fn fill_path(&self, path: &Path<'_>, rule: FillRule, brush: &Brush) {
        self.draw_geometry(&path.geometry(rule, None), brush);
    }

    /// Stroke `path` with the supplied style and brush.
    pub fn stroke_path(&self, path: &Path<'_>, stroke: StrokeStyle, brush: &Brush) {
        self.draw_geometry(&path.geometry(FillRule::NonZero, Some(stroke)), brush);
    }

    /// Fill a rectangle with a [linear gradient](Brush::linear_gradient).
    pub fn fill_rect_linear_gradient(
        &self,
        rect: (f32, f32, f32, f32),
        from: (f32, f32),
        to: (f32, f32),
        stops: &[GradientStop],
    ) {
        self.fill_rect_brush(rect, &Brush::linear_gradient(from, to, stops));
    }

    /// Fill a rectangle with a [radial gradient](Brush::radial_gradient).
    pub fn fill_rect_radial_gradient(
        &self,
        rect: (f32, f32, f32, f32),
        center: (f32, f32),
        radius: f32,
        stops: &[GradientStop],
    ) {
        self.fill_rect_brush(rect, &Brush::radial_gradient(center, radius, stops));
    }

    /// Draw an image into the destination rectangle (pixel space) with default options.
    pub fn draw_image(&self, image: &Image, x: f32, y: f32, w: f32, h: f32) {
        self.draw_image_with(image, (x, y, w, h), &ImageDrawOpts::default());
    }

    /// Draw an image into `dst = (x, y, w, h)` with orthogonal sampling,
    /// sub-rectangle, rounded/squircle geometry or clip, tint, opacity, and blend options.
    pub fn draw_image_with(
        &self,
        image: &Image,
        dst: (f32, f32, f32, f32),
        opts: &ImageDrawOpts<'_>,
    ) {
        // SAFETY: `image` is a valid, live `Image` owned/borrowed for this call.
        unsafe { self.draw_raw_image_with(image.raw, dst, opts) };
    }

    /// Draw a borrowed raw `optics_gfx_image` handle (such as a frame-slot
    /// effect output from [`ShadowFilter`] or [`BlurFilter`]) with full
    /// orthogonal [`ImageDrawOpts`].
    ///
    /// # Safety
    /// `raw` must be a valid, non-null `optics_gfx_image` owned by the same
    /// device as this canvas and guaranteed to remain alive until this frame
    /// completes.
    pub unsafe fn draw_raw_image_with(
        &self,
        raw: *mut sys::optics_gfx_image,
        dst: (f32, f32, f32, f32),
        opts: &ImageDrawOpts<'_>,
    ) {
        let corners = (!opts.radii.is_zero()).then_some((opts.radii, opts.curvature));
        let geom = rect_geometry(dst, corners, 0.0);
        let image = sys::optics_gfx_brush_image_data {
            image: raw,
            sampler: opts.sampler.map_or(std::ptr::null_mut(), |s| s.raw),
            src_rect: raw_rect(opts.src.unwrap_or_default()),
            opaque_only: opts.opaque_only,
            tint: opts.tint,
            clip_rect: raw_rect(opts.clip.unwrap_or_default()),
            clip_radii: opts.clip_radii.to_raw(),
            clip_curvature: clamp_curvature(opts.clip_curvature),
        };
        let brush = sys::optics_gfx_brush {
            kind: sys::optics_gfx_brush_kind::OPTICS_GFX_BRUSH_IMAGE_PATTERN,
            blend: if opts.opaque_only {
                BlendMode::Src
            } else {
                opts.blend
            }
            .raw(),
            opacity: opts.opacity.clamp(0.0, 1.0),
            __bindgen_anon_1: sys::optics_gfx_brush__bindgen_ty_1 { image },
        };
        self.draw_geometry(&geom, &Brush { raw: brush });
    }

    /// Draw a batched R8 coverage glyph run sampled from a GPU [`Image`].
    pub fn draw_glyph_run(&self, atlas: &Image, sampler: Option<&Sampler>, quads: &[GlyphQuad]) {
        if quads.is_empty() {
            return;
        }
        let Ok(quad_count) = u32::try_from(quads.len()) else {
            return;
        };
        let desc = sys::optics_gfx_glyph_run_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_GLYPH_RUN_DESC,
            next: std::ptr::null(),
            atlas: atlas.raw,
            host_coverage: std::ptr::null(),
            host_atlas_w: 0,
            host_atlas_h: 0,
            sampler: sampler.map_or(std::ptr::null_mut(), |s| s.raw),
            quads: quads.as_ptr(),
            quad_count,
        };
        // SAFETY: `atlas`, `sampler` and `quads` are live for this call; C copies quads
        // and retains the GPU image/sampler for the frame.
        unsafe { sys::optics_gfx_canvas_draw_glyph_run(self.raw, &desc) };
    }

    /// Draw a batched R8 coverage glyph run sampled from a host-resident R8
    /// coverage buffer on a CPU Canvas.
    pub fn draw_glyph_run_host(
        &self,
        coverage: &[u8],
        atlas_w: u32,
        atlas_h: u32,
        quads: &[GlyphQuad],
    ) {
        if quads.is_empty() || atlas_w == 0 || atlas_h == 0 {
            return;
        }
        let Some(expected) = (atlas_w as usize).checked_mul(atlas_h as usize) else {
            return;
        };
        if coverage.len() < expected {
            return;
        }
        let Ok(quad_count) = u32::try_from(quads.len()) else {
            return;
        };
        let desc = sys::optics_gfx_glyph_run_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_GLYPH_RUN_DESC,
            next: std::ptr::null(),
            atlas: std::ptr::null_mut(),
            host_coverage: coverage.as_ptr(),
            host_atlas_w: atlas_w,
            host_atlas_h: atlas_h,
            sampler: std::ptr::null_mut(),
            quads: quads.as_ptr(),
            quad_count,
        };
        // SAFETY: `coverage` has at least `atlas_w * atlas_h` bytes and `quads`
        // is valid for the synchronous CPU rasterization call.
        unsafe { sys::optics_gfx_canvas_draw_glyph_run(self.raw, &desc) };
    }

    /// The underlying raw `optics_gfx_canvas` pointer. Borrowed; the `Canvas`
    /// retains ownership.
    pub fn as_raw(&self) -> *mut sys::optics_gfx_canvas {
        self.raw
    }
    /// Wait a producer sync-file before this frame samples an already
    /// imported dma-buf image.
    ///
    /// Call during an active session (between [`Canvas::begin_session`] and
    /// [`CanvasSession::end`]), before drawing the image. gfx consumes
    /// `acquire_fence` on success; Rust
    /// closes it on error. The wait is submitted to the GPU and does not
    /// block the caller.
    #[cfg(unix)]
    pub fn wait_dmabuf_acquire(&self, image: &Image, acquire_fence: OwnedFd) -> Result<(), Error> {
        let opts = sys::optics_gfx_canvas_wait_dmabuf_acquire_opts {
            image: image.raw,
            acquire_sync_fd: acquire_fence.as_raw_fd(),
        };
        let result = unsafe { sys::optics_gfx_canvas_wait_dmabuf_acquire(self.raw, &opts) };
        Error::check(result)?;
        std::mem::forget(acquire_fence);
        Ok(())
    }
}
