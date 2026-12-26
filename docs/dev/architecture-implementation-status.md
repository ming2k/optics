# Architecture implementation status

This ledger tracks implementation and outstanding verification for the
five libraries. See the [platform matrix](cross-platform.md) for build
requirements, CI coverage and limits on each backend.

## Capabilities

**Landed (reachable from a non-test caller, test named):**

| Capability | What exists now | Test |
|---|---|---|
| Navigation | `optics_ui_nav_begin/end/push/replace/back/forward` with focus save/restore, bounded history, edge-triggered change (ADR-0188); `out_reachable` reports the routes the history can still reach, and the widget gallery disposes its controls-page icon once that page is not listed (ADR-0198) | `tests/ui/test_nav.c` |
| Paragraph layout (stages 1–3) | `uax14.c` + `optics_text_paragraph_layout` + line-aware caret queries; label and textedit are consumers (ASCII wrapper and textedit line helpers deleted); soft-wrapped editing, ellipsis truncation, justification with per-gap runs and `optics_ui_text_line.height/baseline` come from the engine (ADR-0186) | `tests/text/unit/test_uax14.c`, `test_text_paragraph.c`; `tests/ui/test_textedit.c`, `test_text_containment`, `test_zero_alloc` |
| Introspection | `optics_ui_get_stats` (mid-build damage count is the last end's; includes `focused_id`, `active_id`, text atlas stats), `optics_ui_node_at`, `_child_count`, `_band`, `_paint_rect`, `_semantics`, `_style` (opt-in probe) (ADR-0189/0195) | `tests/ui/test_devtools.c` |
| DevTools | `<optics/ui/devtools.h>`, `optics_ui_devtools`, `optics_ui_devtools_paint_overlay`, four panels (Elements, Rendering, Frame, Input & A11y), zero-damage visual overlays, Meson `-Ddevtools` compile-time gate, `optics_app_opts.devtools` (`OFF`/`ENV`/`ON`) + `Ctrl+Shift+I` / `Cmd+Option+I` (ADR-0195) | `tests/ui/test_devtools.c`, `tests/app/test_host_binding.c`; static Elements panel joins `tests/ui/test_zero_alloc.c` |
| Layer bounds | `save_layer` bounds are authoritative in both backends; CPU layer storage pooled, area-bounded blend (ADR-0190) | `tests/gfx/unit/test_canvas_layer_bounds.c`, `test_display_list.c` |
| Announcement channel | `optics_ui_announce` / `take`, app sink, nav route titles (ADR-0191) | `tests/ui/test_announce.c`, `test_nav.c` |
| Present timing (stage 1) | `surface_info.present_mode`; pacer names its clock; one monotonic clock `optics_window_now_ns` for every backend and the app shell (ADR-0187) | `tests/gfx/integration/test_offscreen.c`, `tests/window/test_display_pacer.c`, `tests/window/test_clock.c` |
| Capability truth | `OPTICS_WINDOW_CAP_A11Y` is the linked bridge's answer, not a table literal (ADR-0191) | `tests/window/test_capability.c` |
| Frame target | `optics_gfx_frame_get_target_info` (device-pixel extent + negotiated format, one snapshot); caller: `examples/getting_started/shader_window.c` builds its pipeline from it (ADR-0200) | `tests/gfx/integration/test_frame_target_info.c`, `test_shader_window_pixels.c` |
| Platform conformance | Wayland (headless `sway` + Lavapipe) and Win32 (real window + D3D12 WARP) Conforms-tier lanes with native input injection and `OPTICS_WINDOW_CAPTURE` pixel verification (ADR-0202) | `tests/window/integration/test_window_conformance.c` |
| Identity & frame diagnostics | Explicit widget identity rules, typed frame diagnostics, and C/Rust binding parity (ADR-0203) | `tests/ui/test_devtools.c`, `crates/optics-ui` |
| Styled text spans | `optics_ui_label_opts.spans` for multi-span styled paragraphs in C and Rust (ADR-0204) | `tests/ui/test_rich_label.c`, `crates/optics-ui` |
| Swapchain damage | Presenters use one gfx ledger and the WSI owns swapchain damage ([ADR-0205](../adr/0205-window-presenters-record-damage-in-the-gfx-ledger.md)) | `tests/window/integration/test_present_damage.c`, `library_purity` |
| Pointer images | The window selector resolves host pins and UI hints. Dedicated Wayland cursor surfaces own their image updates ([ADR-0217](../adr/0217-wayland-cursor-surface-damage.md)) | `tests/window/test_cursor.c`, `tests/window/integration/test_wayland_cursor.c`, `library_purity` |
| Window controls | C and Rust hosts read the applied frame owner and available controls. Wayland batches role changes until surface configure and pairs each acknowledgement with the frame being presented ([ADR-0218](../adr/0218-configured-window-frame-ownership.md)) | `tests/window/integration/test_wayland_toplevel.c`, `window_conformance`, `wayland_client_frame`, `wayland_configure_order` |
| Retained & host-cached upload buffers | `optics_gfx_upload_buffer` + `optics_gfx_frame_timestamp_uploads` for zero-staging-churn streaming uploads, explicit flush on host-cached memory, and GPU batch timestamps (ADR-0206, ADR-0207, ADR-0209) | `tests/gfx/integration/test_upload_batch.c` |
| Custom font registration | `optics_ui_register_font_family` / `optics_text_register_font_family` runtime font-family registration across C and Rust (ADR-0208) | `tests/text/unit/test_text_lifecycle.c`, `crates/optics-ui/tests/custom_fonts.rs` |
| Linux custom shader boundary | Retired `optics-sc` and runtime/SDK shader compilation; `<optics/gfx/shader_abi.h>` + offline SPIR-V via `optics_gfx_compute_pipeline_create` / `optics_gfx_graphics_pipeline_create` (ADR-0210) | `tests/gfx/integration/test_compute.c`, `test_shader_window_pixels.c`, `spirv-val` (`--suite tooling`) |
| Straight sRGB color contract | `optics_gfx_color` (`0xAARRGGBB`) stores straight sRGB and premultiplies in linear light on entry; `optics_gfx_color_rgba_premul` retired; low-alpha monotonicity and CPU/GPU parity locked across all 5 pipelines (ADR-0211) | `tests/gfx/unit/test_math.c`, `test_canvas_cpu.c`, `tests/gfx/integration/test_canvas_render.c`, `test_canvas_consistency.c` |
| Native GPU boundary and shader targets | Zero graphics-API headers above `libs/gfx`; `optics_gfx_surface_native_desc` + backend-agnostic bindless/sampler in `<optics/gfx/core.h>`; internal `.slang` shaders migrated from BDA pointers to bindless storage buffers and verified against SPIR-V 1.6, DXIL SM 6.6, and Metal MSL (ADR-0212) | `tests/optics/meson.build` (`library_purity`, `shader_native`), `tests/gfx/unit/test_public_contracts.c` |
| Browser rendering | Static WASI CPU and WebGPU SDKs, versioned browser bridge and WGSL ([ADR-0215](../adr/0215-wasi-canvas-and-webgpu.md)) | [Installed SDK checks](guides/profile-wasi-canvas.md#verify-the-installed-sdks) |
| Wayland presentation diagnostics | The pacer uses compositor refresh feedback. The optional trace records the presentation clock, timestamp, sequence and flags. | `tests/window/test_wayland_pace_trace.c`, `wayland_pace_collector_selftest` |

**Public extension points and integration limits**

- **Semantic interaction feedback seam** (ADR-0213): `optics_ui_emit_feedback`,
  `optics_ui_take_feedback`, `optics_ui_stats.pending_feedback`,
  `optics_app_opts.feedback`, and Rust `FeedbackEvent` / `Ui::take_feedback` /
  `on_feedback` publish a bounded, zero-alloc interaction feedback ring for
  host-owned audio or haptic engines without pulling audio/haptic drivers into
  the core stack. Built-in widgets emit semantic events; host sinks are
  application-owned. Tests: `tests/ui/test_feedback.c`,
  `tests/app/test_host_binding.c` (`test_feedback_sink`), and
  `crates/optics-app/tests/headless_e2e.rs`
  (`headless_app_delivers_semantic_feedback_events`).

- **Planar YCbCr / multi-plane dma-buf import** (ADR-0201,
  [ADR-0214](../adr/0214-video-sample-representation.md)). The canvas decodes
  NV12 and P010 using the producer's matrix and range when supplied.
  `tests/gfx/integration/test_dmabuf_ycbcr.c` compares three matrices and two
  ranges per supported format. Separate plane allocations require driver
  support and [producer verification](guides/release.md#linux-dma-buf-zero-copy-gate).

- **Retained-state destructor** (ADR-0198): `optics_ui_node_state(n, bytes,
  release)` runs `release` exactly once before the bytes are freed, at reap or
  `optics_ui_release`. Every built-in widget's state is plain data and passes
  `nullptr`, so only custom widgets that own resources call it with a
  destructor. Tests: `tests/ui/test_store.c` (`test_state_release`) and the
  store model, `tests/ui/store_model.h`, which also drives the fuzz harness.

## Open implementation and verification work

- **Presentation timing** (ADR-0187, stage 2). The public present ID and
  wait API and Win32/Cocoa display pulse capture remain open. The Wayland
  trace is diagnostic. See [hardware qualification](guides/release.md#wayland-hardware-qualification)
  for the distinction between estimated timestamps and display flips.
- **D3D12 and Metal 4 parity** (ADR-0212). Native device creation, canvas,
  presentation and readback live in `libs/gfx/src/native`. Raw compute,
  image effects, HDR and multi-frame overlap remain outside this path.
  See [platform requirements](cross-platform.md#platform-requirements).
- **Native transient surfaces** (ADR-0190 §4): no `wl_subsurface`, no layered
  window, no child `NSWindow`. Every overlay stays an in-surface layer.
- **UIA / NSAccessibility** (ADR-0191 §4): both transports are **implemented**
  — `src/win32/a11y.c` (UIA fragment root answered from `WM_GETOBJECT`, with
  Invoke/Toggle/ExpandCollapse/SelectionItem/Value patterns and
  `SetFocus` → `host.a11y_focus`) and `src/cocoa/a11y.m` (an
  `NSAccessibilityElement` graph rebuilt from the walk, `AXPress` →
  `host.a11y_activate`). **Neither is behaviourally validated yet**, which is
  the remaining gate, and both are marked so in their file headers:
  - Windows: compiled by the native `windows` CI lane (MSYS2 UCRT64). Needs
    Narrator/NVDA on hardware.
  - macOS: compiled by the `macos` CI lane only. Needs VoiceOver.
  Both consume the same platform-neutral mapping (`a11y_util.c`: affordances,
  UIA control types, AX roles), which *is* unit-tested on every platform, so the
  transports contain no role logic that could drift from AT-SPI.
- **Live-region platform transport** (ADR-0191 §4, still open): the **channel**
  is landed and tested; AT-SPI `Announcement`, UIA `NotificationEvent` and Cocoa
  `NSAccessibilityAnnouncementRequested` are gated on verifying the signal shape
  against a real a11y bus. The ui role vocabulary is complete — every
  `optics_ui_role` and every `OPTICS_UI_A11Y_*` state bit has a producer and an
  AT-SPI number — so those transports map it 1:1 with no vocabulary work left.

---

## Vulkan and CPU rasterization

**Device (Vulkan) path.** Every Canvas pass runs cleanly at single-sample 1x with
no MSAA attachment and no stencil attachment (`VK_FORMAT_UNDEFINED`). Geometry
reaches pixels by one of three routes:

| Route | Used for | Edge quality |
|---|---|---|
| Tiled analytic coverage (`CANVAS_PIPE_VECTOR`, `vk_submit_cover` + `canvas_tile_bin_*` / `canvas_tile_scan_*` compute pre-pass) | Path fills (nonzero and even-odd) and strokes across solid, linear/radial gradient, and image-pattern brushes (`OPTICS_GFX_BRUSH_IMAGE_PATTERN`), rotated/skewed/fractional rectangles, and rounded clips, across all 4 blend modes | Exact per-pixel area + analytical `.SampleGrad` image UVs; 80–155 distinct levels measured by `tests/gfx/integration/test_canvas_edge_quality.c` |
| Distance fields (`canvas_sdf.frag.slang`) | Circles, rounded rects, squircles and their ring strokes under a similarity transform | Exact |
| Axis-aligned integer fast path | Integer axis-aligned solid/gradient rectangles (batched via `submit_triangles`) and unclipped unrotated integer images (`CANVAS_PIPE_IMAGE`) | Pixel-aligned; preserves 2-draw rect batching |

**CPU path.** `backend_cpu.c` runs at native 1x resolution across all 4 blend
modes (`SRC_OVER`, `SRC`, `PLUS`, `MULTIPLY`) with `canvas_coverage_rasterize`
for both path fills and stroke outlines, `frag_sdf` for SDF primitives,
and 1x `optics_gfx_canvas_cpu_coverage` readback. Image draws remain GPU-only.

**Closed limits & retired legacy routes.**

1. **Tiled GPU compute rasterizer landed** (`canvas_tile_common.slang`,
   `canvas_tile_bin.comp.slang`, `canvas_tile_scan.comp.slang`, deferred pass
   batching in `canvas/vulkan/backend.c` with exact per-pixel-row suffix backdrops): the
   4096-segment and 64M-evaluation caps are deleted; `test_tile_b3_backdrop`
   and `test_canvas_edge_quality` verify paths >5k segments and strokes >4k edges.
2. **Dynamic flattening & stroking capacity landed**: `canvas_flatten_path` and
   `geometry_stroke.c` grow scratch buffers dynamically instead of dropping
   points past 2048 points / 64 contours.
3. **Image-pattern & rotated/fractional rect AA landed**: `OPTICS_GFX_BRUSH_IMAGE_PATTERN`
   and non-pixel-aligned rectangles route through `CANVAS_PIPE_VECTOR` while
   unclipped integer axis-aligned rects keep batched draws.
4. **Deleted ("retired") legacy paths**: the ear-clip tessellator (`geometry_tess.c`,
   its cache, and the installed "algorithm vault" copy, ADR-0173), the
   stencil-then-cover fallback (stencil and cover pipelines, the no-stencil
   canvas descriptor; its struct tag stays reserved), the MSAA option (canvas
   antialias enum, Vulkan MSAA attachment and pipeline sample axis), and CPU
   supersampling (the supersample field and its sample buffer).
