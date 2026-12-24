---
id: ADR-0212
title: "Native platform GPU backends (Vulkan / D3D12 / Metal) and cross-native shader ABI"
status: accepted
date: 2026-12-22
scope: [gfx, window, text, ui, app, ci, docs]
amends: [ADR-0006, ADR-0056, ADR-0156, ADR-0202]
superseded_by: null
negative_knowledge: true
---

# ADR-0212: Native platform GPU backends and cross-native shader ABI

- Status: Accepted
- Amended by [ADR-0215](0215-wasi-canvas-and-webgpu.md) for WASI and WebGPU.
- Date: 2026-12-22
- Deciders: Optics Architecture Working Group
- Amends: [ADR-0006](0006-no-runtime-rhi.md) (compile-time native backends),
  [ADR-0056](0056-win32-cocoa-backends-and-moltenvk.md) (retires MoltenVK requirement),
  [ADR-0156](0156-slang-first-shader-architecture.md) (built-in shader targets),
  [ADR-0202](0202-platform-support-tiers-and-thin-backends.md) (verification matrix)

## Context and Problem Statement

Optics previously standardized on Vulkan 1.3 everywhere, relying on MoltenVK on
macOS and requiring Vulkan loaders/ICDs on Windows. While Vulkan is the native
modern GPU API on Linux, treating it as a universal substrate across all three
desktop operating systems creates long-term friction:

1. **Translation overhead and impedance mismatch on macOS**: MoltenVK translates
   Vulkan 1.3 semantics onto Metal, lags behind Apple GPU features, and blocks
   native `CAMetalLayer` / Metal 3+ integration.
2. **Non-native Windows graphics stack**: Windows applications naturally integrate
   with Direct3D 12 (DXGI Flip Model, DWM composition, DirectWrite interop,
   Microsoft WARP software rasterizer, and D3D12 Debug Layer / GPU-Based
   Validation) without requiring a separate Vulkan SDK or ICD installation.
3. **Leaked Vulkan boundary**: Backend-agnostic concepts (`optics_gfx_sampler`,
   `optics_gfx_bindless_handle`, native window surface creation) lived in
   `<optics/gfx/vulkan.h>` and forced `libs/text`, `libs/ui`, and `libs/window`
   to include Vulkan headers.
4. **BDA pointer lock-in in shaders**: Internal `.slang` shaders used raw
   Buffer Device Address pointers (`T*`), which compile to SPIR-V and MSL but
   fail DXIL (Shader Model 6.6) compilation because D3D12 accesses dynamic
   buffers via `ResourceDescriptorHeap` (`ByteAddressBuffer`) handles rather
   than raw GPU virtual addresses.

At the same time, Optics is primarily developed on Linux hosts where real
Windows and macOS hardware are not continuously attached. Any native backend
architecture must keep application-layer behavior and rendered pixels strictly
identical across platforms while catching shader, ABI, and contract regressions
directly on Linux.

## Architectural Decisions

### 1. Compile-time native GPU backend per platform (KISS, zero runtime RHI vtable)

`liboptics_gfx` remains one library with one public ABI, selecting its native
GPU backend at compile time per target OS (honoring ADR-0006's rejection of a
runtime-dispatched RHI vtable):

| Platform | Native GPU Backend | Baseline Feature Level | Software / CI Validation |
|---|---|---|---|
| **Linux** | Vulkan 1.3+ | Dynamic Rendering, Synchronization2, Bindless, Timeline Semaphores | Mesa Lavapipe + Khronos Validation |
| **Windows** | Direct3D 12 | Enhanced barriers, SM 6.6 root SRV/UAV, DXGI flip | Microsoft WARP, optional D3D12 Debug Layer |
| **macOS** | Metal 4 | MTL4CommandQueue, MTL4ArgumentTable, CAMetalLayer | Apple Metal + `MTL_DEBUG_LAYER` / Shader Validation |

All three backends are held to pixel parity against the shared CPU Canvas
Oracle (`<optics/gfx/canvas_cpu.h>`, ADR-0019).

### 2. Zero graphics-API leakage above `liboptics_gfx`

`libs/text`, `libs/ui`, `libs/window`, and `libs/app` MUST NOT include
`<vulkan/vulkan.h>`, `<d3d12.h>`, `<Metal/Metal.h>`, or `<optics/gfx/vulkan.h>`.

- Backend-agnostic RHI primitives (`optics_gfx_bindless_handle`,
  `optics_gfx_bindless_binding`, `optics_gfx_sampler`, `optics_gfx_filter`,
  `optics_gfx_address_mode`, `optics_gfx_sampler_desc`) live in
  `<optics/gfx/core.h>`.
