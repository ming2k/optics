//! Images.

use super::*;

pub(crate) fn image_data_len(width: u32, height: u32, format: Format) -> Result<usize, Error> {
    let bytes_per_pixel = match format {
        Format::R8Unorm => 1usize,
        Format::Rgba8Unorm | Format::Bgra8Unorm | Format::Rgba8Srgb | Format::Bgra8Srgb => 4usize,
        Format::Rgba16Sfloat => 8usize,  // ADR-0069 working space
        Format::Rgba32Sfloat => 16usize, // ADR-0242 float32 LUT & scientific textures
        _ => return Err(Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_UNSUPPORTED)),
    };
    (width as usize)
        .checked_mul(height as usize)
        .and_then(|pixels| pixels.checked_mul(bytes_per_pixel))
        .ok_or(Error(sys::optics_gfx_result::OPTICS_GFX_ERROR_OUT_OF_RANGE))
}

/// A GPU texture sampled by the canvas. Refcounted in C; this handle owns one
/// reference.
pub struct Image {
    pub(crate) raw: *mut sys::optics_gfx_image,
}

/// Color-space tag for [`Image::from_bytes_with_color_space`]
/// (ADR-0069/0070). Tagging changes how texels are decoded into the
/// working space — it never re-encodes the stored pixels. Untagged images
/// keep the format-derived default: 8-bit formats are sRGB,
/// `RGBA16_SFLOAT` is working-space linear.
#[derive(Debug, Default, Clone, Copy)]
pub struct ImageColorSpace<'a> {
    /// Parametric content tag (e.g. a Display P3 texture).
    pub space: Option<ColorSpace>,
    /// ICC profile tag; takes precedence over `space`. A
    /// parametric-extractable profile behaves like `space`; a LUT-only
    /// profile is baked into a 3D LUT at creation and sampled by the
    /// canvas image pipeline.
    pub icc: Option<&'a IccProfile>,
}

