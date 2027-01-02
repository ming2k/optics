---
id: ADR-0242
title: "Safe Rust bindless compute pipelines, storage buffers, and compute-writable images"
status: accepted
date: 2027-01-02
scope: [gfx, rust]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0242. Safe Rust bindless compute pipelines, storage buffers, and compute-writable images

- Status: Accepted
- Date: 2027-01-02
- Decider: Project maintainer
- Decision record: Added to let native GPU applications (starting with Decoupage's 4K NLE video compositor) execute bindless Slang/SPIR-V compute shaders on the host's single Optics `Device` and presentation queue with zero extra GPU devices and zero CPU preview readback.

## Context and problem statement

`liboptics_gfx` already provides the complete Vulkan 1.3 bindless compute stack in C:

- `optics_gfx_compute_pipeline_create`, `optics_gfx_compute_dispatch`, and `optics_gfx_compute_submit` (`<optics/gfx/compute.h>`)
- `optics_gfx_buffer_create`, `optics_gfx_buffer_mapped`, `optics_gfx_buffer_device_address`, and `optics_gfx_bindless_register_storage_buffer` (`<optics/gfx/core.h>`, `<optics/gfx/vulkan.h>`)
- `OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE` with dual sampled/storage bindless handles (`optics_gfx_image_bindless_handle`, `optics_gfx_image_bindless_storage_handle`)

However, none of these primitives had safe RAII wrappers in `optics-gfx`, forcing Rust applications either to write raw `unsafe` FFI code or to spin up a second GPU runtime. Furthermore:

1. `image_create_compute_writable` marked every `OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE` image as `device_weak = true` (an assumption valid only for internal `effect_image_pool` transients owned by `device`), creating a drop-order hazard for external callers.
2. `bytes_per_pixel` rejected `OPTICS_GFX_FORMAT_RGBA32_SFLOAT` uploads, blocking caller-supplied float32 LUT textures (`N² × N`) on the stock 2D bindless heap.

## Decision

1. **Fix `OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE` device lifetime**:
   `image_create_compute_writable` retains `device` by default (`device_weak = false`), matching `OPTICS_GFX_IMAGE_USAGE_SAMPLED` and `optics_gfx_compute_pipeline_create`. Internal `effect/pool.c` transients call `optics_gfx_image_make_device_weak(image)` explicitly, mirroring `optics_gfx_compute_pipeline_make_device_weak`.
2. **Allow `OPTICS_GFX_FORMAT_RGBA32_SFLOAT` (16 Bpp) sampled image uploads** in `image.c` and `optics-gfx/src/image.rs`.
3. **Expose safe RAII Rust bindings in `optics-gfx`**:
   - `Buffer`, `BufferUsage`, `BufferLocation`, and `BindlessStorageBuffer` (retiring its bindless slot automatically via `optics_gfx_bindless_retire` on drop).
   - `ComputePipeline`, `ComputeDispatch`, `compute_submit`, and `Frame::dispatch_compute`.
   - `Image::compute_writable`, `Image::bindless_handle`, `Image::bindless_storage_handle`.
   - `Device::default_sampler_handle` and `Device::wait_idle`.

## Consequences

- Rust applications with `#![deny(unsafe_code)]` can execute custom bindless Slang/SPIR-V compute passes both inside a live windowed `Frame` (zero-copy presentation) and headlessly via `compute_submit` + host-visible `Buffer` readback (offline export).
- Zero C ABI breaks; all existing C effect/vulkan tests remain green.

## References

- [ADR-0182: Published bindless contract and custom effect seam](0182-published-bindless-contract-and-custom-effect-seam.md)
- [ADR-0212: Native platform GPU backends and cross-native shader ABI](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
- [ADR-0240: Synchronous storage kernels with explicit device capabilities](0240-synchronous-storage-kernels.md)
