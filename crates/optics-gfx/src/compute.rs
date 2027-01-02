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

    /// Allocates a CPU-cached host-visible readback buffer for high-throughput
    /// GPU-to-CPU DMA transfers via [`Self::copy_from`] (ADR-0242 / ADR-0243).
    pub fn host_readback_storage(device: &Device, size: usize) -> Result<Self, Error> {
        Self::new(
            device,
            size,
            BufferUsage::TRANSFER_DST,
            BufferLocation::HostCached,
            None,
            false,
        )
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

/// Compute shader bytecode format for [`ComputePipeline`] (ADR-0243).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ComputeBytecodeFormat {
    /// Vulkan 1.3 SPIR-V (4-byte aligned).
    Spirv,
    /// Direct3D 12 Shader Model 6.6 DXIL.
    Dxil,
    /// Metal 3/4 MSL (reserved).
    Msl,
}

impl ComputeBytecodeFormat {
    fn raw(self) -> sys::optics_gfx_compute_bytecode_format {
        match self {
            Self::Spirv => {
                sys::optics_gfx_compute_bytecode_format::OPTICS_GFX_COMPUTE_BYTECODE_SPIRV
            }
            Self::Dxil => sys::optics_gfx_compute_bytecode_format::OPTICS_GFX_COMPUTE_BYTECODE_DXIL,
            Self::Msl => sys::optics_gfx_compute_bytecode_format::OPTICS_GFX_COMPUTE_BYTECODE_MSL,
        }
    }
}

/// Reusable bindless compute pipeline compiled from SPIR-V (Vulkan) or DXIL (D3D12) (ADR-0242 / ADR-0243).
pub struct ComputePipeline {
    raw: *mut sys::optics_gfx_compute_pipeline,
}

// SAFETY: `optics_gfx_compute_pipeline` is immutable after creation and safely retired by device.
unsafe impl Send for ComputePipeline {}
unsafe impl Sync for ComputePipeline {}

impl ComputePipeline {
    /// Returns `true` if `device` supports bindless compute pipelines in `format`.
    #[must_use]
    pub fn supported(device: &Device, format: ComputeBytecodeFormat) -> bool {
        // SAFETY: pure query against a live device.
        unsafe { sys::optics_gfx_compute_pipeline_supported(device.raw, format.raw()) }
    }

    /// Creates a bindless compute pipeline from backend bytecode (`Spirv` on Vulkan, `Dxil` on D3D12).
    pub fn from_bytecode(
        device: &Device,
        format: ComputeBytecodeFormat,
        code: &[u8],
        push_constant_bytes: u32,
    ) -> Result<Self, Error> {
        let desc = sys::optics_gfx_bindless_compute_desc {
            type_: sys::optics_gfx_struct_type::OPTICS_GFX_TYPE_BINDLESS_COMPUTE_DESC,
            next: std::ptr::null(),
            format: format.raw(),
            code: code.as_ptr().cast(),
            code_bytes: code.len(),
            entry_point: std::ptr::null(),
            push_constant_bytes,
        };
        let mut raw = std::ptr::null_mut();
        // SAFETY: `code` is borrowed only during creation.
        Error::check(unsafe {
            sys::optics_gfx_bindless_compute_create(device.raw, &desc, &mut raw)
        })?;
        Ok(Self { raw })
    }

    /// Creates a Vulkan 1.3 bindless compute pipeline from 4-byte-aligned SPIR-V words.
    pub fn from_spirv(
        device: &Device,
        spirv_words: &[u32],
        push_constant_bytes: u32,
    ) -> Result<Self, Error> {
        // SAFETY: `spirv_words` is valid aligned memory of `len * 4` bytes.
        let bytes = unsafe {
            std::slice::from_raw_parts(
                spirv_words.as_ptr().cast::<u8>(),
                std::mem::size_of_val(spirv_words),
            )
        };
        Self::from_bytecode(
            device,
            ComputeBytecodeFormat::Spirv,
            bytes,
            push_constant_bytes,
        )
    }

    /// Creates a Direct3D 12 SM 6.6 bindless compute pipeline from DXIL bytes.
    pub fn from_dxil(
        device: &Device,
        dxil_bytes: &[u8],
        push_constant_bytes: u32,
    ) -> Result<Self, Error> {
        Self::from_bytecode(
            device,
            ComputeBytecodeFormat::Dxil,
            dxil_bytes,
            push_constant_bytes,
        )
    }

    #[must_use]
    pub fn as_raw(&self) -> *mut sys::optics_gfx_compute_pipeline {
        self.raw
    }
}

impl Drop for ComputePipeline {
    fn drop(&mut self) {
        // SAFETY: we own one reference taken at creation.
        unsafe { sys::optics_gfx_bindless_compute_release(self.raw) };
    }
}

/// One compute dispatch entry for [`compute_submit`].
#[derive(Clone, Copy)]
pub struct ComputeDispatch<'a> {
    pub pipeline: &'a ComputePipeline,
    pub push_constants: &'a [u8],
    pub groups: [u32; 3],
}

/// Submits an ordered batch of bindless compute dispatches on the device's queue
/// with automatic memory barriers before, between, and after dispatches (ADR-0243).
pub fn compute_submit(dispatches: &[ComputeDispatch<'_>]) -> Result<(), Error> {
    if dispatches.is_empty() {
        return Ok(());
    }
    let raw: Vec<sys::optics_gfx_bindless_dispatch_opts> = dispatches
        .iter()
        .map(|d| sys::optics_gfx_bindless_dispatch_opts {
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
    // SAFETY: all pipelines and push-constant slices remain alive until `optics_gfx_bindless_compute_submit` copies them.
    Error::check(unsafe { sys::optics_gfx_bindless_compute_submit(raw.as_ptr(), raw.len()) })
}
