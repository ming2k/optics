//! Frame recording.

use super::*;
use std::ffi::CStr;

/// A recording frame obtained from [`Surface::begin_frame`]. It borrows the
/// surface because the underlying C frame is stored inside that surface rather
/// than being independently refcounted.
///
/// The frame API uses typestate: submission consumes this value and returns a
/// [`SubmittedFrame`], which is the only type that can be presented. Duplicate
/// and out-of-order transitions therefore cannot be expressed through safe
/// Rust.
///
/// Dropping a recording cancels it. Offscreen and WebGPU surfaces may retry.
/// A Vulkan window must recover the acquired swapchain before drawing again.
#[must_use = "a frame must be submitted and then presented"]
pub struct Frame<'surface> {
    pub(crate) raw: *mut sys::optics_gfx_frame,
    pub(crate) surface: Option<&'surface Surface>,
}

impl Drop for Frame<'_> {
    fn drop(&mut self) {
        if self.surface.is_some() && !self.raw.is_null() {
            // SAFETY: the borrowed surface is live. A successful submit
            // transfers the slot to SubmittedFrame and clears this pointer.
            unsafe { sys::optics_gfx_frame_cancel(self.raw) };
        }
    }
}

impl<'surface> Frame<'surface> {
    /// Borrow a recording `optics_gfx_frame` managed by an external presenter
    /// (e.g. a render adapter's `prepare` callback). Dropping the view does
    /// not cancel the frame, and [`Self::submit`] rejects borrowed frames.
    ///
    /// # Safety
    /// `raw` must be a valid, non-null recording frame for the entire lifetime
    /// `'surface`, with no active pass and no concurrent mutable access.
    pub unsafe fn borrow_raw(raw: *mut sys::optics_gfx_frame) -> Frame<'surface> {
        Frame { raw, surface: None }
    }

    /// Records a bindless compute dispatch directly into this recording frame's
    /// command buffer (ADR-0242). Call outside an active render/canvas pass.
    #[cfg(optics_vulkan)]
    pub fn dispatch_compute(&self, dispatch: &ComputeDispatch<'_>) {
        // SAFETY: `self.raw` is a live recording frame; push data is copied synchronously.
        unsafe {
            let cmd = sys::optics_gfx_frame_vk_command_buffer(self.raw);
            let opts = sys::optics_gfx_compute_dispatch_opts {
                cmd,
                pipeline: dispatch.pipeline.as_raw(),
                push_constants: if dispatch.push_constants.is_empty() {
                    std::ptr::null()
                } else {
                    dispatch.push_constants.as_ptr().cast()
                },
                push_bytes: dispatch.push_constants.len() as u32,
                group_x: dispatch.groups[0],
                group_y: dispatch.groups[1],
                group_z: dispatch.groups[2],
            };
            sys::optics_gfx_compute_dispatch(&opts);
        }
    }
    /// Start a GPU command scope. Pair every call with [Self::timestamp_end],
    /// even on devices without timestamp support or when a scope is omitted.
    pub fn timestamp_begin(&self, label: &'static CStr) {
        // SAFETY: the frame is recording and the label outlives slot reuse.
        unsafe { sys::optics_gfx_frame_timestamp_begin(self.raw, label.as_ptr()) }
    }

    /// End the innermost command scope.
    pub fn timestamp_end(&self) {
        // SAFETY: the frame is recording. Unmatched ends are ignored by gfx.
        unsafe { sys::optics_gfx_frame_timestamp_end(self.raw) }
    }

    /// Visit completed labels and milliseconds from this slot's previous
    /// submission without allocating. A missing result has no duration.
    /// Associate metadata with [Self::index], independently of image index.
    pub fn collect_timestamps(&self, mut visit: impl FnMut(&CStr, f64)) -> Result<(), Error> {
        let mut results = [sys::optics_gfx_timestamp_result {
            label: std::ptr::null(),
            ms: 0.0,
        }; sys::OPTICS_GFX_MAX_TIMESTAMP_RESULTS as usize];
        let mut count = results.len() as u32;
        let opts = sys::optics_gfx_frame_collect_timestamps_opts {
            out: results.as_mut_ptr(),
            inout_count: &mut count,
        };
        // SAFETY: both output pointers remain live and count matches capacity.
        Error::check(unsafe { sys::optics_gfx_frame_collect_timestamps(self.raw, &opts) })?;
        let samples = results
            .get(..count as usize)
            .ok_or(Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_RANGE))?;
        for sample in samples {
            if !sample.label.is_null() {
                // SAFETY: safe marker APIs require static C strings and raw
                // callers must keep labels valid through collection.
                visit(unsafe { CStr::from_ptr(sample.label) }, sample.ms);
            }
        }
        Ok(())
    }

    /// Include the summed GPU time of graphics upload batches first recorded
    /// on this frame in its slot's timestamp results. Call before any uploads.
    pub fn timestamp_uploads(&self, label: &'static CStr) {
        // SAFETY: Frame is recording and the label survives slot reuse.
        unsafe { sys::optics_gfx_frame_timestamp_uploads(self.raw, label.as_ptr()) }
    }

    /// Copy this exact frame into immutable readback staging during submit.
    /// Later frames do not change the snapshot.
    pub fn request_readback(&mut self) -> Result<(), Error> {
        Error::check(unsafe { sys::optics_gfx_frame_request_readback(self.raw) })
    }

    /// Copy only `region` from this frame into tightly packed immutable
    /// readback staging. The Vulkan copy and later CPU normalization are both
    /// proportional to the selected extent; no full-surface intermediate is
    /// produced.
    pub fn request_readback_region(&mut self, region: ReadbackRegion) -> Result<(), Error> {
        let raw = region.raw();
        Error::check(unsafe { sys::optics_gfx_frame_request_readback_region(self.raw, &raw) })
    }

    /// Request a pollable GPU completion fd for this windowed submission.
    pub fn request_completion_fd(&mut self) -> Result<(), Error> {
        Error::check(unsafe { sys::optics_gfx_frame_request_completion_fd(self.raw) })
    }

    /// Submit recorded work to the GPU and advance to the submitted state.
    pub fn submit(mut self) -> Result<SubmittedFrame<'surface>, Error> {
        if self.surface.is_none() {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_STATE,
            ));
        }
        Error::check(unsafe { sys::optics_gfx_frame_submit(self.raw) })?;
        Ok(SubmittedFrame {
            raw: std::mem::replace(&mut self.raw, std::ptr::null_mut()),
            _surface: PhantomData,
        })
    }

    /// Frame-in-flight slot index. Resources written by the GPU should keep
    /// one instance per slot when the previous frame may still be executing.
    pub fn index(&self) -> u32 {
        unsafe { sys::optics_gfx_frame_index(self.raw) }
    }

    /// Swapchain image acquired for this frame, stable until present.
    ///
    /// Damage history and any content-preservation cache belong to this index,
    /// not to [`Self::index`]: the presentation engine may own more images than
    /// there are frames in flight, and the mapping from slot to image is not
    /// stable across frames. For offscreen surfaces this equals the slot.
    pub fn image_index(&self) -> u32 {
        unsafe { sys::optics_gfx_frame_image_index(self.raw) }
    }

    /// The exact pixels this recording frame must repaint, in physical surface
    /// pixels. `Damage::Full` means repaint the whole extent; `Damage::None`
    /// means the acquired image is already current (a capture/pacing frame).
    ///
    /// The scope is gfx's own answer, derived from the per-image epoch history
    /// and the damage passed to the begin call. Callers must not maintain a
    /// parallel per-image damage ledger.
    pub fn repaint_scope(&self) -> Result<Damage, Error> {
        let mut raw = [sys::optics_gfx_rect {
            x: 0.0,
            y: 0.0,
            w: 0.0,
            h: 0.0,
        }; sys::OPTICS_GFX_DAMAGE_CAPACITY as usize];
        let mut count = 0u32;
        let mut full = false;
        let opts = sys::optics_gfx_frame_repaint_scope_opts {
            out_rects: raw.as_mut_ptr(),
            capacity: raw.len() as u32,
            out_count: &mut count,
            out_full: &mut full,
        };
        Error::check(unsafe { sys::optics_gfx_frame_repaint_scope(self.raw, &opts) })?;
        Ok(Damage::from_raw(&raw, count, full))
    }

    /// Current extent of the surface this frame records into.
    pub fn surface_size(&self) -> (u32, u32) {
        if let Some(surface) = self.surface {
            surface.size()
        } else {
            let info = self.target_info();
            (info.width, info.height)
        }
    }

    /// What this frame records into (ADR-0200): the device-pixel extent and
    /// pixel format of its default colour attachment, read as one snapshot.
    /// `format` is what `optics_gfx_graphics_pipeline_desc.color_format` must
    /// name, and the extent is what a viewport is expressed in.
    pub fn target_info(&self) -> TargetInfo {
        let mut raw = sys::optics_gfx_frame_target_info::default();
        // SAFETY: `self.raw` is a live frame for `'surface`; the accessor only
        // writes the out struct.
        unsafe { sys::optics_gfx_frame_get_target_info(self.raw, &mut raw) };
        TargetInfo {
            width: raw.width,
            height: raw.height,
            format: Format::from_raw(raw.format),
        }
    }

    /// Begin a depth-tested render pass targeting this frame's surface.
    ///
    /// `depth` must be a depth target on the frame's device and match the
    /// surface extent. The target's previous contents
    /// are discarded and depth is cleared to 1.0. The returned guard ends the
    /// pass on drop.
    #[cfg(optics_vulkan)]
    pub fn begin_render_pass<'frame>(
        &'frame mut self,
        depth: &'frame Target,
        color: ColorLoad,
    ) -> Result<RenderPass<'frame, 'surface>, Error> {
        let info = self.target_info();
        self.begin_render_pass_raw(
            std::ptr::null_mut(),
            info.format,
            (info.width, info.height),
            depth,
            color,
        )
    }

    /// Begin a depth-tested render pass targeting a sampleable offscreen image.
    ///
    /// The color image and depth target must belong to the frame's device
    /// and have the same extent. The image
    /// is transitioned from sampleable to color-attachment layout for the
    /// pass and restored when the returned guard ends, so Canvas and image
    /// effects can consume it immediately afterward.
    #[cfg(optics_vulkan)]
    pub fn begin_image_render_pass<'frame>(
        &'frame mut self,
        target: &'frame Image,
        depth: &'frame Target,
        color: ColorLoad,
    ) -> Result<RenderPass<'frame, 'surface>, Error> {
        self.begin_render_pass_raw(target.raw, target.format(), target.size(), depth, color)
    }

    #[cfg(optics_vulkan)]
    fn begin_render_pass_raw<'frame>(
        &'frame mut self,
        target: *mut sys::optics_gfx_image,
        color_format: Format,
        (width, height): (u32, u32),
        depth: &'frame Target,
        color: ColorLoad,
    ) -> Result<RenderPass<'frame, 'surface>, Error> {
        // Validate both attachments before changing the color image layout.
        // A CPU target has no VkImageView and would silently disable depth.
        if depth.device != unsafe { sys::optics_gfx_frame_device(self.raw) }
            || depth.size() != (width, height)
        {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            ));
        }
        if unsafe { sys::optics_gfx_frame_has_active_pass(self.raw) } {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_STATE,
            ));
        }
        if !target.is_null() {
            Error::check(unsafe { sys::optics_gfx_frame_prepare_image_target(self.raw, target) })?;
        }
        let (load_op, clear_color) = match color {
            ColorLoad::Load => (
                sys::optics_gfx_load_op::OPTICS_GFX_LOAD_LOAD,
                [0.0, 0.0, 0.0, 0.0],
            ),
            ColorLoad::Clear(rgba) => (sys::optics_gfx_load_op::OPTICS_GFX_LOAD_CLEAR, rgba),
        };
        let color_attachment = sys::optics_gfx_pass_attachment {
            view: if target.is_null() {
                std::ptr::null_mut()
            } else {
                unsafe { sys::optics_gfx_image_vk_image_view(target) }
            },
            format: unsafe { sys::optics_gfx_format_to_vk(color_format.raw()) },
            load_op,
            store_op: sys::optics_gfx_store_op::OPTICS_GFX_STORE_STORE,
            clear_color: vec4(clear_color),
            ..Default::default()
        };
        let depth_attachment = sys::optics_gfx_pass_depth_attachment {
            view: unsafe { sys::optics_gfx_target_vk_view(depth.raw) },
            format: unsafe { sys::optics_gfx_format_to_vk(depth.format.raw()) },
            load_op: sys::optics_gfx_load_op::OPTICS_GFX_LOAD_CLEAR,
            store_op: sys::optics_gfx_store_op::OPTICS_GFX_STORE_DONT_CARE,
            clear_depth: 1.0,
            ..Default::default()
        };
        let pass = sys::optics_gfx_pass_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_PASS_DESC,
            color_attachment_count: 1,
            color_attachments: &color_attachment,
            depth: &depth_attachment,
            width,
            height,
            ..Default::default()
        };
        let vp = sys::optics_gfx_frame_set_viewport_opts {
            x: 0.0,
            y: 0.0,
            width: width as f32,
            height: height as f32,
            min_depth: 0.0,
            max_depth: 1.0,
        };
        let sc = sys::optics_gfx_frame_set_scissor_opts {
            x: 0,
            y: 0,
            width,
            height,
        };
        unsafe {
            sys::optics_gfx_frame_prepare_target(self.raw, depth.raw);
            sys::optics_gfx_frame_begin_pass(self.raw, &pass);
            // With valid attachments at a pass boundary, the remaining
            // failure is allocation of the frame's resource tracking list.
            if !sys::optics_gfx_frame_has_active_pass(self.raw) {
                return Err(Error(
                    sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                ));
            }
            sys::optics_gfx_frame_set_viewport(self.raw, &vp);
            sys::optics_gfx_frame_set_scissor(self.raw, &sc);
        }
        Ok(RenderPass {
            frame: self,
            active: true,
            target,
        })
    }

    /// The underlying raw `optics_gfx_frame` pointer. Borrowed; the `Frame`
    /// retains ownership.
    pub fn as_raw(&self) -> *mut sys::optics_gfx_frame {
        self.raw
    }
}

