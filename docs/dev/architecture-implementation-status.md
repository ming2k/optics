# Architecture implementation status

This ledger tracks implementation and outstanding verification for the
five libraries. See the [platform matrix](cross-platform.md) for build
requirements, CI coverage and limits on each backend.

## Capabilities

**Landed (reachable from a non-test caller, test named):**

| Capability | What exists now | Test |
|---|---|---|
| Navigation | `optics_ui_nav_begin/end/push/replace/back/forward` with focus save/restore, bounded history, edge-triggered change (ADR-0188); `out_reachable` reports the routes the history can still reach, and the widget gallery disposes its controls-page icon once that page is not listed (ADR-0198) | `libs/ui/tests/patterns/test_nav.c` |
| Text insertion geometry ([ADR-0231](../adr/0231-text-insertion-geometry.md)) | [Rust caret queries](../../crates/optics-text/src/caret.rs) use shaped cells and ink edges from the text library. Ligature interiors use equal subdivisions. | [Caret geometry](../../libs/text/tests/test_text_caret.c), [styled spans](../../libs/text/tests/test_text_spans.c) |
| Indexed triangles ([ADR-0232](../adr/0232-portable-indexed-pass.md)) | The [Rust binding](../../crates/optics-gfx/src/indexed.rs) records a depth-tested pass before Canvas on full-damage SDR frames. See the [platform matrix](cross-platform.md) for backend limits. | [Vulkan](../../libs/gfx/tests/vulkan/test_indexed.c), [WebGPU](../../libs/gfx/tests/webgpu/test.mjs), [Rust lifecycle](../../crates/optics-gfx/tests/indexed.rs) |
| Paragraph layout (stages 1–3) | `uax14.c` + `optics_text_paragraph_layout` + line-aware caret queries; label and textedit are consumers (ASCII wrapper and textedit line helpers deleted); soft-wrapped editing, ellipsis truncation, justification with per-gap runs and `optics_ui_text_line.height/baseline` come from the engine (ADR-0186) | `libs/text/tests/test_uax14.c`, `test_text_paragraph.c`; `libs/ui/tests/widgets/test_textedit.c`, `test_text_containment`, `test_zero_alloc` |
| Introspection | `optics_ui_get_stats` (mid-build damage count is the last end's; includes `focused_id`, `active_id`, text atlas stats), `optics_ui_node_at`, `_child_count`, `_band`, `_paint_rect`, `_semantics`, `_style` (opt-in probe) (ADR-0189/0195) | `libs/ui/tests/test_devtools.c` |
| DevTools | `<optics/ui/devtools.h>`, `optics_ui_devtools`, `optics_ui_devtools_paint_overlay`, four panels (Elements, Rendering, Frame, Input & A11y), zero-damage visual overlays, Meson `-Ddevtools` compile-time gate, `optics_app_opts.devtools` (`OFF`/`ENV`/`ON`) + `Ctrl+Shift+I` / `Cmd+Option+I` (ADR-0195) | `libs/ui/tests/test_devtools.c`, `libs/app/tests/test_host_binding.c`; static Elements panel joins `libs/ui/tests/test_zero_alloc.c` |
| Layer bounds | `save_layer` bounds are authoritative in both backends; CPU layer storage pooled, area-bounded blend (ADR-0190) | `libs/gfx/tests/canvas/test_canvas_layer_bounds.c`, `test_display_list.c` |
| Announcement channel | `optics_ui_announce` / `take`, app sink, nav route titles (ADR-0191) | `libs/ui/tests/a11y/test_announce.c`, `test_nav.c` |
| Present timing (stage 1) | `surface_info.present_mode`; pacer names its clock; one monotonic clock `optics_window_now_ns` for every backend and the app shell (ADR-0187) | `libs/gfx/tests/canvas/test_offscreen.c`, `libs/window/tests/frame/test_display_pacer.c`, `libs/window/tests/test_clock.c` |
| Capability truth | `OPTICS_WINDOW_CAP_A11Y` is the linked bridge's answer, not a table literal (ADR-0191) | `libs/window/tests/test_capability.c` |
| Frame target | `optics_gfx_frame_get_target_info` (device-pixel extent + negotiated format, one snapshot); caller: `examples/getting_started/shader_window.c` builds its pipeline from it (ADR-0200) | `libs/gfx/tests/core/test_frame_target_info.c`, `test_shader_window_pixels.c` |
| Platform conformance | Wayland (headless `sway` + Lavapipe) and Win32 (real window + D3D12 WARP) Conforms-tier lanes with native input injection and `OPTICS_WINDOW_CAPTURE` pixel verification (ADR-0202) | `libs/window/tests/test_window_conformance.c` |
| Identity & frame diagnostics | Explicit widget identity rules, typed frame diagnostics, and C/Rust binding parity (ADR-0203) | `libs/ui/tests/test_devtools.c`, `crates/optics-ui` |
| Styled text spans | `optics_ui_label_opts.spans` for multi-span styled paragraphs in C and Rust, including `strikethrough`, zero-allocation `interactive` span hit-testing (`out_hovered_span`/`out_clicked_span`, `SpanHit`), `line_gap`, and container-width reflow (ADR-0204) | `libs/ui/tests/style/test_rich_label.c`, `crates/optics-ui` |
| Swapchain damage | Presenters use one gfx ledger and the WSI owns swapchain damage ([ADR-0205](../adr/0205-window-presenters-record-damage-in-the-gfx-ledger.md)) | `libs/window/tests/frame/test_present_damage.c`, `library_purity` |
| Pointer images | The window selector resolves host pins and UI hints. Dedicated Wayland cursor surfaces own their image updates ([ADR-0217](../adr/0217-wayland-cursor-surface-damage.md)) | `libs/window/tests/input/test_cursor.c`, `libs/window/tests/wayland/test_wayland_cursor.c`, `library_purity` |
| Linux desktop preferences | The Settings portal supplies startup values and typed changes. Theme and accessibility subscriptions share one watcher with independent lifetimes. | [Private D-Bus peer](../../libs/window/tests/test_portal_settings.c), [startup fallback](../../libs/window/tests/test_theme.c) |
| Window controls | C and Rust hosts read the applied frame owner and available controls. Wayland batches role changes until surface configure and pairs each acknowledgement with the frame being presented ([ADR-0218](../adr/0218-configured-window-frame-ownership.md)) | `libs/window/tests/wayland/test_wayland_toplevel.c`, `window_conformance`, `wayland_client_frame`, `wayland_configure_order` |
| Retained & host-cached upload buffers | `optics_gfx_upload_buffer` + `optics_gfx_frame_timestamp_uploads` for zero-staging-churn streaming uploads, explicit flush on host-cached memory, and GPU batch timestamps (ADR-0206, ADR-0207, ADR-0209) | `libs/gfx/tests/vulkan/test_upload_batch.c` |
| Custom font registration | `optics_ui_register_font_family` / `optics_ui_unregister_font_family` and `optics_text_register_font_family` / `optics_text_unregister_font_family` generational custom font families with ordered fallback chains and lifecycle reclamation across C and Rust (ADR-0208, [ADR-0228](../adr/0228-custom-font-fallback-chains-and-unregistration.md)) | `libs/text/tests/test_text_lifecycle.c`, `crates/optics-ui/tests/custom_fonts.rs` |
| Linux custom shader boundary | Retired `optics-sc` and runtime/SDK shader compilation; `<optics/gfx/shader_abi.h>` + offline SPIR-V via `optics_gfx_compute_pipeline_create` / `optics_gfx_graphics_pipeline_create` (ADR-0210) | `libs/gfx/tests/vulkan/test_compute.c`, `test_shader_window_pixels.c`, `spirv-val` (`--suite tooling`) |
| Straight sRGB color contract | `optics_gfx_color` (`0xAARRGGBB`) stores straight sRGB and premultiplies in linear light on entry; `optics_gfx_color_rgba_premul` retired; tests cover low-alpha monotonicity, straight sRGB on five drawing pipelines (ADR-0211), premultiplied images and output encoding | `libs/gfx/tests/core/test_math.c`, `test_canvas_cpu.c`, `libs/gfx/tests/canvas/test_canvas_render.c`, `test_canvas_consistency.c` |
| Native GPU boundary and shader targets | Zero graphics-API headers above `libs/gfx`; `optics_gfx_surface_native_desc` + backend-agnostic bindless/sampler in `<optics/gfx/core.h>`; internal `.slang` shaders migrated from BDA pointers to bindless storage buffers and verified against SPIR-V 1.6, DXIL SM 6.6, and Metal MSL (ADR-0212) | `library_purity`, [native shader checks](guides/testing.md#cross-platform-verification), `libs/gfx/tests/core/test_public_contracts.c` |
| Browser rendering | Static WASI CPU and WebGPU SDKs, versioned browser bridge and WGSL ([ADR-0215](../adr/0215-wasi-canvas-and-webgpu.md)) | [Installed SDK checks](guides/profile-wasi-canvas.md#verify-the-installed-sdks) |
| Wayland presentation diagnostics | The pacer uses compositor refresh feedback. The optional trace records the presentation clock, timestamp, sequence and flags. | `libs/window/tests/wayland/test_wayland_pace_trace.c`, `wayland_pace_collector_selftest` |
| Android NativeActivity & services | arm64-v8a API 33+ Vulkan backend, `OpticsActivity` Java IME and virtual accessibility provider, JNI `a11y_prefs`, and Rust `optics_window::android` bindings ([ADR-0225](../adr/0225-android-native-vulkan.md), [ADR-0230](../adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)) | `android_tooling`, `tools/android/check_sdk.py`, [Android qualification](guides/android-qualification.md) |
| Cascading popup menus | Multi-level popup menus (up to 16 levels) in one transient open-set with keyboard and pointer navigation ([ADR-0227](../adr/0227-cascading-popup-menus.md)) | `libs/ui/tests/patterns/test_menu.c` |
| Unified tooltips & placement physics | Single-tree `OPTICS_UI_BAND_TOOLTIP` realization, `OPTICS_UI_PLACE_TOOLTIP` / `OPTICS_UI_PLACE_BACKDROP` solving, default hit-transparency, presented-state damage baseline, and `OPTICS_UI_BAND_MODAL` focus trapping ([ADR-0229](../adr/0229-unified-single-tree-tooltips-and-placement-physics.md)) | `libs/ui/tests/widgets/test_tooltip.c`, `test_place.c`, `test_place_bands.c`, `test_zero_alloc.c`, `crates/optics-ui/tests/smoke.rs` |
| Pointer modality & touch scroll | `MOUSE`/`TOUCH`/`PEN` modality across `window`/`ui`/`app`/Rust, hover and tooltip suppression on touch, direct touch drag with dominant-axis slop, nested axis claiming, and momentum fling ([ADR-0230](../adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)) | `libs/window/tests/input/test_platform_input.c`, `libs/ui/tests/widgets/test_scroll.c`, `libs/ui/tests/widgets/test_tooltip.c` |
| Image fitting & button ellipsis | `optics_ui_image_fit` (`FILL`/`CONTAIN`/`COVER`), aspect-ratio sizing, safe Rust `Frame::picture` (`ImageBuilder`), and `optics_ui_button_opts.overflow` (`ButtonBuilder::ellipsis`) | `libs/ui/tests/render/test_text_containment.c`, `libs/ui/tests/render/test_ui_gpu_render.c`, `crates/optics-ui` |

**Public extension points and integration limits**

- **Semantic interaction feedback seam** (ADR-0213): `optics_ui_emit_feedback`,
  `optics_ui_take_feedback`, `optics_ui_stats.pending_feedback`,
  `optics_app_opts.feedback`, and Rust `FeedbackEvent` / `Ui::take_feedback` /
  `on_feedback` publish a bounded, zero-alloc interaction feedback ring for
  host-owned audio or haptic engines without pulling audio/haptic drivers into
  the core stack. Built-in widgets emit semantic events; host sinks are
  application-owned. Tests: `libs/ui/tests/input/test_feedback.c`,
  `libs/app/tests/test_host_binding.c` (`test_feedback_sink`), and
  `crates/optics-app/tests/headless_e2e.rs`
  (`headless_app_delivers_semantic_feedback_events`).

- **Planar YCbCr / multi-plane dma-buf import** (ADR-0201,
  [ADR-0214](../adr/0214-video-sample-representation.md)). The canvas decodes
  NV12 and P010 using the producer's matrix and range when supplied.
  `libs/gfx/tests/vulkan/test_dmabuf_ycbcr.c` compares three matrices and two
  ranges per supported format. Separate plane allocations require driver
  support and [producer verification](guides/release.md#linux-dma-buf-zero-copy-gate).

- **Retained-state destructor** (ADR-0198): `optics_ui_node_state(n, bytes,
  release)` runs `release` exactly once before the bytes are freed, at reap or
  `optics_ui_release`. Every built-in widget's state is plain data and passes
  `nullptr`, so only custom widgets that own resources call it with a
  destructor. Tests: `libs/ui/tests/store/test_store.c` (`test_state_release`) and the
  store model, `libs/ui/tests/store/store_model.h`, which also drives the fuzz harness.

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
  - Windows CI builds with MSYS2 CLANG64 and UCRT64. It still needs
    Narrator/NVDA tests on hardware.
  - A [previous macOS build](cross-platform.md#support-tiers) compiled the
    Cocoa transport. macOS CI is disabled. VoiceOver tests on hardware remain open.

  The shared mapping in `a11y_util.c` has unit tests for affordances, UIA
  control types and AX roles. Android also ships a virtual accessibility node
  provider (`libs/window/src/android/accessibility.c`) and JNI `a11y_prefs`
  (`libs/window/src/android/a11y_prefs.c`); full TalkBack workflows require
  separate device qualification. The platform transports need separate checks.
- **Live-region platform transport** (ADR-0191 §4, still open): the **channel**
  is landed and tested; AT-SPI `Announcement`, UIA `NotificationEvent` and Cocoa
  `NSAccessibilityAnnouncementRequested` are gated on verifying the signal shape
  against a real a11y bus. The ui role vocabulary is complete — every
  `optics_ui_role` and every `OPTICS_UI_A11Y_*` state bit has a producer and an
  AT-SPI number — so those transports map it 1:1 with no vocabulary work left.

---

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
