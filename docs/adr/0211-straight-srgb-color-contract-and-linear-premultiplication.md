---
id: ADR-0211
title: "Straight sRGB `optics_gfx_color` Contract and Linear-Light Premultiplication"
status: accepted
date: 2026-12-22
scope: [gfx, ui, text, crates]
amends: [ADR-0109]
superseded_by: null
negative_knowledge: true
---

# ADR-0211: Straight sRGB `optics_gfx_color` Contract and Linear-Light Premultiplication

- Status: Accepted
- Date: 2026-12-22
- Scope: `libs/gfx`, `libs/ui`, `libs/text`, `crates/optics-gfx`, `crates/optics-ui`, `crates/optics-text`
- Amends: [ADR-0109](0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md) (supersedes the premultiplied `optics_gfx_color` storage clause; command-level opacity, bounded layers, and GPU glyph batching remain active)

## Context and Problem Statement

`optics_gfx_color` (`uint32_t`, packed `0xAARRGGBB`) previously stored **8-bit premultiplied sRGB** channels (`R, G, B <= A`). Because Optics blends in a linear-light working space ([ADR-0069](0069-color-management.md)), both GPU shaders and the CPU rasterizer had to un-premultiply before sRGB decoding and re-premultiply in linear light:

$$\text{linear}(C_p, A) = \text{srgb\_decode}\!\left(\frac{C_p}{A}\right) \cdot \frac{A}{255} \approx \frac{C_p^{2.4}}{255 \cdot A^{1.4}}$$

At low alpha ($A \in \{1, 2, 3, \dots, 12\}$) — such as hover highlights (`rgba(120, 132, 162, 10)`) or window/panel fade-ins — independent 8-bit integer rounding of $R_p, G_p, B_p$ and $A$ causes severe non-monotonic sawtooth jumps in $C_p / A$ and therefore in linear luminance and hue. Users observe unmistakable flickering at the start of every low-alpha color transition.

In addition, packing premultiplied sRGB into a 32-bit API color forced every opacity or luminance helper (`optics_ui__opacity_color`, `optics_ui__color_alpha`, `optics_ui__color_luminance`, `Color::with_alpha`) to either un-premultiply/re-premultiply or risk dividing by alpha and blowing out highlights.

## Architectural Decisions

1. **Straight sRGB for `optics_gfx_color` (`libs/gfx/include/optics/gfx/math.h`, `libs/gfx/src/math/color.c`)**:
   - `optics_gfx_color` (`0xAARRGGBB`) stores **straight (unpremultiplied) sRGB** in `R, G, B` and linear alpha in `A`, matching Skia (`SkColor`), Flutter (`Color`), and CSS.
   - `optics_gfx_color_rgba_premul` is retired and removed from the public C ABI and symbol table (`docs/reference/symbols.md`). `optics_gfx_color_rgba` is the single constructor.
   - `optics_gfx_color_to_linear` decodes straight sRGB directly and premultiplies in floating-point linear light (`srgb_to_linear(rgb) * a`) with **no `1 / a` division**.
   - `optics_gfx_color_from_linear` quantizes `a = clamp_u8(linear.w)` first and returns canonical `0x00000000` whenever `a == 0`; otherwise un-premultiplies in float linear space and encodes straight sRGB.
2. **Explicit Domain Split for Shaders and Backends (`libs/gfx/src/canvas/`)**:
   - Unpacked `optics_gfx_color` values (solid vertices, SDF vertices, gradient stops, vector fills, glyph tints, clear colors) decode via `optics_gfx_decode_straight_srgb` (`canvas_color.slang`) on GPU and `optics_gfx_color_to_linear` (`backend_cpu.c`) on CPU.
   - Sampled GPU textures, `optics_gfx_image_update_region(..., .premultiply = true)`, swapchain/Wayland surfaces, and RGBA8 framebuffers remain **premultiplied sRGB**. The texel decoder is explicitly named `optics_gfx_decode_premul_texel_srgb` (`canvas_color.slang`, called only from `canvas_image_common.slang`) so vertex/paint shaders cannot accidentally invoke it.
3. **Alpha Modulation & Linear Interpolation (`libs/ui/src/internal.h`, `libs/gfx/src/canvas/canvas.c`, `crates/optics-ui/src/types.rs`)**:
   - Opacity modulation (`optics_ui__opacity_color`, `optics_ui__color_alpha`, `canvas_scale_color_alpha`, Rust `Color::with_alpha`) scales only the alpha byte while preserving straight RGB verbatim (canonicalizing `a == 0` to `0`).
   - Color interpolation (`optics_ui__lerp_color` and Rust `Color::lerp`) interpolates in premultiplied linear light via `optics_gfx_color_to_linear` / `optics_gfx_color_from_linear`.
   - `optics_ui__color_luminance` reads straight RGB directly without dividing by alpha.
4. **Regression Gates (`tests/gfx/`, `tests/ui/`, `crates/optics-ui/`)**:
   - Low-alpha monotonicity tests lock `0 → rgba(120, 132, 162, 10)` across math (`test_math.c`, `crates/optics-ui/src/types.rs`), CPU canvas (`test_canvas_cpu.c`), and Vulkan GPU canvas (`test_canvas_render.c`).
   - `tests/gfx/integration/test_canvas_consistency.c` adds a dedicated low-alpha parity scene covering every parity-tracked pipeline (`solid`, `gradient`, `sdf`, `vector`, `glyph`), so any straight/premul mismatch between CPU and GPU fails the ADR-0197 parity gate immediately.

## Rejected Alternatives & Negative Knowledge

- **Keep 8-bit premultiplied `optics_gfx_color` and special-case low-alpha rounding.** Rejected: 8-bit premultiplied sRGB fundamentally lacks precision at $A \le 12$ (only 1–12 discrete levels per channel), so no rounding heuristic can preserve chromaticity or monotonicity.
- **Widen `optics_gfx_color` to `float4` (128-bit) everywhere.** Rejected: quadruples vertex/command/theme footprint and breaks cache density without necessity; 8-bit straight sRGB + linear alpha already gives full 256-level chroma precision at every non-zero alpha and matches industry 2D engines (Skia, Flutter, Vello).
- **Make GPU textures straight sRGB too.** Rejected: hardware bilinear filtering on straight RGBA textures bleeds RGB from transparent texels (dark/colored fringes around sprites and glyph borders); textures and framebuffers must stay premultiplied.

## Consequences

- Eliminates low-alpha quantization flicker across all hover, focus, and fade transitions in both CPU and Vulkan backends.
- Simplifies all UI opacity and contrast helpers (`optics_ui__opacity_color`, `optics_ui__color_alpha`, `optics_ui__color_luminance`, `Color::with_alpha`).
- Any C caller previously invoking `optics_gfx_color_rgba_premul` fails cleanly at compile time and migrates directly to `optics_gfx_color_rgba`.

## References

- Related ADRs: [ADR-0069](0069-color-management.md), [ADR-0109](0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md), [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md)
- Related Docs: [Animation, Opacity, and Layer Performance](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/dev/internals/animation-and-layers.md), [Testing](../dev/guides/testing.md)
- ADR Index: [ADR Index](index.md)
