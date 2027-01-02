//! Safe RAII bindings for Optics bindless compute pipelines and GPU storage buffers (ADR-0242).

use super::*;

/// Sentinel packed handle representing an unregistered bindless slot (`OPTICS_GFX_BINDLESS_INVALID`).
pub const BINDLESS_INVALID: u32 = u32::MAX;

/// Bitmask of intended GPU buffer usages (mirrors `optics_gfx_buffer_usage`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct BufferUsage(u32);

impl BufferUsage {
    pub const VERTEX: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_VERTEX as u32);
    pub const INDEX: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_INDEX as u32);
    pub const UNIFORM: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_UNIFORM as u32);
    pub const STORAGE: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_STORAGE as u32);
    pub const TRANSFER_SRC: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_TRANSFER_SRC as u32);
    pub const TRANSFER_DST: Self =
        Self(sys::optics_gfx_buffer_usage::OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST as u32);

    #[must_use]
    pub const fn bits(self) -> u32 {
        self.0
    }
}

impl std::ops::BitOr for BufferUsage {
    type Output = Self;

    fn bitor(self, rhs: Self) -> Self::Output {
        Self(self.0 | rhs.0)
    }
}

/// Memory residency policy for [`Buffer`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BufferLocation {
    GpuLocal,
    HostVisible,
    /// Host-visible, coherent, and CPU-cached memory for fast GPU-to-CPU readback (ADR-0242).
    HostCached,
}

/// Refcounted GPU buffer with optional persistent host mapping and bindless storage registration.
pub struct Buffer {
    raw: *mut sys::optics_gfx_buffer,
    device: *mut sys::optics_gfx_device,
    bindless_storage: u32,
}

// SAFETY: `optics_gfx_buffer` is thread-safe for concurrent reads and retired through the device.
unsafe impl Send for Buffer {}

impl Buffer {
    /// Allocates a new GPU buffer on `device`.
    pub fn new(
        device: &Device,
        size: usize,
        usage: BufferUsage,
        location: BufferLocation,
        initial_data: Option<&[u8]>,
        device_address: bool,
    ) -> Result<Self, Error> {
        if let Some(bytes) = initial_data {
            if bytes.len() < size {
                return Err(Error(
                    sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                ));
            }
        }
        let desc = sys::optics_gfx_buffer_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_BUFFER_DESC,
            next: std::ptr::null(),
            size,
            usage: usage.bits(),
            location: match location {
                BufferLocation::GpuLocal => {
                    sys::optics_gfx_buffer_location::OPTICS_GFX_BUFFER_GPU_LOCAL
                }
                BufferLocation::HostVisible => {
                    sys::optics_gfx_buffer_location::OPTICS_GFX_BUFFER_HOST_VISIBLE
                }
                BufferLocation::HostCached => {
                    sys::optics_gfx_buffer_location::OPTICS_GFX_BUFFER_HOST_CACHED
                }
            },
            device_address,
            initial_data: initial_data.map_or(std::ptr::null(), |b| b.as_ptr().cast()),
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: `desc` and `initial_data` (if any) outlive the creation call.
        Error::check(unsafe { sys::optics_gfx_buffer_create(device.raw, &desc, &mut raw) })?;
        // Retain a device reference so bindless retirement on drop is always valid.
        let dev = unsafe { sys::optics_gfx_device_retain(device.raw) };
        Ok(Self {
            raw,
            device: dev,
            bindless_storage: BINDLESS_INVALID,
        })
    }

    /// Allocates a persistently-mapped host-visible storage buffer and registers it in the
    /// device-wide bindless heap (`set = 0, binding = 3`).
    pub fn host_visible_storage(device: &Device, size: usize) -> Result<Self, Error> {
        let mut buf = Self::new(
            device,
            size,
            BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC | BufferUsage::TRANSFER_DST,
            BufferLocation::HostVisible,
            None,
            false,
        )?;
        buf.register_bindless_storage()?;
        Ok(buf)
    }

    /// Allocates a device-local VRAM storage buffer registered in the bindless heap (`binding 3`)
    /// for high-bandwidth GPU compute writes (pair with [`Self::copy_from`] into a
    /// [`Self::host_readback_storage`] buffer for fast DMA readback, ADR-0242).
    pub fn gpu_local_storage(device: &Device, size: usize) -> Result<Self, Error> {
        let mut buf = Self::new(
            device,
            size,
            BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC | BufferUsage::TRANSFER_DST,
            BufferLocation::GpuLocal,
            None,
            false,
        )?;
        buf.register_bindless_storage()?;
        Ok(buf)
    }

    /// Synchronously DMA-copies `bytes` from `src` into `self` on the shared GPU device,
    /// waiting for completion so CPU reads from `self.mapped_bytes()` observe exact results.
    pub fn copy_from(&mut self, src: &Self, bytes: usize) -> Result<(), Error> {
        // SAFETY: both buffers are live and owned for the duration of the synchronous copy.
        Error::check(unsafe { sys::optics_gfx_buffer_copy_sync(self.raw, src.raw, bytes) })
    }

    /// Allocates a CPU-cached host-visible coherent storage buffer registered in the bindless
    /// heap (`set = 0, binding = 3`) for high-throughput GPU-to-CPU readback (ADR-0242).
    pub fn host_readback_storage(device: &Device, size: usize) -> Result<Self, Error> {
        let mut buf = Self::new(
            device,
            size,
            BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC | BufferUsage::TRANSFER_DST,
            BufferLocation::HostCached,
            None,
            false,
        )?;
        buf.register_bindless_storage()?;
        Ok(buf)
    }

