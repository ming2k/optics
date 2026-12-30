# Architecture implementation status

This ledger tracks implementation and outstanding verification for the
two Optics libraries. See the [platform matrix](cross-platform.md) for build
requirements, CI coverage and limits on each backend.

## Capabilities

**Landed (reachable from a non-test caller, test named):**

| Capability | What exists now | Test |
|---|---|---|
| Text insertion geometry ([ADR-0231](../adr/0231-text-insertion-geometry.md)) | [Rust caret queries](../../crates/optics-text/src/caret.rs) use shaped cells and ink edges from the text library. Ligature interiors use equal subdivisions. | [Caret geometry](../../libs/text/tests/test_text_caret.c), [styled spans](../../libs/text/tests/test_text_spans.c) |
| Indexed triangles ([ADR-0232](../adr/0232-portable-indexed-pass.md)) | The [Rust binding](../../crates/optics-gfx/src/indexed.rs) records a depth-tested pass before Canvas on full-damage SDR frames. See the [platform matrix](cross-platform.md) for backend limits. | [Vulkan](../../libs/gfx/tests/vulkan/test_indexed.c), [WebGPU](../../libs/gfx/tests/webgpu/test.mjs), [Rust lifecycle](../../crates/optics-gfx/tests/indexed.rs) |
| Layer bounds | `save_layer` bounds are authoritative in both backends; CPU layer storage pooled, area-bounded blend (ADR-0190) | `libs/gfx/tests/canvas/test_canvas_layer_bounds.c`, `test_display_list.c` |
| Frame target | `optics_gfx_frame_get_target_info` (device-pixel extent + negotiated format, one snapshot); caller: Portico’s `shader_window` builds its pipeline from it (ADR-0200) | `libs/gfx/tests/core/test_frame_target_info.c`, Portico’s `test_shader_window_pixels.c` |
| Retained & host-cached upload buffers | `optics_gfx_upload_buffer` + `optics_gfx_frame_timestamp_uploads` for zero-staging-churn streaming uploads, explicit flush on host-cached memory, and GPU batch timestamps (ADR-0206, ADR-0207, ADR-0209) | `libs/gfx/tests/vulkan/test_upload_batch.c` |
| Linux custom shader boundary | Retired `optics-sc` and runtime/SDK shader compilation; `<optics/gfx/shader_abi.h>` + offline SPIR-V via `optics_gfx_compute_pipeline_create` / `optics_gfx_graphics_pipeline_create` (ADR-0210) | `libs/gfx/tests/vulkan/test_compute.c`, Portico’s `test_shader_window_pixels.c`, `spirv-val` (`--suite tooling`) |
| Straight sRGB color contract | `optics_gfx_color` (`0xAARRGGBB`) stores straight sRGB and premultiplies in linear light on entry; `optics_gfx_color_rgba_premul` retired; tests cover low-alpha monotonicity, straight sRGB on five drawing pipelines (ADR-0211), premultiplied images and output encoding | `libs/gfx/tests/core/test_math.c`, `test_canvas_cpu.c`, `libs/gfx/tests/canvas/test_canvas_render.c`, `test_canvas_consistency.c` |
| Native GPU boundary and shader targets | Zero graphics-API headers above `libs/gfx`; `optics_gfx_surface_native_desc` + backend-agnostic bindless/sampler in `<optics/gfx/core.h>`; internal `.slang` shaders migrated from BDA pointers to bindless storage buffers and verified against SPIR-V 1.6, DXIL SM 6.6, and Metal MSL (ADR-0212) | `library_purity`, [native shader checks](guides/testing.md#cross-platform-verification), `libs/gfx/tests/core/test_public_contracts.c` |
| Browser rendering | Static WASI CPU and WebGPU SDKs, versioned browser bridge and WGSL ([ADR-0215](../adr/0215-wasi-canvas-and-webgpu.md)) | [Installed SDK checks](guides/profile-wasi-canvas.md#verify-the-installed-sdks) |

**Public extension points and integration limits**

- **Planar YCbCr / multi-plane dma-buf import** (ADR-0201,
  [ADR-0214](../adr/0214-video-sample-representation.md)). The canvas decodes
  NV12 and P010 using the producer's matrix and range when supplied.
  `libs/gfx/tests/vulkan/test_dmabuf_ycbcr.c` compares three matrices and two
  ranges per supported format. Separate plane allocations require driver
  support and [producer verification](guides/release.md#linux-dma-buf-zero-copy-gate).

## Open implementation and verification work

- **D3D12 and Metal 4 parity** (ADR-0212). Native device creation, canvas,
  presentation and readback live in `libs/gfx/src/native`. Raw compute,
  image effects, HDR and multi-frame overlap remain outside this path.
  See [platform requirements](cross-platform.md#platform-requirements).
## Vulkan and CPU rasterization

Vulkan uses single-sample canvas passes without a stencil attachment. The
front end transforms geometry to physical pixels and selects a route.

| Route | Selection | Verification |
|---|---|---|
| Tiled coverage | Path fills, stroke outlines and rectangles that need fractional coverage. The Vulkan backend bins contours and computes coverage before compositing. | `test_canvas_coverage_ceiling.c` requires at least 80 GPU levels and more than 16 CPU levels along the same oblique edge. |
| Distance fields | Solid `SRC_OVER` circles and rounded rectangles under rotation, translation and uniform positive scale. Shear, reflection and nonuniform scaling use contours. | `test_canvas_consistency.c` compares pixels with the CPU implementation. |
| Triangle batches | Pixel-aligned solid and gradient rectangles, sampled image quads and glyph runs. Each batch captures its scissor. | `test_canvas_render.c` checks pixels after transformation, clipping and replay. |

The CPU backend uses destination-resolution coverage for both fill contours
and stroke outlines. It accepts host glyph coverage. GPU image sampling
requires a device. Both paths can grow scratch buffers for complex paths.
Rounded layer clips apply when the group is composited on restore.

### Failure and cache behavior

- `canvas_submit_cover` routes fills, strokes and fractional rectangles
  through the same backend operation. Submission failures propagate to
  pass end. `test_canvas_cpu.c` injects coverage and flush failures.
- The canvas cache stores triangle batches. Contours and layer boundaries
  invalidate open recordings, including ancestors. `test_canvas_record.c`
  checks that live pixels survive and no partial entry is published.
- Replaying a child while recording its parent retains the referenced
  images and samplers in the parent. `test_canvas_render.c` releases the
  child before comparing the parent's pixels with the original frame.