impl Image {
    /// Create a color image for an offscreen Canvas or scene attachment. Its
    /// initial contents are undefined; finishing its first target pass makes
    /// it sampleable.
    pub fn render_target(
        device: &Device,
        width: u32,
        height: u32,
        format: Format,
    ) -> Result<Image, Error> {
        let desc = sys::optics_gfx_image_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_DESC,
            width,
            height,
            format: format.raw(),
            usage: sys::optics_gfx_image_usage::OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET,
            ..unsafe { std::mem::zeroed() }
        };
        let mut out = std::ptr::null_mut();
        Error::check(unsafe { sys::optics_gfx_image_create(device.raw, &desc, &mut out) })?;
        Ok(Image { raw: out })
    }

    /// Create a compute-writable GPU image registered in both the sampled and
    /// storage bindless heaps in `GENERAL` layout (ADR-0242).
    #[cfg(optics_vulkan)]
    pub fn compute_writable(
        device: &Device,
        width: u32,
        height: u32,
        format: Format,
    ) -> Result<Image, Error> {
        let desc = sys::optics_gfx_image_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_DESC,
            width,
            height,
            format: format.raw(),
            usage: sys::optics_gfx_image_usage::OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE,
            ..unsafe { std::mem::zeroed() }
        };
        let mut out = std::ptr::null_mut();
        Error::check(unsafe { sys::optics_gfx_image_create(device.raw, &desc, &mut out) })?;
        Ok(Image { raw: out })
    }

    /// Packed bindless handle for sampling this image in shaders (`set = 0, binding = 0`).
    #[cfg(optics_vulkan)]
    #[must_use]
    pub fn bindless_handle(&self) -> u32 {
        unsafe { sys::optics_gfx_image_bindless_handle(self.raw) }
    }

    /// Packed bindless handle for compute storage writes (`set = 0, binding = 1`).
    #[cfg(optics_vulkan)]
    #[must_use]
    pub fn bindless_storage_handle(&self) -> u32 {
        unsafe { sys::optics_gfx_image_bindless_storage_handle(self.raw) }
    }

    /// Create an image from tightly packed pixel data. `data` must be exactly
    /// `width * height * bytes_per_pixel(format)` bytes; the pixel bytes are
    /// copied before this returns and may be freed immediately. The upload
    /// itself is deferred: it is ordered before any later work on the same
    /// queue, so the image is safe to draw with right away.
    pub fn from_bytes(
        device: &Device,
        width: u32,
        height: u32,
        format: Format,
        data: &[u8],
    ) -> Result<Image, Error> {
        Self::from_bytes_with_color_space(
            device,
            width,
            height,
            format,
            data,
            ImageColorSpace::default(),
        )
    }

    /// Like [`Image::from_bytes`], but tags the content's color space
    /// through a `optics_gfx_image_color_space_desc` extension. The tag is read
    /// only during creation.
    pub fn from_bytes_with_color_space(
        device: &Device,
        width: u32,
        height: u32,
        format: Format,
        data: &[u8],
        color_space: ImageColorSpace<'_>,
    ) -> Result<Image, Error> {
        let expected = image_data_len(width, height, format)?;
        if data.len() != expected {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            ));
        }

        let raw_space = color_space.space.map(|s| s.as_raw());
        let extension = sys::optics_gfx_image_color_space_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_COLOR_SPACE_DESC,
            next: std::ptr::null(),
            space: raw_space
                .as_ref()
                .map(|s| s as *const sys::optics_gfx_color_space)
                .unwrap_or(std::ptr::null()),
            icc: color_space
                .icc
                .map(|p| p.as_raw() as *const sys::optics_gfx_icc_profile)
                .unwrap_or(std::ptr::null()),
        };
        let desc = sys::optics_gfx_image_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_DESC,
            next: if raw_space.is_some() || color_space.icc.is_some() {
                &extension as *const _ as *const std::os::raw::c_void
            } else {
                std::ptr::null()
            },
            width,
            height,
            format: format.raw(),
            initial_data: data.as_ptr() as *const std::os::raw::c_void,
            usage: sys::optics_gfx_image_usage::OPTICS_GFX_IMAGE_USAGE_SAMPLED,
        };
        let mut out: *mut sys::optics_gfx_image = std::ptr::null_mut();
        // SAFETY: desc is fully initialized; the extension and raw_space
        // outlive this call.
        Error::check(unsafe { sys::optics_gfx_image_create(device.raw, &desc, &mut out) })?;
        Ok(Image { raw: out })
    }

    /// Raw `optics_gfx_image` pointer. For passing the texture to a consumer that
    /// lives in a separate binding crate where the
    /// `optics_gfx_image` typedef is bindgen-generated independently.
    pub fn as_raw(&self) -> *mut sys::optics_gfx_image {
        self.raw
    }

    pub fn size(&self) -> (u32, u32) {
        unsafe {
            (
                sys::optics_gfx_image_width(self.raw),
                sys::optics_gfx_image_height(self.raw),
            )
        }
    }

    pub fn format(&self) -> Format {
        Format::from_raw(unsafe { sys::optics_gfx_image_format(self.raw) })
    }

    /// Content bytes described by extent and format (ADR-0090 accounting).
    pub fn size_bytes(&self) -> usize {
        unsafe { sys::optics_gfx_image_size_bytes(self.raw) }
    }

    /// Publish an immutable snapshot handle. The original may then be updated;
    /// copy-on-write keeps this snapshot on its captured pixels.
    pub fn snapshot(&self) -> Result<Image, Error> {
        let mut out = std::ptr::null_mut();
        Error::check(unsafe { sys::optics_gfx_image_snapshot(self.raw, &mut out) })?;
        Ok(Image { raw: out })
    }
}

impl Image {
    /// Import a Linux dma-buf as a sampled image (zero-copy). The device must
    /// have been created with [`DeviceFeatures::DMABUF`] (see
    /// [`dmabuf_supported`]). Every descriptor in `desc` is consumed: gfx
    /// closes them on success, and they drop (close) on error.
    ///
    /// # Safety
    /// Each plane fd must be a dma-buf whose contents match the width, height,
    /// format, modifier, offset and stride given, and `acquire_sync_fd` must be
    /// a sync_file for the producer's write.
    #[cfg(unix)]
    pub unsafe fn import_dmabuf(device: &Device, desc: DmabufImage<'_>) -> Result<Image, Error> {
        unsafe { Self::import_dmabuf_with_representation(device, desc, None) }
    }

