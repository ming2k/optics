---
id: ADR-0243
title: "Cross-backend bindless compute API and Direct3D 12 SM 6.6 implementation"
status: accepted
date: 2027-01-02
scope: [gfx, rust]
amends: [ADR-0242]
superseded_by: null
negative_knowledge: false
---

# 0243. Cross-backend bindless compute API and Direct3D 12 SM 6.6 implementation

- Status: Accepted
- Date: 2027-01-02
- Decider: Project maintainer
- Decision record: Extends ADR-0242's bindless compute surface beyond Vulkan so applications compiling a single Slang compute kernel to SPIR-V (Linux/Android) and DXIL SM 6.6 (Windows D3D12) share one backend-agnostic C and Rust API with zero `<vulkan/vulkan.h>` dependency.

## Context and problem statement

`optics_gfx_bindless.slang` already defines deterministic cross-backend bindings (ADR-0212):

- Vulkan: `set = 0`, bindings `0..3` + 160-byte push constants.
- Direct3D 12: Root Constants at `b0, space0` (40 DWORDs = 160 bytes), `t0[] space1` (sampled `Texture2D`), `u0[] space2` (storage `RWTexture2D`), `s0[] space3` (`SamplerState`), and `u0[] space4` (storage `RWByteAddressBuffer`).

However, the host C entry points for bindless storage-buffer registration, image bindless handles, compute pipeline creation, and compute batch submission lived inside Vulkan-only headers (`<optics/gfx/vulkan.h>`, `<optics/gfx/compute.h>`), and `d3d12.c` only implemented the single-buffer `StorageKernel` (ADR-0240). Downstream GPU applications therefore fell back to CPU compositing on Windows.

## Decision

1. **Promote Vulkan-free bindless resource accessors and compute pipeline submission into `<optics/gfx/core.h>`**:
   - `optics_gfx_image_bindless_handle`, `optics_gfx_image_bindless_storage_handle`, `optics_gfx_buffer_device_address`, `optics_gfx_bindless_storage_buffer_desc`, `optics_gfx_bindless_register_storage_buffer`, `optics_gfx_bindless_retire`.
   - `optics_gfx_compute_bytecode_format` (`SPIRV`, `DXIL`, `MSL`), `optics_gfx_bindless_compute_desc` (`OPTICS_GFX_TYPE_BINDLESS_COMPUTE_DESC = 65`), `optics_gfx_bindless_dispatch_opts`, `optics_gfx_compute_pipeline_supported`, `optics_gfx_bindless_compute_create`, `optics_gfx_bindless_compute_retain/release`, and `optics_gfx_bindless_compute_submit`.
   - Vulkan implements these by delegating directly to `optics_gfx_compute_pipeline_create` and `optics_gfx_compute_submit`.
2. **Implement full SM 6.6 Bindless Compute in `libs/gfx/src/native/d3d12.c`**:
   - Lazily allocate one 5-parameter Root Signature (40-DWORD root constants + 4 unbounded descriptor tables for `space1..space4`), one shader-visible `CBV_SRV_UAV` heap (`4096` sampled textures, `1024` storage textures, `1024` storage buffers), and one 32-slot pre-populated `SAMPLER` heap matching `sampler_handle(linear, u, v)`.
   - Support `OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE` (`RGBA8_UNORM`, `RGBA16_SFLOAT`), `RGBA16_SFLOAT`/`RGBA32_SFLOAT` sampled textures, `HOST_VISIBLE` upload-mirrored storage buffers, `GPU_LOCAL` raw UAV storage buffers, `HOST_CACHED` `D3D12_HEAP_TYPE_READBACK` buffers, and synchronous GPU DMA `optics_gfx_buffer_copy_sync`.
   - Use Enhanced Barriers (`D3D12_GLOBAL_BARRIER`) between uploads, consecutive dispatches, and copy readback, and lazily sync `COMPUTE_WRITE` images when drawn by the native Canvas.
3. **Expose cross-platform `optics_gfx::compute` in Rust** without `#[cfg(optics_vulkan)]`, adding `ComputeBytecodeFormat`, `ComputePipeline::supported`, `ComputePipeline::from_bytecode`, and `ComputePipeline::from_dxil`.
4. **Verify on both Linux Vulkan and Windows D3D12 WARP CI** via `libs/gfx/tests/core/test_bindless_compute.c` compiling the same Slang shader to SPIR-V and DXIL.

## Consequences

- Multi-pass Slang compute applications run identically on Linux Vulkan and Windows Direct3D 12 (including x64 and ARM64 WARP CI pixel verification) using one safe Rust API.
- Non-compute backends (Metal 4 until implemented, WebGPU, headless WASI) cleanly return `false` / `OPTICS_GFX_ERROR_UNSUPPORTED` with zero link errors.

## References

- [ADR-0182: Published bindless contract and custom effect seam](0182-published-bindless-contract-and-custom-effect-seam.md)
- [ADR-0212: Native platform GPU backends and cross-native shader ABI](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
- [ADR-0240: Synchronous storage kernels with explicit device capabilities](0240-synchronous-storage-kernels.md)
- [ADR-0242: Safe Rust bindless compute pipelines, storage buffers, and compute-writable images](0242-rust-bindless-compute-and-storage-buffers.md)
