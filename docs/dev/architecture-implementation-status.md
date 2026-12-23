# Architecture implementation status

This ledger tracks the live capability closure program (ADR-0186 through
ADR-0213) and the active 2D rasterizer routes. It is updated in the same commit
as the code it describes. Historical pre-ADR-0174 ledgers for retired
subsystems (`libs/scene`, `libs/svg`, `libs/material`, `tools/gate`) live in
git history and the individual ADRs under `docs/adr/`.

## Capability closure program (2026-12-24)

ADR-0186 through ADR-0192 record the industrial-grade target for the twelve
capabilities the stack claims. This section is the status ledger for that
program; it is updated in the same commit as the code it describes.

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
| Platform conformance | Wayland (headless `sway` + Lavapipe) and Win32 (real window + Lavapipe) Conforms-tier lanes with native input injection and `OPTICS_WINDOW_CAPTURE` pixel verification (ADR-0202) | `tests/window/integration/test_window_conformance.c` |
| Identity & frame diagnostics | Explicit widget identity rules, typed frame diagnostics, and C/Rust binding parity (ADR-0203) | `tests/ui/test_devtools.c`, `crates/optics-ui` |
| Styled text spans | `optics_ui_rich_text` multi-span styled paragraphs in C and Rust (ADR-0204) | `tests/ui/test_rich_text.c`, `crates/optics-ui` |
| Presenter damage ledger | Window presenters record committed damage into the `gfx` frame ledger, enforced by `tools/check_library_purity.py` (ADR-0205) | `tests/optics/meson.build` (`library_purity`) |
| Retained & host-cached upload buffers | `optics_gfx_upload_buffer` + `optics_gfx_upload_timer` for zero-staging-churn streaming uploads, explicit flush on host-cached memory, and GPU batch timestamps (ADR-0206, ADR-0207, ADR-0209) | `tests/gfx/integration/test_upload_buffer.c`, `test_upload_batch.c` |
| Custom font registration | `optics_ui_register_font_family` / `optics_text_register_font_family` runtime font-family registration across C and Rust (ADR-0208) | `tests/text/unit/test_font_registration.c`, `tests/ui/test_custom_font.c` |
| Pure SPIR-V shader boundary | Retired `optics-sc` and runtime/SDK shader compilation; `<optics/gfx/shader_abi.h>` + offline SPIR-V via `optics_gfx_compute_pipeline_create` / `optics_gfx_graphics_pipeline_create` (ADR-0210) | `tests/gfx/integration/test_compute.c`, `test_shader_window_pixels.c`, `spirv-val` (`--suite tooling`) |
| Straight sRGB color contract | `optics_gfx_color` (`0xAARRGGBB`) stores straight sRGB and premultiplies in linear light on entry; `optics_gfx_color_rgba_premul` retired; low-alpha monotonicity and CPU/GPU parity locked across all 5 pipelines (ADR-0211) | `tests/gfx/unit/test_math.c`, `test_canvas_cpu.c`, `tests/gfx/integration/test_canvas_render.c`, `test_canvas_consistency.c` |
| Native GPU boundary & cross-native shader ABI (phases 1–3) | Zero graphics-API headers above `libs/gfx`; `optics_gfx_surface_native_desc` + backend-agnostic bindless/sampler in `<optics/gfx/core.h>`; internal `.slang` shaders migrated from BDA pointers to bindless storage buffers and verified against SPIR-V 1.6, DXIL SM 6.6, and Metal MSL (ADR-0212) | `tests/optics/meson.build` (`library_purity`, `shader_cross_targets`), `tests/gfx/unit/test_public_contracts.c` |

**Scaffolding (public and test-covered, but no non-test caller in this tree):**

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

- **Planar YCbCr / multi-plane dma-buf import** (ADR-0201): NV12 and P010
  imports, multi-plane modifiers and disjoint planes through
  `optics_gfx_image_import_dmabuf`; the canvas decodes YCbCr with the matrix the
  content primaries name. The consumer is an out-of-tree compositor. Test:
  `tests/gfx/integration/test_dmabuf_ycbcr.c` (BT.709 pixels; the disjoint path
  is refused by the development driver, and the BT.2020 decode is not
  pixel-asserted).