    /// Registers the entire buffer in the device-wide bindless storage buffer array (`binding 3`).
    /// Idempotent if already registered.
    pub fn register_bindless_storage(&mut self) -> Result<u32, Error> {
        if self.bindless_storage != BINDLESS_INVALID {
            return Ok(self.bindless_storage);
        }
        let desc = sys::optics_gfx_bindless_storage_buffer_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
            next: std::ptr::null(),
            buffer: self.raw,
            offset: 0,
            range: u64::MAX, // VK_WHOLE_SIZE
        };
        let mut handle = BINDLESS_INVALID;
        // SAFETY: `self.raw` and `self.device` are live and owned by `self`.
        Error::check(unsafe {
            sys::optics_gfx_bindless_register_storage_buffer(self.device, &desc, &mut handle)
        })?;
        self.bindless_storage = handle;
        Ok(handle)
    }

    /// Packed bindless handle for `set = 0, binding = 3`, or `OPTICS_GFX_BINDLESS_INVALID`.
    #[must_use]
    pub fn bindless_storage_handle(&self) -> u32 {
        self.bindless_storage
    }

    #[must_use]
    pub fn size(&self) -> usize {
        unsafe { sys::optics_gfx_buffer_size(self.raw) }
    }

    #[must_use]
    pub fn device_address(&self) -> u64 {
        unsafe { sys::optics_gfx_buffer_device_address(self.raw) }
    }

    /// Host-visible coherent read view. Call only when no GPU writes to this buffer are in flight.
    #[must_use]
    pub fn mapped_bytes(&self) -> Option<&[u8]> {
        let ptr = unsafe { sys::optics_gfx_buffer_mapped(self.raw) };
        if ptr.is_null() {
            return None;
        }
        let len = self.size();
        // SAFETY: `ptr` is persistently mapped for `len` bytes while `self` is alive.
        Some(unsafe { std::slice::from_raw_parts(ptr.cast::<u8>(), len) })
    }

    /// Host-visible coherent write view. Call only when no GPU reads/writes to this buffer are in flight.
    #[must_use]
    pub fn mapped_bytes_mut(&mut self) -> Option<&mut [u8]> {
        let ptr = unsafe { sys::optics_gfx_buffer_mapped(self.raw) };
        if ptr.is_null() {
            return None;
        }
        let len = self.size();
        // SAFETY: `&mut self` guarantees exclusive host access to the coherent mapping.
        Some(unsafe { std::slice::from_raw_parts_mut(ptr.cast::<u8>(), len) })
    }
}

impl Drop for Buffer {
    fn drop(&mut self) {
        unsafe {
            if self.bindless_storage != BINDLESS_INVALID {
                sys::optics_gfx_bindless_retire(self.device, self.bindless_storage);
            }
            sys::optics_gfx_buffer_release(self.raw);
            sys::optics_gfx_device_release(self.device);
        }
    }
}

/// Reusable Vulkan 1.3 bindless compute pipeline compiled from SPIR-V words (ADR-0242).
pub struct ComputePipeline {
    raw: *mut sys::optics_gfx_compute_pipeline,
}

// SAFETY: `optics_gfx_compute_pipeline` is immutable after creation and safely retired by device.
unsafe impl Send for ComputePipeline {}
unsafe impl Sync for ComputePipeline {}

impl ComputePipeline {
    /// Creates a compute pipeline bound automatically to Optics's device-wide bindless heap (`set = 0`).
    pub fn from_spirv(
        device: &Device,
        spirv_words: &[u32],
        push_constant_bytes: u32,
    ) -> Result<Self, Error> {
        let desc = sys::optics_gfx_compute_pipeline_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
            next: std::ptr::null(),
            spirv: spirv_words.as_ptr(),
            spirv_word_count: spirv_words.len(),
            entry_point: std::ptr::null(),
            push_constant_bytes,
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: `spirv_words` is valid for the duration of pipeline creation.
        Error::check(unsafe {
            sys::optics_gfx_compute_pipeline_create(device.raw, &desc, &mut raw)
        })?;
        Ok(Self { raw })
    }

    #[must_use]
    pub fn as_raw(&self) -> *mut sys::optics_gfx_compute_pipeline {
        self.raw
    }
}

impl Drop for ComputePipeline {
    fn drop(&mut self) {
        // SAFETY: we own one reference taken at creation.
        unsafe { sys::optics_gfx_compute_pipeline_release(self.raw) };
    }
}

/// One compute dispatch entry for [`compute_submit`] or [`Frame::dispatch_compute`].
#[derive(Clone, Copy)]
pub struct ComputeDispatch<'a> {
    pub pipeline: &'a ComputePipeline,
    pub push_constants: &'a [u8],
    pub groups: [u32; 3],
}

/// Submits an ordered batch of bindless compute dispatches on the device's graphics queue
/// with automatic memory barriers before, between, and after dispatches.
pub fn compute_submit(dispatches: &[ComputeDispatch<'_>]) -> Result<(), Error> {
    if dispatches.is_empty() {
        return Ok(());
    }
    let raw: Vec<sys::optics_gfx_compute_dispatch_opts> = dispatches
        .iter()
        .map(|d| sys::optics_gfx_compute_dispatch_opts {
            cmd: std::ptr::null_mut(),
            pipeline: d.pipeline.raw,
            push_constants: if d.push_constants.is_empty() {
                std::ptr::null()
            } else {
                d.push_constants.as_ptr().cast()
            },
            push_bytes: d.push_constants.len() as u32,
            group_x: d.groups[0],
            group_y: d.groups[1],
            group_z: d.groups[2],
        })
        .collect();
    // SAFETY: all pipelines and push-constant slices remain alive until `optics_gfx_compute_submit` copies them.
    Error::check(unsafe { sys::optics_gfx_compute_submit(raw.as_ptr(), raw.len()) })
}
