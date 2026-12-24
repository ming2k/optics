//! dma-buf capability queries.

use super::*;

/// Whether `device` supports dma-buf import (was created with the required
/// Vulkan extensions). A compositor checks this before advertising
/// `zwp_linux_dmabuf_v1` to clients.
pub fn dmabuf_supported(device: &Device) -> bool {
    unsafe { sys::optics_gfx_dmabuf_supported(device.raw) }
}

/// Whether this device can import/export Linux sync_file fences alongside
/// dma-bufs through `VK_KHR_external_semaphore_fd`.
pub fn dmabuf_sync_supported(device: &Device) -> bool {
    unsafe { sys::optics_gfx_dmabuf_sync_supported(device.raw) }
}

/// The DRM format modifiers (1..=4 planes) a buffer of `format` may use to be
/// both sampleable by this device and importable as external dma-buf memory —
/// the set a compositor should advertise alongside the matching fourcc through
/// `zwp_linux_dmabuf_v1` so clients allocate GPU-optimal (tiled/compressed)
/// layouts instead of falling back to `DRM_FORMAT_MOD_LINEAR`.
///
/// Returns the modifiers on success. An unsupported format yields an empty
/// `Vec`; callers must omit it rather than synthesize an unreported fallback.
pub fn dmabuf_format_modifiers(device: &Device, format: Format) -> Vec<u64> {
    // Two-pass: probe the required length with count 0, then allocate and fill.
    let mut count: u32 = 0;
    let probe_opts = sys::optics_gfx_dmabuf_format_modifiers_opts {
        format: format.raw(),
        out_modifiers: std::ptr::null_mut(),
        inout_count: &mut count,
    };
    let rc = unsafe { sys::optics_gfx_dmabuf_format_modifiers(device.raw, &probe_opts) };
    // OPTICS_GFX_OK with count 0 (no qualifiers, or device lacks dma-buf) is the
    // common "nothing to advertise" path. An unsupported format is also mapped
    // to empty here so the caller's format loop is uniform.
    if rc != sys::optics_gfx_result::OPTICS_GFX_OK
        && rc != sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT
    {
        return Vec::new();
    }
    if count == 0 {
        return Vec::new();
    }
    let mut mods = vec![0u64; count as usize];
    let fill_opts = sys::optics_gfx_dmabuf_format_modifiers_opts {
        format: format.raw(),
        out_modifiers: mods.as_mut_ptr(),
        inout_count: &mut count,
    };
    let rc = unsafe { sys::optics_gfx_dmabuf_format_modifiers(device.raw, &fill_opts) };
    if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
        return Vec::new();
    }
    mods.truncate(count as usize);
    mods
}

/// Who may reuse a dma-buf after its acquire fence; mirrors
/// `optics_gfx_dmabuf_ownership`.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub enum DmabufOwnership {
    /// The producer may reuse the buffer once the acquire fence retires. The
    /// image cannot be snapshotted into a retained display list.
    #[default]
    Borrowed,
    /// The producer transferred the buffer for the image's lifetime, so it may
    /// be snapshotted and retained across frames.
    Exclusive,
}

/// One plane of a dma-buf. Planes in one buffer may repeat the same fd.
#[cfg(unix)]
#[derive(Debug)]
pub struct DmabufPlane {
    pub fd: OwnedFd,
    pub offset: u32,
    pub stride: u32,
}

/// Everything [`Image::import_dmabuf`] needs, mirroring
/// `optics_gfx_dmabuf_image_desc`. Every descriptor is owned: on success gfx
/// consumes and closes them, on error they drop (close) here, so neither side
/// can leak or double-close. A caller that must keep its own descriptor open
/// passes a duplicate (`BorrowedFd::try_clone_to_owned`).
#[cfg(unix)]
#[derive(Debug)]
pub struct DmabufImage<'a> {
    pub width: u32,
    pub height: u32,
    /// The format matching the fourcc; [`Format::Nv12`] and [`Format::P010`]
    /// take two planes (luma, interleaved CbCr).
    pub format: Format,
    /// DRM format modifier.
    pub modifier: u64,
    /// 1..=4 planes.
    pub planes: Vec<DmabufPlane>,
    /// Linux `sync_file` to wait before the image is sampled; requires
    /// [`DeviceFeatures::DMABUF_SYNC_FILE`].
    pub acquire_sync_fd: Option<OwnedFd>,
    pub ownership: DmabufOwnership,
    /// Content colour space (ADR-0069/0070); for a YCbCr import its primaries
    /// select the fallback matrix when no explicit representation is supplied.
    pub color_space: ImageColorSpace<'a>,
}

/// Matrix converting YCbCr samples into encoded RGB before color management.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum YcbcrMatrix {
    Bt601,
    Bt709,
    /// BT.2020 non-constant luminance.
    Bt2020,
}

/// Explicit representation of a planar video buffer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct YcbcrRepresentation {
    pub matrix: YcbcrMatrix,
    pub full_range: bool,
}
