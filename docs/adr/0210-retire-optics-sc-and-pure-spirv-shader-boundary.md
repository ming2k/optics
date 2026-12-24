---
id: ADR-0210
title: "Retire optics-sc and enforce a pure SPIR-V shader boundary"
status: accepted
date: 2026-12-22
scope: [gfx, build-system, tools, docs, examples, tests, crates]
amends: [ADR-0156, ADR-0182]
superseded_by: null
negative_knowledge: true
---

# ADR-0210: Retire `optics-sc` and enforce a pure SPIR-V shader boundary

- Status: Accepted
- Date: 2026-12-22
- Deciders: Optics Architecture Working Group
- Supersedes: [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md),
  [ADR-0199](0199-shader-contract-completion-vertex-output-and-layout-ties.md)
- Amends: [ADR-0156](0156-slang-first-shader-architecture.md) (Slang remains the
  internal build-time source language for `liboptics_gfx`'s own built-in shaders,
  never an installed public contract or external toolchain requirement),
  [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md) (the
  published shader-visible ABI is the pure preprocessor header
  `<optics/gfx/shader_abi.h>`, not installed `.slang` snippets)

---

## Context and Problem Statement

[ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md) and
[ADR-0199](0199-shader-contract-completion-vertex-output-and-layout-ties.md)
introduced `optics-sc` (~3,370 lines of C23), a separate `optics-gfx-shaders`
pkg-config module shipping `.slang` snippets, a host-only
`optics_gfx_shader_module` wrapper carrying 10 reflected metadata fields, a
`crates/optics-build` shader wrapper, and a compile-time-gated
`-Ddev_shader_reload` helper inside `liboptics_gfx`.

This drifted beyond the core responsibility of a pure C23 2D graphics and UI
stack:

1. **Non-core toolchain ownership**: Maintaining a ~3,370-line custom compiler
   driver, hand-written JSON parser, and C/Rust struct code generator tightly
   coupled to `slangc -reflection-json`'s non-standard schema imposes permanent
   maintenance tax unrelated to 2D rendering or UI.
2. **Public language lock-in**: Installing `.slang` snippets under
   `include/optics/gfx/shaders/` and publishing `optics-gfx-shaders.pc` tied the
   public API surface to Slang, even though `liboptics_gfx` at runtime consumes
   only Vulkan 1.3 SPIR-V.
3. **Redundant runtime noun**: Without a code generator emitting
   `<STEM>_MODULE_DESC`, `optics_gfx_shader_module` and `optics_gfx_shader_info`
   are pure ceremony around `{spirv, spirv_word_count, entry_point, push_constant_bytes}`.
4. **App-layer concerns in the foundation**: Development hot-reload, custom
   shader frontends, reflection codegen, and material tooling belong in
   application or ecosystem layers built *on top of* Optics, not inside the core
   graphics library.

---

## Decision

Execute a clean break to restore a minimal, language-agnostic SPIR-V boundary:

1. **Delete `tools/optics-sc/` and `optics-gfx-shaders.pc`**: Optics ships no
   shader compiler driver, no reflection JSON parser, and no shader codegen.
2. **Reclaim `.slang` snippets as internal-only**: `optics_gfx_bindless.slang`,
   `optics_gfx_sdf.slang`, and `optics_gfx_vector_eval.slang` move to
   `libs/gfx/src/shaders/` and are never installed. `tools/check_library_purity.py`
   enforces that no shader source files exist under `include/` or `libs/*/include/`.
3. **Publish one language-agnostic ABI header**: `<optics/gfx/shader_abi.h>`
   (preprocessor-only macros for `set = 0` bindless bindings, handle bit-packing,
   and the 160-byte push-constant budget). Usable from C, C++, GLSL, HLSL, Slang,
   or any other toolchain.
4. **Direct SPIR-V on pipeline descriptors**: Remove `<optics/gfx/shader.h>`,
   `optics_gfx_shader_module`, `OPTICS_GFX_ERROR_FORMAT_MISMATCH`, and
   `optics_gfx_deferred_pass_desc.module`. `optics_gfx_compute_pipeline_desc` and
   `optics_gfx_graphics_pipeline_desc` accept 4-byte-aligned SPIR-V word arrays,
   entry point name (default `"main"`), and `push_constant_bytes` directly, with
   strict runtime validation (alignment, magic/header, push-constant budget).
5. **Internal shaders baked via C23 `#embed`**: `libs/gfx/meson.build` compiles
   the built-in `.slang` shaders directly with `slangc` into `.spv` files baked
   via C23 `#embed`; `spirv-val --target-env vulkan1.3` validates every built-in
   and test `.spv` in the `tooling` test suite.
6. **Remove `-Ddev_shader_reload`**: Safe pipeline replacement under
   frames-in-flight (`test_pipeline_swap`) remains a guaranteed runtime property;
   reading `.spv` files from disk and hot-reloading belongs in the application
   layer.
7. **Remove `optics-build::compile_shader`**: `crates/optics-build` returns to
   its single responsibility of Meson/pkg-config discovery, linking, and bindgen.

---

## Consequences

### Positive

- **~3,400+ lines of non-core toolchain code deleted**, eliminating fragile
  coupling to `slangc -reflection-json`.
- **Zero shader-language lock-in at the public boundary**: Applications can use
  Slang, GLSL, HLSL, WGSL, Rust-GPU, or custom compilers to produce Vulkan 1.3
  SPIR-V and feed `liboptics_gfx` directly.
- **Simpler C23 & Rust FFI**: One fewer opaque refcounted object type and zero
  installed build-time CLI tools.

### Negative & Trade-offs

- Callers writing custom shaders own their own SPIR-V build step and host/device
  push-constant `static_assert`s (or build their own app-layer shader pipeline).
- Storage-image format mismatches (`rgba8` vs `rgba16f`) are caught by Vulkan
  validation layers rather than by a hand-populated `storage_format` field.

---

## Links

- Supersedes: [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md),
  [ADR-0199](0199-shader-contract-completion-vertex-output-and-layout-ties.md)
- Amends: [ADR-0156](0156-slang-first-shader-architecture.md),
  [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md)
- Index: [ADR Index](index.md)