- Native window presentation uses a typed descriptor extension
  (`optics_gfx_surface_native_desc`, `OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC`)
  passing platform-native handles (`wl_display`+`wl_surface`, `HINSTANCE`+`HWND`,
  or `CALayer*`) to `optics_gfx_surface_create`. `liboptics_gfx` owns creation
  and destruction of the underlying native surface/swapchain (`VkSurfaceKHR` /
  `IDXGISwapChain3` / `CAMetalLayer`).
- `<optics/gfx/vulkan.h>` is strictly a Vulkan-specific interop header for
  callers that explicitly interoperate with raw Vulkan objects on Vulkan builds.

### 3. Cross-native Slang shader ABI (SPIR-V 1.6 + DXIL SM 6.6 + MSL)

Internal shaders under `libs/gfx/src/{canvas,effect,shaders}/` remain authored
once in Slang and must compile cleanly to all three native targets:

- **SPIR-V 1.6** (`-target spirv -profile spirv_1_6`, validated by `spirv-val`)
- **DXIL SM 6.6** (`-target dxil -profile sm_6_6`)
- **MSL** (`-target metal`)

Raw BDA pointers (`T*`) are replaced by **bindless storage buffer handles +
byte offsets** (`OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER`, binding 3 in
`<optics/gfx/shader_abi.h>`), which map cleanly onto Vulkan storage buffer
arrays, D3D12 `ResourceDescriptorHeap` `ByteAddressBuffer`, and Metal Argument
Buffers. Push constants remain within 160 bytes (40 DWORDs), which fits Vulkan
push constants, D3D12 Root Constants (64 DWORD root signature budget), and
Metal `setBytes` (4096 bytes).

Vulkan graphics stages read binding 3 through `ByteAddressBuffer`. Only
compute shaders that store through the binding define
`OPTICS_GFX_BUFFER_WRITES` before including the shared Slang helpers. This
keeps the SPIR-V read-only decoration on graphics buffers without requiring
vertex or fragment storage writes. DXIL retains its UAV register mapping.

The default shader check selects the Meson host platform's target. The explicit
`python3 tools/check_shader_targets.py --target all` portability check compiles
the Vulkan shader manifest to all three targets and checks the native compositor
against the DXIL root descriptors and Metal argument table.

## Rejected Alternatives & Negative Knowledge

- **Keep MoltenVK + Windows Vulkan permanently.** Rejected: MoltenVK is a
  translation layer that lags behind native Metal and complicates macOS
  deployment; native D3D12 gives first-class Windows integration and official
  WARP software testing on the native runtime.
- **Keep `Ptr<T>` (BDA) with `#ifdef` per shader target.** Rejected: maintaining
  dual memory-access paths inside 22 shaders doubles maintenance surface and
  reintroduces silent divergence between Linux and Windows. Bindless storage
  buffers work uniformly on all three APIs.
- **Runtime RHI vtable across Vulkan/D3D12/Metal.** Rejected: each OS has one
  canonical native backend; compile-time selection keeps the hot path
  zero-overhead and simpler (KISS / Occam's Razor).
- **Wine / vkd3d-proton as a D3D12 verification gate.** Rejected: vkd3d-proton
  translates D3D12 to Vulkan, hiding real D3D12 Debug Layer, Enhanced Barrier,
  and DXGI issues. Microsoft WARP on Windows (KVM VM or CI runner) tests the
  authentic D3D12 runtime.

## Consequences

- **Positive**:
  - `libs/text`, `libs/ui`, `libs/window`, and `libs/app` become 100%
    graphics-API-agnostic.
  - Developers can verify SPIR-V, DXIL, and MSL on Linux before touching
    Windows or macOS hardware.
  - Windows and macOS share the tiled command format in `src/native/stream.h`
    and a Slang compute kernel. The platform driver owns resource allocation,
    dispatch, synchronization and presentation. The kernel binds command and
    output buffers directly. Vulkan retains its graphics and compute pipelines.
- **Negative / Work Required**:
  - Submissions wait for completion and pack sampled content per frame.
    Profile frame latency and bandwidth on native hardware.
  - Raw compute, image attachments, effects and HDR still need native designs.
    Require platform-specific evidence for **Renders** and **Conforms** (ADR-0202).

## References

- Related Standards: [Architecture](../dev/standards/architecture.md), [Invariants](../governance.md#evidence-and-invariants)
- ADR Index: [ADR Index](index.md)
