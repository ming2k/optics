# Platform support and backend boundaries

Optics targets three desktop platforms from one source tree:

| Layer | Linux | Windows | macOS |
|---|---|---|---|
| gfx rendering ([ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) | Vulkan 1.3+ | Direct3D 12 (SM 6.6) | Metal 4 |
| gfx internal shaders | Slang → SPIR-V 1.6 | Slang → DXIL SM 6.6 | Slang → Metal MSL (MTL4ArgumentTable) |
| text font discovery | fontconfig | DirectWrite | CoreText |

The backend is selected at build time. A host supplies the native display
and surface handles for presentation. Optics owns GPU surface resources,
submission and presentation. Portico provides the native window lifecycle
and input for applications using its window loop.

## Android

The Android profile targets arm64-v8a and API 33+ with the same
[Vulkan requirements](../explanation/vulkan-backend.md#device-selection)
as Linux. The text backend uses the NDK font matcher inside an application.
The [Android SDK job](../../.github/workflows/android.yml) cross-compiles the native
libraries and device tests with and without text and checks installation plans.
It runs no device code. See [Android verification](guides/testing.md#android-verification)
for the build commands. Activity hosting, packaging and device integration
belong to Portico.

## Indexed triangles

The [indexed pass](../reference/api.md#indexed-pass) supports full-damage
SDR surfaces, per-draw fragment programs and one optional projected depth
texture. Device limits still apply to the requested extent and depth size.

| Backend | Requirements |
|---|---|
| Vulkan on Linux and Android | Supply target-specific SPIR-V. Custom programs or projected depth require 160 bytes of push constants. The projection uses a sampleable D32 image. Android shares the Vulkan sources and needs device testing. |
| Browser WebGPU | Supply WGSL. The driver uses 16 vertex attributes across the mesh and instance buffers. The projection uses a `depth32float` texture. Raw buffers and general shader bindings remain private. |
| D3D12, Metal, CPU | The indexed pass is unavailable. |

## Browser rendering

The [WASI profile](../how-to/render-in-browser.md) builds only static gfx.
Its CPU target requires no GPU. The WebGPU target uses the native Slang
compositor compiled to WGSL. C and Rust consumers exercise the CPU path
in Node and the GPU path in Chromium using SwiftShader. The browser host
owns events and scheduling. The desktop support tiers below cover native targets.

## Support tiers

A platform's tier is the strongest gate CI runs on it, nothing more
([ADR-0202](../adr/0202-platform-support-tiers-and-thin-backends.md)). Docs and
release notes use these names; a platform moves up only when its gate is green.

| Tier | Gate (CI) | Linux | Windows | macOS |
|---|---|---|---|---|
| **Builds** | native compile and `unit`, `e2e`, `lint` suites | `linux.yml` | [Windows CI](../../.github/workflows/windows.yml) on CLANG64, UCRT64 and CLANGARM64 | [Manual approval required](guides/testing.md#macos-verification-status) |
| **Renders** | Required GPU integration including CPU pixel comparison | Lavapipe | [D3D12 WARP on x64 and ARM64](guides/testing.md#windows-d3d12-frame-submission) | No resources available |
| **Conforms** | A host exercises presentation and native input together | Portico | Portico | No automated checks |

A passing graphics build alone establishes no window-system conformance.
Portico owns the Wayland and Win32 integration tests.

The [macOS 26 run for c90ff63b](https://github.com/formastack/optics/actions/runs/52071524110)
verified ARM64 compilation, Metal linkage and headless tests for that
revision only. [Metal 4 hardware coverage](guides/release.md#metal-4-status)
remains unavailable.

Software rendering validates the backend contracts on a particular software
driver. Collect hardware-specific evidence separately when qualifying a
release.

## Thin backends

The public rendering contract lives in the Optics headers. Platform-specific
code translates it into GPU commands and resource lifetimes. Keep shared
rendering rules in platform-neutral code and verify them through the same
tests on each available backend. Font discovery follows the same split
between shared text shaping and native font matching.

## Platform requirements

- Linux uses Vulkan 1.3+. Tests use `spirv-val`.
- Windows requires D3D12 feature level 12.0, Shader Model 6.6 and enhanced
  barriers. DXGI requires hardware by default. Set `OPTICS_GFX_D3D12_WARP=1`
  to force WARP or `auto` to allow software fallback only when no compatible
  hardware exists. See [adapter selection](../reference/api.md#windows-adapter-selection).
- macOS requires macOS 26+, the corresponding SDK, Objective-C with ARC
  and a device reporting `MTLGPUFamilyMetal4`.
- Native builds require C23 `#embed`. A checkout also requires Slang,
  while a release archive can supply the built-ins. See
  [setup](guides/setup.md). Windows embeds DXIL. macOS embeds MSL and compiles it
  through `MTL4Compiler` at device creation.

Windows and macOS share a tiled canvas command stream. The GPU composites
each tile into persistent BGRA8 content. Windowed frames copy that content
into a DXGI flip buffer or a CAMetalLayer drawable. Submission currently waits
for completion. There is one in-flight slot, and sampled image data is packed
into the frame stream. Budget for this upload and synchronization cost.

The Windows and macOS compositors support SDR sRGB surfaces. D3D12 also
supports [synchronous DXIL storage kernels](../reference/api.md#storage-kernels).
The general compute API, HDR, GPU image attachments, caller-managed depth
passes, GPU timestamps and image effects require Vulkan and device support.
Linux and Android install
`vulkan.h`, `compute.h` and `effect.h`. See the [header matrix](../reference/api.md#headers).
A successful shader build alone does not establish platform support. Require
the native integration suite and test window presentation on target hardware
before release.

The dma-buf subsystem (`gfx/dmabuf.h`, zero-copy import/export) is
Linux-only. Android, Windows and macOS link the stub implementation, which
reports `OPTICS_GFX_ERROR_UNSUPPORTED` for import and export.

See [cross-platform verification](guides/testing.md#cross-platform-verification)
for checks available without target hardware.

## Consistency invariants

1. CPU Canvas supplies the reference pixels for GPU comparisons.
   Run `meson test -C build canvas_cpu canvas_render canvas_consistency`.
2. The application supplies the transform from its coordinates to buffer
   pixels. Include the target extent, color format and scale in reports.
3. Test incremental rendering against a full repaint. The [damage tests](guides/testing.md#regional-canvas-and-image-repair)
   exercise preserved content and missed updates.
4. Use the [installed SDK check](../../tools/ci/check-installed-prefix.sh)
   to verify public C and C++ consumers without private source headers.

## Current platform feature gaps

Check the backend and device limits before selecting a GPU-specific path.
In particular, the [indexed pass](#indexed-triangles), general compute
pipelines and dma-buf imports have different platform requirements.