    /// Import a DMA-BUF with optional explicit NV12/P010 representation.
    /// When absent, use limited range and infer the matrix from the primaries.
    ///
    /// # Safety
    /// The same descriptor and fence requirements as [`Self::import_dmabuf`] apply.
    #[cfg(unix)]
    pub unsafe fn import_dmabuf_with_representation(
        device: &Device,
        desc: DmabufImage<'_>,
        representation: Option<YcbcrRepresentation>,
    ) -> Result<Image, Error> {
        if desc.planes.is_empty() || desc.planes.len() > sys::OPTICS_GFX_DMABUF_MAX_PLANES as usize
        {
            return Err(Error::from_raw(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            ));
        }
        let raw_space = desc.color_space.space.map(|s| s.as_raw());
        let color_extension = sys::optics_gfx_image_color_space_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_COLOR_SPACE_DESC,
            next: std::ptr::null(),
            space: raw_space
                .as_ref()
                .map(|s| s as *const sys::optics_gfx_color_space)
                .unwrap_or(std::ptr::null()),
            icc: desc
                .color_space
                .icc
                .map(|p| p.as_raw() as *const sys::optics_gfx_icc_profile)
                .unwrap_or(std::ptr::null()),
        };
        let tagged = raw_space.is_some() || desc.color_space.icc.is_some();
        let color = if tagged {
            std::ptr::from_ref(&color_extension).cast()
        } else {
            std::ptr::null()
        };
        let video = representation.map(|rep| {
            use sys::optics_gfx_ycbcr_matrix::*;
            sys::optics_gfx_image_ycbcr_desc {
                type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_IMAGE_YCBCR_DESC,
                next: color,
                matrix: match rep.matrix {
                    YcbcrMatrix::Bt601 => OPTICS_GFX_YCBCR_BT601,
                    YcbcrMatrix::Bt709 => OPTICS_GFX_YCBCR_BT709,
                    YcbcrMatrix::Bt2020 => OPTICS_GFX_YCBCR_BT2020,
                },
                full_range: rep.full_range,
            }
        });
        let mut raw = sys::optics_gfx_dmabuf_image_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC,
            next: video
                .as_ref()
                .map_or(color, |v| std::ptr::from_ref(v).cast()),
            width: desc.width,
            height: desc.height,
            format: desc.format.raw(),
            modifier: desc.modifier,
            plane_count: desc.planes.len() as u32,
            ownership: match desc.ownership {
                DmabufOwnership::Borrowed => {
                    sys::optics_gfx_dmabuf_ownership::OPTICS_GFX_DMABUF_OWNERSHIP_BORROWED
                }
                DmabufOwnership::Exclusive => {
                    sys::optics_gfx_dmabuf_ownership::OPTICS_GFX_DMABUF_OWNERSHIP_EXCLUSIVE
                }
            },
            // SAFETY: the bindgen descriptor is a C POD type; zero is the
            // documented default for the fields not initialized above.
            ..unsafe { std::mem::zeroed() }
        };
        for (slot, plane) in raw.planes.iter_mut().zip(&desc.planes) {
            *slot = sys::optics_gfx_dmabuf_plane {
                fd: plane.fd.as_raw_fd(),
                offset: plane.offset,
                stride: plane.stride,
            };
        }
        if let Some(fence) = &desc.acquire_sync_fd {
            raw.has_acquire_sync_fd = true;
            raw.acquire_sync_fd = fence.as_raw_fd();
        }
        let mut out: *mut sys::optics_gfx_image = std::ptr::null_mut();
        // SAFETY: the caller guarantees the descriptors match the metadata;
        // `color_extension` and `raw_space` outlive the call.
        Error::check(unsafe { sys::optics_gfx_image_import_dmabuf(device.raw, &raw, &mut out) })?;
        // gfx owns and has closed every descriptor now; release them without a
        // second close.
        for plane in desc.planes {
            let _ = plane.fd.into_raw_fd();
        }
        if let Some(fence) = desc.acquire_sync_fd {
            let _ = fence.into_raw_fd();
        }
        Ok(Image { raw: out })
    }

    /// Replace a sub-rectangle of this image's contents with `data`.
    ///
    /// `data` must hold at least `w * h * bytes_per_pixel` bytes in the
    /// image's native format (typically BGRA8 = 4 bytes/pixel). The
    /// sub-rect `(x, y, w, h)` must be inside the image's bounds. Used by
    /// compositors that track per-commit damage and want to avoid
    /// re-uploading the whole texture on small updates.
    pub fn update_region(&self, x: u32, y: u32, w: u32, h: u32, data: &[u8]) -> Result<(), Error> {
        self.update_region_strided(x, y, w, h, 0, data)
    }

    /// [`Image::update_region`] for source rows wider than the region:
    /// row `i` of `data` starts at `i * row_bytes`.
    ///
    /// `row_bytes` must be at least `w * bytes_per_pixel`; the buffer must
    /// hold at least `(h - 1) * row_bytes + w * bpp` bytes (larger buffers
    /// are fine — trailing bytes are ignored).
    pub fn update_region_strided(
        &self,
        x: u32,
        y: u32,
        w: u32,
        h: u32,
        row_bytes: usize,
        data: &[u8],
    ) -> Result<(), Error> {
        self.update((x, y, w, h), row_bytes, data, false)
    }

    /// Upload straight (non-premultiplied) RGBA8 pixels, premultiplying
    /// during the upload with the exact integer math of
    /// premultiplied alpha — `(c * a + 127) / 255` and the
    /// `a == 255` / `a == 0` fast paths.
    ///
    /// The canvas samples premultiplied texels, so this is the correct
    /// entry point whenever the source buffer holds straight alpha (the
    /// common case for editor framebuffers): callers never replicate the
    /// premultiply convention themselves. Row `i` of `data` starts at
    /// `i * row_bytes` (pass `w * 4` for a packed buffer, or `0` — both
    /// mean packed).
    pub fn update_region_premultiply(
        &self,
        x: u32,
        y: u32,
        w: u32,
        h: u32,
        row_bytes: usize,
        data: &[u8],
    ) -> Result<(), Error> {
        self.update((x, y, w, h), row_bytes, data, true)
    }

    fn update(
        &self,
        (x, y, width, height): (u32, u32, u32, u32),
        row_bytes: usize,
        data: &[u8],
        premultiply: bool,
    ) -> Result<(), Error> {
        let opts = sys::optics_gfx_image_update_region_opts {
            x,
            y,
            width,
            height,
            data: data.as_ptr().cast(),
            row_bytes,
            bytes: data.len(),
            premultiply,
        };
        // SAFETY: C checks the byte count and copies from this live slice.
        Error::check(unsafe { sys::optics_gfx_image_update_region(self.raw, &opts) })
    }
    /// Retain an additional host reference to this GPU image (zero pixel copies).
    #[must_use]
    pub fn retain(&self) -> Self {
        let raw = unsafe { sys::optics_gfx_image_retain(self.raw) };
        Self { raw }
    }
}

