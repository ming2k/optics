---
id: ADR-0238
title: "Indexed pass blending, overlay depth layering and texture sampling"
status: accepted
date: 2027-01-01
scope: [gfx, rust]
amends: [ADR-0232]
superseded_by: null
negative_knowledge: false
---

# 0238. Indexed pass blending, overlay depth layering and texture sampling

- Status: Accepted
- Date: 2027-01-01
- Decider: Project maintainer
- Decision record: On 2027-01-01 the project maintainer extended the
  portable indexed pass ([ADR-0232](0232-portable-indexed-pass.md)) to
  support translucent and additive blending, a depth-cleared foreground
  overlay pass and linear/repeating texture samplers on Vulkan and WebGPU.

## Context and problem statement

[ADR-0232](0232-portable-indexed-pass.md) established an opaque-only
indexed pass with nearest-clamped textures and a single depth buffer.
Interactive 3D applications using the pass hit three recurring limits:

1. Translucent particles, smoke, tracers, muzzle flashes and glass
   cannot render smoothly with binary `alpha < 0.5` cutout.
2. First-person viewmodels and foreground 3D overlays clip into nearby
   walls unless shrunk inside the player's collision capsule, distorting
   depth precision and lighting.
3. World geometry cannot tile repeating textures or filter smoothly at
   distance when samplers are fixed to nearest clamp-to-edge.

## Decision

Amend [ADR-0232](0232-portable-indexed-pass.md) in three orthogonal ways
whose zero-initialized defaults preserve prior behavior:

1. **Texture sampling (`optics_gfx_indexed_texture_desc`)**:
   Add `optics_gfx_indexed_filter` (`NEAREST = 0`, `LINEAR = 1`) and
   `optics_gfx_indexed_address` (`CLAMP = 0`, `REPEAT = 1`). Vulkan
   caches the four `(filter, address)` sampler combinations per texture
   page; WebGPU caches four `GPUSampler` objects in the browser bridge.
2. **Per-draw blending (`optics_gfx_indexed_flags`)**:
   Add `OPTICS_GFX_INDEXED_BLEND_ALPHA = 4u` (premultiplied source-over,
   read-only depth test) and `OPTICS_GFX_INDEXED_BLEND_ADDITIVE = 8u`
   (additive `(ONE, ONE)`, read-only depth test). Vertex colors and
   per-draw tints accept linear alpha in `[0, 1]` while `pass->clear`
   remains opaque. The built-in blended fragment shader omits the `0.5`
   cutout and outputs premultiplied `float4(rgb * alpha, alpha)`.
   Combining both blend bits or combining blending with `DEPTH_ONLY`
   fails with `OPTICS_GFX_ERROR_INVALID_ARGUMENT`.
3. **Depth-cleared overlay stage (`OPTICS_GFX_INDEXED_OVERLAY = 16u`)**:
   Within the same single `optics_gfx_frame_draw_indexed` call, non-overlay
   draws execute in the primary color pass (clearing color and depth),
   and if any draw sets `OPTICS_GFX_INDEXED_OVERLAY`, a second render
   pass loads the color attachment, clears depth to `1.0` and draws the
   overlay subset in order before Canvas runs.

Expose `IndexedFilter`, `IndexedAddress`, `IndexedBlend`,
`IndexedTexture::with_sampler`, and `IndexedDraw::{blend, overlay}` in
`optics-gfx`, along with safe `CanvasCommands::draw_glyph_run` and
`CanvasCommands::draw_glyph_run_host` wrappers.

## Alternatives and evidence

- **Multiple `optics_gfx_frame_draw_indexed` calls per frame**: Would
  complicate the single-packet WebGPU command stream (`stream.h`) and
  frame state validation. A single draw flag (`OVERLAY`) achieves exact
  Vulkan/WebGPU parity with zero extra frame state and zero cost when
  unused.
- **Full dynamic pipeline state / arbitrary Vulkan blend factors**:
  Violates the portable fixed-ABI goal of ADR-0232 and expands WebGPU
  pipeline combinatorics. Two standard blend presets (`Alpha` and
  `Additive`) cover translucent and emissive 3D effects cleanly.

## Consequences

- Each indexed pipeline compiles three blend variants (`Opaque`,
  `Alpha`, `Additive`) per fragment program, sharing vertex layouts and
  descriptor sets.
- Callers no longer need to shrink viewmodels or fake translucency with
  cutout dithering.
- Both Vulkan C integration tests (`test_indexed.c`) and Rust
  `optics-gfx` tests verify alpha/additive blending, overlay depth
  clearing, linear/repeat sampling and invalid flag rejection.

## References

- [ADR-0232: Portable indexed triangles and Canvas composition](0232-portable-indexed-pass.md)
- [Indexed pass header](../../libs/gfx/include/optics/gfx/indexed.h)
- [ADR index](index.md)