- **Retained-state destructor** (ADR-0198): `optics_ui_node_state(n, bytes,
  release)` runs `release` exactly once before the bytes are freed, at reap or
  `optics_ui_release`. Every built-in widget's state is plain data and passes
  `nullptr`, so only custom widgets that own resources call it with a
  destructor. Tests: `tests/ui/test_store.c` (`test_state_release`) and the
  store model, `tests/ui/store_model.h`, which also drives the fuzz harness.

**Specified, not landed (no header symbol exists yet; a status claim requires
its gate):**

- **Presentation timing** (ADR-0187, stage 2): the
  `OPTICS_GFX_DEVICE_FEATURE_PRESENT_TIMING` bundle (present id/wait) and its
  public surface, captured `wp_presentation` presented timestamps, and real
  Win32/Cocoa pulse capture, gated on a headless-weston windowed lane. Stage 1
  (mode reporting, named clock, one monotonic clock) is landed and tested; no
  present-id/wait/timing symbol exists in the headers.
- **Native D3D12 (Windows) & Metal 3/4 (macOS) backends** (ADR-0212, phases 4–5):
  the graphics-API-agnostic boundary above `gfx` and the cross-native Slang
  shader ABI (SPIR-V 1.6, DXIL SM 6.6, MSL) are landed and gated; the native
  D3D12 (WARP + Debug Layer) and Metal 3/4 (`CAMetalLayer`) `gfx` backend
  implementations remain planned (Windows and macOS currently run on the
  transitional Vulkan/MoltenVK path).
- **Native transient surfaces** (ADR-0190 §4): no `wl_subsurface`, no layered
  window, no child `NSWindow`. Every overlay stays an in-surface layer.
- **UIA / NSAccessibility** (ADR-0191 §4): both transports are **implemented**
  — `src/a11y_win32.c` (UIA fragment root answered from `WM_GETOBJECT`, with
  Invoke/Toggle/ExpandCollapse/SelectionItem/Value patterns and
  `SetFocus` → `host.a11y_focus`) and `src/a11y_cocoa.m` (an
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

## 2D rasterizer: what is live (2026-11-16)

**Device (Vulkan) path.** Every Canvas pass runs cleanly at single-sample 1x with
no MSAA attachment and no stencil attachment (`VK_FORMAT_UNDEFINED`). Geometry
reaches pixels by one of three routes:

| Route | Used for | Edge quality |
|---|---|---|
| Tiled analytic coverage (`CANVAS_PIPE_VECTOR`, `vk_submit_cover`, `vk_submit_cover_triangles` + `canvas_tile_bin_*` / `canvas_tile_scan_*` compute pre-pass) | Path fills (nonzero and even-odd) and strokes across solid, linear/radial gradient, and image-pattern brushes (`OPTICS_GFX_BRUSH_IMAGE_PATTERN`), rotated/skewed/fractional rectangles, and rounded clips, across all 4 blend modes | Exact per-pixel area + analytical `.SampleGrad` image UVs; 80–155 distinct levels measured by `tests/gfx/integration/test_canvas_edge_quality.c` |
| Distance fields (`canvas_sdf.frag.slang`) | Circles, rounded rects, squircles and their ring strokes under a similarity transform | Exact |
| Axis-aligned integer fast path | Integer axis-aligned solid/gradient rectangles (batched via `submit_triangles`) and unclipped unrotated integer images (`CANVAS_PIPE_IMAGE`) | Pixel-aligned; preserves 2-draw rect batching |

**CPU path.** `backend_cpu.c` runs at native 1x resolution across all 4 blend
modes (`SRC_OVER`, `SRC`, `PLUS`, `MULTIPLY`) with `canvas_coverage_rasterize`
for both path fills and stroked triangle meshes, `frag_sdf` for SDF primitives,
and 1x `optics_gfx_canvas_cpu_coverage` readback. Image draws remain GPU-only.

**Closed limits & retired legacy routes.**

1. **Tiled GPU compute rasterizer landed** (`canvas_tile_common.slang`,
   `canvas_tile_bin.comp.slang`, `canvas_tile_scan.comp.slang`, deferred pass
   batching in `backend_vk.c` with exact per-pixel-row suffix backdrops): the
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
5. **Unverified platform note**: Objective-C `libs/window/src/app_cocoa.m` was
   audited at source level for header compatibility (`optics_gfx_canvas_desc` /
   `optics_gfx_canvas_pass_desc`), but Cocoa compilation and runtime behavior remain
   unverified on this Linux host.