/// What a recording frame renders into, as reported by
/// [`Frame::target_info`].
///
/// `width`/`height` are device pixels: on a HiDPI surface they are the logical
/// size multiplied by the scale, which is what a viewport expects.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TargetInfo {
    pub width: u32,
    pub height: u32,
    pub format: Format,
}

/// How a render pass treats the existing surface color.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum ColorLoad {
    /// Preserve color recorded by an earlier pass in the same frame.
    Load,
    /// Clear the surface to linear RGBA before drawing.
    Clear([f32; 4]),
}

/// Active depth-tested render pass. Dropping the guard ends the pass.
#[cfg(optics_vulkan)]
pub struct RenderPass<'frame, 'surface> {
    pub(crate) frame: &'frame mut Frame<'surface>,
    pub(crate) active: bool,
    pub(crate) target: *mut sys::optics_gfx_image,
}

#[cfg(optics_vulkan)]
impl RenderPass<'_, '_> {
    /// Raw frame pointer for custom Vulkan/RHI drawing inside this pass.
    pub fn as_raw(&self) -> *mut sys::optics_gfx_frame {
        self.frame.raw
    }

    /// End the pass explicitly. Dropping the guard has the same effect.
    pub fn end(mut self) {
        self.finish();
    }

    fn finish(&mut self) {
        if !self.active {
            return;
        }
        unsafe {
            sys::optics_gfx_frame_end_pass(self.frame.raw);
            if !self.target.is_null() {
                let _ = sys::optics_gfx_frame_finish_image_target(self.frame.raw, self.target);
            }
        }
        self.active = false;
    }
}

#[cfg(optics_vulkan)]
impl Drop for RenderPass<'_, '_> {
    fn drop(&mut self) {
        self.finish();
    }
}
