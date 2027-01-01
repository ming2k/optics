//! Synchronous storage-buffer compute with one in/out buffer.
use super::{Device, Error, sys};

/// A reusable shader pipeline and its fixed-size GPU and staging buffers.
/// The native kernel retains the device and serializes work with presentation.
pub struct StorageKernel {
    raw: *mut sys::optics_gfx_storage_kernel,
}

impl StorageKernel {
    /// Whether this device supports DXIL kernels with one raw UAV.
    #[must_use]
    pub fn supports_dxil(device: &Device) -> bool {
        // SAFETY: device remains live throughout the query.
        unsafe {
            sys::optics_gfx_storage_kernel_supported(
                device.as_raw(),
                sys::optics_gfx_kernel_format::OPTICS_GFX_KERNEL_DXIL,
            )
        }
    }

    /// Create a kernel from trusted offline-compiled DXIL. Bind one
    /// `RWByteAddressBuffer` to `u0` in space zero. Use bounds checks in
    /// the shader and keep the number of words constant across dispatches.
    ///
    /// # Safety
    ///
    /// The shader must be an offline-validated compute program for this
    /// binding layout and must guard accesses for partial workgroups.
    pub unsafe fn from_dxil(
        device: &Device,
        dxil: &[u8],
        word_count: usize,
    ) -> Result<Self, Error> {
        let desc = sys::optics_gfx_storage_kernel_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_STORAGE_KERNEL_DESC,
            next: std::ptr::null(),
            format: sys::optics_gfx_kernel_format::OPTICS_GFX_KERNEL_DXIL,
            code: dxil.as_ptr(),
            code_bytes: dxil.len(),
            word_count,
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: descriptor and bytes are borrowed only until creation returns.
        Error::check(unsafe {
            sys::optics_gfx_storage_kernel_create(device.as_raw(), &desc, &mut raw)
        })?;
        Ok(Self { raw })
    }

    /// Replace the buffer contents after the GPU fence signals. Each
    /// dimension counts thread groups, not individual invocations.
    /// Direct3D waits for completion or device removal with no wall-clock
    /// deadline. The device queue is unavailable to presentation meanwhile.
    pub fn dispatch(&mut self, words: &mut [u32], groups: [u32; 3]) -> Result<(), Error> {
        let opts = sys::optics_gfx_storage_dispatch_opts {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_STORAGE_DISPATCH_OPTS,
            next: std::ptr::null(),
            words: words.as_mut_ptr(),
            word_count: words.len(),
            groups,
        };
        // SAFETY: the call synchronously reads and writes the exclusive slice.
        Error::check(unsafe { sys::optics_gfx_storage_kernel_dispatch(self.raw, &opts) })
    }
}

impl Drop for StorageKernel {
    fn drop(&mut self) {
        // SAFETY: only this wrapper owns the returned handle.
        unsafe { sys::optics_gfx_storage_kernel_release(self.raw) }
    }
}