impl Clone for Image {
    fn clone(&self) -> Self {
        self.retain()
    }
}

impl Drop for Image {
    fn drop(&mut self) {
        unsafe { sys::optics_gfx_image_release(self.raw) };
    }
}

/// A host-cached (when available), reusable source for full and partial image
/// uploads. Non-coherent mappings are flushed automatically on upload. A
/// submission keeps the mapping readable but temporarily prevents further CPU
/// writes.
pub struct UploadBuffer {
    raw: *mut sys::optics_gfx_upload_buffer,
    bytes: usize,
}

impl UploadBuffer {
    /// Acquire zeroed storage. The device is retained through release.
    pub fn new(device: &Device, bytes: usize) -> Result<Self, Error> {
        if bytes == 0 || bytes > isize::MAX as usize {
            return Err(Error(
                sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            ));
        }
        let mut raw = std::ptr::null_mut();
        let opts = sys::optics_gfx_upload_buffer_opts { bytes };
        // SAFETY: both pointers outlive the call. Success transfers one owner.
        Error::check(unsafe {
            sys::optics_gfx_upload_buffer_acquire(device.raw, &opts, &mut raw)
        })?;
        Ok(Self { raw, bytes })
    }

    /// Borrow the initialized bytes, including while a GPU copy reads them.
    pub fn as_bytes(&self) -> &[u8] {
        // SAFETY: the owner holds the mapping and the GPU only reads it.
        unsafe {
            std::slice::from_raw_parts(
                sys::optics_gfx_upload_buffer_data(self.raw).cast(),
                self.bytes,
            )
        }
    }

    /// Return None while a pending batch still references these bytes.
    pub fn try_write(&mut self) -> Option<&mut [u8]> {
        // SAFETY: the exclusive borrow excludes host readers and new uploads.
        // The native poll returns null until all GPU reads have retired.
        let data = unsafe { sys::optics_gfx_upload_buffer_try_write(self.raw) };
        if data.is_null() {
            return None;
        }
        // SAFETY: the writable mapping spans the original allocation.
        Some(unsafe { std::slice::from_raw_parts_mut(data.cast(), self.bytes) })
    }

    /// Copy the requested rectangle from a complete tightly packed snapshot.
    pub fn upload_to(&self, image: &Image, region: (u32, u32, u32, u32)) -> Result<(), Error> {
        let (x, y, width, height) = region;
        let region = sys::optics_gfx_image_upload_region {
            x,
            y,
            width,
            height,
        };
        // SAFETY: both handles are live. Native code retains the source for
        // the duration of any asynchronous transfer.
        Error::check(unsafe { sys::optics_gfx_image_upload(image.raw, self.raw, &region) })
    }
}

impl Drop for UploadBuffer {
    fn drop(&mut self) {
        // SAFETY: this handle owns exactly one host reference.
        unsafe { sys::optics_gfx_upload_buffer_release(self.raw) }
    }
}
