---
id: ADR-0215
title: "WASI Canvas and a compile-time WebGPU driver"
status: accepted
date: 2026-12-24
scope: [gfx, rust, ci]
amends: [ADR-0006, ADR-0212]
superseded_by: null
negative_knowledge: true
---

# 0215. WASI Canvas and a compile-time WebGPU driver

- Status: Accepted
- Date: 2026-12-24

## Context and Problem Statement

A browser embedding the Rust bindings needs a portable CPU framebuffer and
a way to present GPU frames without a synchronous CPU copy. Making every
consumer assemble a private subset of gfx would duplicate build rules, ABI
checks and graphics resource lifetimes.

## Architectural Decisions

Build a single-threaded static `optics-gfx` for `wasm32-wasip1`. Meson owns
the source list. The default build includes CPU Canvas and requires no GPU
imports. The WebGPU build adds the platform driver, using the native command
stream and the same Slang compositor compiled to WGSL. The two artifacts
share the public C API. Cargo binds the installed target headers and
checks both version and backend before linking.

A browser host creates one bridge per instance. The bridge acquires the
adapter, device and pipeline asynchronously. A surface consumes an opaque
canvas token. Submission snapshots the command bytes before returning to C.
Presentation copies the GPU output to the browser canvas. The host awaits
a queue fence or reads a snapshot explicitly when needed. The browser owns
compositor timing. The embedding application owns DOM events, scheduling
and recovery policy. No game state, asset formats or window emulation enter
gfx. A future browser window backend would require a separate window contract.

The driver declares which synchronous operations it can complete.
`optics_gfx_device_wait_idle` returns a checked result on every target.
WebGPU reports `OPTICS_GFX_ERROR_UNSUPPORTED` so a synchronous caller cannot
mistake submission for GPU completion. The browser bridge provides
`idle()` and `readPixels(token)` as promises. The SDK version identifies
the WASM import namespace and the WGSL filename. A stale bridge fails
during instantiation before it can consume the command stream.

## Rejected Alternatives & Negative Knowledge

The separate WebGPU wrapper suggested in ADR-0006 would duplicate native
canvas recording and resource management. WebAssembly identifies a target
and says nothing about the graphics API available to that target. A runtime
driver selector would force CPU consumers to supply GPU imports. Waiting
for a GPU promise inside synchronous C would block browser progress.

## Consequences

The WebGPU driver requires a registered canvas, vsync and a compatible
shader from the same SDK. Device loss requires a new bridge. Synchronous
surface readback and public raw GPU buffers return unsupported. GPU adapter
limits apply independently to dimensions and storage size. This profile
does not establish desktop window, text, UI or application support on WASI.
Installed consumer tests cover both artifacts and compare rendered pixels
and damage preservation in a browser.

## References

- [0006](0006-no-runtime-rhi.md) and [0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
- [WASI build and embedding guide](../how-to/render-in-browser.md)
- [Rust consumer](../../libs/gfx/tests/wasm/rust.rs) and [browser host](../../libs/gfx/tests/wasm/rust.mjs)
- [CPU consumer](../../libs/gfx/tests/wasm/test_cpu.c) and [browser consumer](../../libs/gfx/tests/webgpu/test.mjs)
