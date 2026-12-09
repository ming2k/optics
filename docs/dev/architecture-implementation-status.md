# Architecture implementation status

> Historical ledger. This document records what was implemented and verified
> before the ADR-0162 test migration. Commands and guardrail filenames under
> `tools/gate` and `tools/guardrails/` were retired with that migration; current
> verification is `meson test -C build --suite ...` plus the `tools/check_*.py`
> gates. Treat the validation snapshots below as decision history, not a current
> runbook.
>
> [ADR-0174](../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
> retired `libs/scene`, `libs/svg`, `libs/material`, and the `gfx` 3D scene core.
> Rows below that describe them (materials, scene vector draws, SVG) are
> history only; that code and its tests no longer exist.

## Capability closure program (2026-11-30)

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

**Scaffolding (public and test-covered, but no non-test caller in this tree):**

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

- **Paragraph layout** (ADR-0186, **Accepted**): stages 1–3 landed — UAX#14
  line breaking, `optics_text_paragraph_layout`, line-aware caret queries, the
  label and textedit consumers (ASCII-space wrapper and textedit line helpers
  deleted), soft-wrapped editing, ellipsis truncation, per-gap justification
  with run offsets, and the `optics_ui_text_line` `height`/`baseline` fields.
  The pair table is pinned by a 400-pair conformance test.
- **Presentation timing** (ADR-0187, stage 2): the
  `OPTICS_GFX_DEVICE_FEATURE_PRESENT_TIMING` bundle (present id/wait) and its
  public surface, captured `wp_presentation` presented timestamps, and real
  Win32/Cocoa pulse capture, gated on a headless-weston windowed lane. Stage 1
  (mode reporting, named clock, one monotonic clock) is landed and tested; no
  present-id/wait/timing symbol exists in the headers.
- **Native transient surfaces** (ADR-0190 §4): no `wl_subsurface`, no layered
  window, no child `NSWindow`. Every overlay stays an in-surface layer.
- **UIA / NSAccessibility** (ADR-0191 §4): both transports are **implemented**
  — `src/a11y_win32.c` (UIA fragment root answered from `WM_GETOBJECT`, with
  Invoke/Toggle/ExpandCollapse/SelectionItem/Value patterns and
  `SetFocus` → `host.a11y_focus`) and `src/a11y_cocoa.m` (an
  `NSAccessibilityElement` graph rebuilt from the walk, `AXPress` →
  `host.a11y_activate`). **Neither is behaviourally validated yet**, which is
  the remaining gate, and both are marked so in their file headers:
  - Windows: compile-checked for x86_64-windows-gnu by
    `tools/ci/zig-win32-check.sh` (the same bar `app_win32.c` meets). Needs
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

This section is current and supersedes the per-ADR rows below wherever they
disagree.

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

---

Updated 2026-11-10. This matrix tracks the requirements in ADR-0089 through
ADR-0094 and the curve-rendering program ADR-0115 through ADR-0117. Acceptance
of an ADR is a design decision, not implementation acceptance. The earlier
blanket `Complete` declarations were not supported by code and contract tests
and have been withdrawn. Shader paths reflect the Slang migration (ADR-0156).

## Implemented and covered

| Contract | Implementation | Evidence |
|---|---|---|
| Published command ownership | Encoder-owned paths, glyph quads and cropped host coverage; shared immutable child lists with bounded nesting and isolated child state | `tests/gfx/unit/test_display_list.c`: relocated capture, glyph ownership, child ownership/placement, nesting, expanded execution budgets and sticky failures |
| No native-memory serialization protocol | Removed serialization/deserialization exports and the raw-struct format; no compatibility aliases | Installed `gfx/canvas.h`, generated symbol reference |
| One ui visual publication path | Removed the live-tree render call, the borrowed draw-list accessor, live-tree Canvas replay, and ui's Canvas segment cache. Snapshots capture visuals, text contours, icons, images, tooltips and leaving nodes | `tests/ui/test_record_replay.c`, `test_ghost.c`, `test_button.c`; window Wayland/Win32/Cocoa and Rust ui migrated |
| Explicit presentation activation | Snapshot-owned bounds, clips, overlay order and semantic strings; context and node-incarnation validation; input, scrollbar hit geometry and accessibility consume activated metadata | `tests/ui/test_snapshot.c`: delayed presentation, old geometry, old semantic content, foreign snapshot rejection, replay after UI destruction |
| Failed publication cannot publish partial visuals | Subtree compiler and text recorder propagate failures; scratch is restored; child cache replacement occurs only after successful capture | `tests/ui/test_snapshot.c`: scratch failure, empty output, successful retry |
| Unpresented work stays dirty | Visual revision and presentation baseline are separate from cache creation | `tests/ui/test_snapshot.c`: unpublished content remains dirty |
| Headless activation is explicit | Test hosts publish and activate through a fixture; build-only hashing tests do not publish fake resource handles | `tests/support/ui_test.h`, `test_drawlist_hash.c` |
| Frame-level resource retention & retirement | Frames track referenced samplers and display lists during recording and submission; in-flight execution holds ownership through fence retirement even if caller immediately releases handles | `tests/gfx/integration/test_sampler.c`: sampler and display list frame tracking across begin/draw/release/submit/present |

`optics_ui_snapshot_create` reads the mutable UI after `optics_ui_end`; it must not run
concurrently with UI mutation. Retaining a published snapshot owns its captured
visuals and metadata. GPU image, sampler, and display list retention protects object
lifetime through frame completion, not arbitrary external mutation of underlying buffers.

## Remaining acceptance work

| ADR | Status | Required work before completion |
|---|---|---|
| 0089 | In progress | **Landed:** RenderPlan IR and pure validator — target contract, resource handle/version/access/region/dependency declarations, cycle/unordered-read/write-conflict/capability/budget checks (`tests/gfx/unit/test_render_plan.c`); the Canvas pass compile gate (ADR-0089 1B-1) — `optics_gfx_canvas_begin` records the target contract, write access, damage region and sequential pass dependency, and rejects an invalid plan before opening the backend pass; deferred effect registration (ADR-0089 1B-2A) — each effect is an `EFFECT` node with explicit read/write accesses and provider dependencies, while `optics_gfx_plan` retains only execution-side state; and upload/presentation nodes (ADR-0089 1B-2B) — managed staging → image copies are `UPLOAD` nodes with staging reads and destination writes, the content → acquired presentation copy is an `OUTPUT` node, and Canvas draws append sampled-image reads with producer dependencies. **Remaining:** compile scene and material work into the plan; introduce the single submission owner; switch backend execution to the plan and delete direct Canvas execution plus the independent planner. |
| 0090 | In progress | **Landed:** dynamic image input slots — `optics_gfx_encoder_draw_geometry_opts.slot`, `optics_gfx_display_list_input_mask`, and slot bindings on `optics_gfx_canvas_submit_display_list` validate every declared slot before execution (`tests/gfx/unit/test_display_list.c`); pinned-content budgets — `optics_gfx_encoder_desc.max_retained_bytes` refuses publication above the budget and `optics_gfx_display_list_retained_bytes` exposes the total (`tests/gfx/integration/test_canvas_render.c`); immutable owned-image snapshots — `optics_gfx_image_snapshot` plus copy-on-write in `optics_gfx_image_update_region` keep an already-recorded list on its old pixels after the original is updated; explicit dma-buf ownership leases — borrowed imports refuse snapshotting (`tests/gfx/integration/test_dmabuf.c`), exclusive imports are immutable and snapshottable; and shared immutable color state — ICC/LUT/params survive a snapshot/COW split without duplication (`tests/gfx/integration/test_canvas_render.c`). **Remaining:** exhaustive allocation-failure injection outside the image/sampler/buffer lanes. Snapshot OOM, the full LUT image/view/bindless/params construction sweep, and sampler/buffer construction sweeps are covered in `tests/gfx/integration/test_hostile_allocator.c`; LUT pixel parity across COW is covered in `tests/gfx/integration/test_color_management.c`; concurrent snapshot/update is serialized per device and pinned by `test_canvas_render`, and the last-reference release rule is documented in `<optics/gfx/core.h>`. Serialization remains outside this ADR's scope and requires its own protocol ADR. |
| 0091 | In progress | Exhaustive backend capability validation, nested effects and group reference images, optimizer/reference equivalence and numeric edge-case tests. ui opacity is applied once to each node's own visual group; children independently capture the build-time opacity setting. |
| 0092 | In progress | Explicit access dependencies, staging/destination/descriptor lifetimes, completion-driven retirement and budget diagnostics. Text capture still uses physical atlas allocations; logical glyph versions and compilation-time realization remain outstanding. Atlas epoch counters alone do not satisfy this contract. |
| 0093 | In progress | Complete the plan/session/submission state machines and all unsafe-import and delayed-completion cases. Existing borrow checks and owning Rust snapshots cover only part of the contract. |
| 0094 | In progress | Complete resource/font dependency keys and retained-memory budgets. Audit remaining specialized interaction state (IME/focus/virtualized widgets) against delayed presentation and complete custom-visual/animation/backend pixel coverage. |

## Curve-rendering program (ADR-0115 through ADR-0117)

The analytic rasterization stack is **landed** on both Vulkan (`CANVAS_PIPE_VECTOR`
with GPU compute 16x16 tile binning/scan) and CPU (1x `canvas_coverage_rasterize`
across all blend modes and strokes). The legacy ear-clipping tessellator
(`geometry_tess.c`, its cache), stencil fallback (`ADR-0014`), pass-scoped
MSAA (`ADR-0071`) and CPU supersampling are **retired** (deleted from headers
and implementation). `geometry_stroke.c` expands stroke outlines into
positively oriented convex contours that go through the same `submit_cover`
as fills, at 1x analytic coverage (ADR-0173; `tests/gfx/unit/test_canvas_stroke_pieces.c`). `ui` icon masks (`ADR-0112`) bake via 1x
`optics_gfx_canvas_cpu_coverage`.

| ADR | Status | Required work before completion |
|---|---|---|
| 0115 | Kernel + flattening landed; stroker retained by decision | **Landed:** the curve kernel (`libs/gfx/src/curve/curve.c`, `<optics/gfx/curve.h>`) — exact-bound cubic reduction with inflection/cusp splitting, Wang segment counts, analytic offset, closed-form retrograde interval, ray/winding coverage primitives, and the `optics_gfx_curve_cover` value, plus a supersampled `optics_gfx_curve_cover_coverage` used for cross-route validation; verified by `tests/gfx/unit/test_curve.c`. **Landed:** the flattening consumer — `geometry_flatten.c` (recursive De Casteljau) is **retired** (deleted); `curve_flatten.c` grows contours/points dynamically (`canvas_flatten_path`). **Closed by decision, not deferred:** the segment-based stroker rewrite (`geometry_stroke.c` retained, emitting into dynamically-grown scratch and rasterized via `submit_cover_triangles`). |
| 0116 | Landed (MSAA option, stencil fallback & CPU supersample retired) | Sequenced by [ADR-0119](../adr/0119-coverage-seam-migration-staged-plan.md). **Landed:** 1x analytic coverage on both Vulkan and CPU backends across all 4 blend modes, fills, strokes, rotated/fractional rects, and image-pattern brushes (`test_canvas_edge_quality`, `test_canvas_coverage_ceiling`, `test_canvas_cpu`). **Retired:** the canvas antialias option and MSAA 4x attachment and sample variants, the stencil attachment and pipelines, the ear-clip tessellator (`geometry_tess.c`) and its cache, and CPU supersampling. |
| 0117 | Landed | **Landed:** `OPTICS_GFX_MATERIAL_VECTOR` in `libs/gfx/src/scene/` (`scene.h`, `scene.c`, `scene_vector.vert.slang`, `scene_vector.frag.slang`). Reconstructs exact analytic vector coverage in screen space under arbitrary 3D perspective transforms via screen-space Jacobian derivatives (`dFdx`/`dFdy`) without baking (INV-SCV-01), with object-space curve inputs (INV-SCV-02), proven projective-correctness (INV-SCV-03: measured **107 distinct coverage levels** in `test_scene_vector.c` under 3D perspective foreshortening and rotation), shared ray-cast semantics with `curve` (INV-SCV-04), and strict module isolation from `canvas` (INV-SCV-05). |
| 0120 | Landed | GPU compute 16×16 tile binning, exclusive prefix offset scan, per-pixel-row suffix winding backdrop (`canvas_tile_common.slang`, `canvas_tile_bin.comp.slang`, `canvas_tile_scan.comp.slang`), and deferred pass recording in `backend_vk.c` with growable device-local tile scratch; **retired** the fixed cover segment cap (4096) and triangle budget (64M), ear-clip tessellator, stencil fallback, and MSAA option (`test_tile_b1_upload`..`test_tile_gpu_compute`, `test_canvas_edge_quality`). |
| 0118 | Landed (shear fallback is by design) | **Landed:** the Slang fields are consolidated into `libs/gfx/include/optics/gfx/shaders/optics_gfx_sdf.slang` — round-rect, ring and **squircle** — included by `canvas_sdf.frag.slang`, `canvas_image.frag.slang` and the five materials (nine copies → one, snippet tracked as a build dependency); `optics_gfx_sdf_squircle` completes the C set and `liquid_glass.comp.slang` consumes it (material output unchanged). **INV-SDF-06 closed:** `optics_gfx_path_add_squircle` draws the field's corner arc as two cubics per corner from a Schneider fit (curvature 0 recovers the classic two-cubic circle constant 0.265216 to 5 decimals). **INV-SDF-03 landed:** `OPTICS_GFX_GEOM_SQUIRCLE` (solid, SRC_OVER, similarity transform) evaluates the field instead of flatten + tessellate; `draw_sdf_rrect` became `draw_sdf_shape`, the field is evaluated in **shape space** through the inverse linear part so **rotation and uniform scale are exact**, and the extra state rides the free `image_src[2..3]` / `grad_from` / `grad_to` slots (no ABI or pipeline change). Verified by `test_canvas_squircle` (path↔field deviation ≤ 0.3 % of r; analytic vs tessellated agree with zero wrong-side pixels, including under rotation and rotation×scale, with a shear case as the negative control). **Remaining:** the coverage bake is not yet exposed as the explicit opt-in INV-SDF-04 requires; shear and anisotropic scale fall back to tessellation by design. |
| 0121 | Landed | **Landed:** Algorithm Vault pattern formalized; unified 16-byte `optics_gfx_segment` hardware currency in `<optics/gfx/curve.h>` and `canvas_tile.h`; single Slang analytic vector evaluation kernel `libs/gfx/include/optics/gfx/shaders/optics_gfx_vector_eval.slang` included and evaluated across both `canvas_vector.frag.slang` (2D) and `scene_vector.frag.slang` (3D perspective), eliminating mathematical divergence across rasterization stages (INV-VAULT-03). |
| 0122 | Landed across Wayland, Win32, Cocoa | **Landed:** platform-neutral pacing core `libs/window/src/display_pacer.{h,c}` (pure: no clock, platform headers or allocation; proven by `tests/window/test_display_pacer.c`, 16.5k checks) owning the paint/skip/quiesce decision and the poll budget, with a hard `wait >= 1 ns` postcondition while non-quiescent (INV-PACE-03). Landed across all backends: Wayland paces from `wl_surface.frame` grants with `wp_presentation_feedback` + `wl_output.mode` refresh discovery; Win32 queries display refresh dynamically via `EnumDisplaySettings`; Cocoa queries refresh via CoreGraphics `CGDisplayModeGetRefreshRate`; all backends evaluate INV-PACE-04 simulation/presentation time; hardcoded `ACTIVE_PERIOD_NS` and `last_render_ns` are completely eradicated. **Verified live** on Wayland (3072x1920 @ 120.000 Hz panel): ~120 fps while animating, exactly one paint across an entire static phase, and media skip-render at 3.5% of one core (`tools/probes/frame_skip_demo.c`). |
| 0123 | Landed on Wayland, Win32, Cocoa | **Landed:** `optics_ui_damage_rects` computing tight visual damage bounding boxes across dirty nodes, tooltips, and carets, clipped to the layout viewport (`tests/ui/test_repaint.c`); incremental damage dynamic rendering pass clipping (`render_offset_x/y`, `render_width/height`) and `wl_surface_damage_buffer` across all three backends (the per-rect `wl_surface_damage_buffer` was later removed: compositor damage now travels only through the WSI's `VkPresentRegionsKHR`, [ADR-0205](../adr/0205-window-presenters-record-damage-in-the-gfx-ledger.md)); hardware dual-plane subsurface composition (`wl_subcompositor` + `wl_subsurface` with premultiplied alpha) on Wayland, physically isolating Host Canvas (`cfg->paint`) from UI chrome (`[INV-COMP-01]`, `[INV-COMP-03]`); and persistent Material Backdrop Boundary caching in `optics_material_backdrop_layer_filter` skipping compute passes on static scenes (`[INV-COMP-04]`, verified by `tests/material/integration/test_backdrop_layer.c`). **Invalidation corrected by [ADR-0137](../adr/0137-caller-declared-backdrop-layer-revisions.md):** the cache key is now a caller-declared content revision (`optics_material_backdrop_layer_revision`) instead of descriptor bytes plus image handles, which were constant across repaints. **Verified live** on Wayland: media skip-render CPU reduced to 1.0% of a single core. |
| 0124 | Landed on Wayland, Win32, and Cocoa | **Landed:** lockless triple-buffered snapshot handoff mailbox `libs/window/src/frame_mailbox.{h,c}` (`optics_window_frame_mailbox`), proven by concurrent multithreaded producer-consumer stress tests (`tests/window/test_frame_mailbox.c`) validating wait-free atomic snapshot exchange without hot-path locks (`[INV-THREAD-01]`, `[INV-THREAD-02]`); and active presentation worker thread dispatch (`wp_presenter_thread_main`) in all three backends, isolating Vulkan swapchain presentation and command submission from the UI event loop. The legacy live-canvas paint callback is deleted; `optics_window_record_fn` is the only host-canvas path, and the no-presenter-thread fallback submits the same immutable display list through the canvas. |

The code changes above are internal migration steps. They do not establish
whole-architecture completion, a compatibility window, performance improvement,
formal verification, or completion of the remaining GPU lifetime contracts.

## Validation (2026-09-15)

- C suite excluding benchmarks: 124/124 passed.
- ASan/UBSan: DisplayList, snapshot and scrollbar contract tests passed;
  ghost and replay tests also passed in the earlier sanitizer run.
- gfx and ui Rust workspaces: tests and doctests passed.
- Windows cross-compilation: changed encoder, snapshot, scrollbar and window
  Win32 translation units passed. Native macOS runtime behavior was not tested.
- Full library clang-tidy scan found one encoder dead store; it was removed
  and the encoder then passed a focused scan. No other library findings.
- Generated symbol reference freshness and whitespace checks passed.

These checks cover the implemented contracts above; they are not evidence
for the unimplemented RenderPlan or GPU retirement contracts.

## Observation plane program (ADR-0129 through ADR-0131)

| ADR | Status | Evidence and remaining work |
|---|---|---|
| 0129 | Landed | **Landed:** `<optics/gfx/observe.h>` + `libs/gfx/src/core/observe.c` — one allocation ledger, three scopes (`DEVICE` / `CONTEXT` / `PROCESS`), four capabilities. Counting is unconditional and allocation-free; naming, pass labels and creation-site capture are gated by `-Dobserve_attribution`, whose *absence* is verified mechanically by `tools/check_leaks.py` (`lint`, capability check). Rows are content-hashed so a test binary, host or binding can read rows interned by `liboptics_gfx` (pointer identity would have made the ledger write-only from outside the library). Process-scope rows live in a process-global ledger because a display connection and wakeup eventfd exist before any device and must stay attributable after it is gone. **Landed:** the host funnel (`optics_gfx_internal_alloc`), the `VkDeviceMemory` domain (`optics_gfx_vk_deallocate`), `bindless`, and the `ui`, `text` and `window` funnels. `optics_gfx_device_wait_idle` now drains the retire FIFO (it previously only advanced the watermark, leaving retired objects parked until the next submission) — that gap is why leak assertions on live counts needed tolerances. **Corrections made after self-audit:** (a) row interning was keyed by pointer identity, which made the ledger unreadable from outside `liboptics_gfx` — now content-hashed; (b) `row_count` was a plain `uint32_t` read lock-free by reporters — a data race that could expose a half-initialised row, now a release-published atomic; (c) creation sites were `__FILE__ ":" __LINE__` per call site, putting five literals in a default build contrary to this ADR's own promise — replaced by the closed `optics_gfx_site` vocabulary in `<optics/gfx/observe_sites.h>`, verified at zero literals in the shipped object; (d) `optics_gfx_observe_frame_drain_check` was wrapped in a debug-only preprocessor guard no build defined, so the check was a `return true` stub — the branch is gone and a real `OPTICS_GFX_LIFETIME_FRAME` kind (the UI frame, opened in `optics_ui_begin` and closed in `optics_ui_end`) exercises it; (e) the process ledger is now drained by the Wayland backend, and `window` fd handling moved from six raw call sites plus `theme_watch_portal.c` onto `fd_observe.h`, with raw `close`/`dup` and `__FILE__` site strings now failing the guardrail. **Remaining:** `OPTICS_GFX_OBSERVE_PASS_LABELS` (command-buffer section labels) is declared and gated but not emitted — it is the only declared capability still without a consumer, and `tools/gate check leaks` does not yet require it; full call-stack capture is rejected by decision (ADR-0129 alternative 4), not deferred. |
| 0130 | **Landed** (2026-12-05, after a year of being claimed) | `tools/check_leaks.py` (`lint` suite, plus `leak_coverage_selftest`): the inventory is derived from `libs/*/include`, every public `_create` needs a lane (`tools/config/leak-lanes.toml`, resolved to a function that calls both the constructor and its release) or an exemption with a reason and a `replaces` reference (`tools/config/leak-exempt.toml`), every kind needs a release twin or a declared `no_release_twin`, and the capability check reads the *build* (option record + compiled `observe.c` symbols) so a debug-only capability cannot ship in release. Current state: 18 public kinds, 11 laned, 7 exempted. The inventory forced the ledger debt shut: `vk_cmd`/`vk_fence` are now recorded from all 53 call sites, `vk_surface` is recorded by the window backends, and `vk_shader` left the vocabulary in favour of a gate-enforced `temporary` pairing. `[INV-ARCH-LEDGER]` stays retired (a tag would re-introduce the bureaucracy `invariants.md` removed); the substance is the script. |
| 0131 | Landed | `optics_gfx_bindless_pool` gains a `capacity`-bit occupancy map (3 KiB per device at default sizes). `slot_free` refuses a slot that is not live, logs it, and leaves the free stack untouched; previously a duplicated release pushed the index twice, after which two registrations popped the same slot and one resource was silently re-pointed at the other. Slot rows are also counted in the ledger, so a leak is attributable and a duplicate release trips the unmatched-release counter. Covered by `lane_bindless_double_release` in `test_resource_leak.c`. **Rejected:** generational tags in the handle — the low 28 bits are a shader-visible index, so generation bits would be a cross-library shader ABI break for a hazard the bitmap already removes at zero cost. |

### Leak-lane revalidation (2026-11-02)

- `tests/gfx/integration/test_text_atlas_leak.c` had never executed: its body
  was guarded by `OPTICS_GFX_TEXT_HAVE_FTHB`, a macro no build defines (the library
  uses the text build flag). It reported `0/0 passed` and was the only test that
  ever caught the page-0 atlas leak. Now `46/46`.
- Its `<= baseline + 2` assertion is replaced by an exact sequence property:
  between clears, `bytes_in_use` must decrease at least once. Verified in both
  directions — with the historical `if (old && p > 0)` bug reintroduced the
  lane fails on 6/6 runs with a ledger report naming the live
  `vk_memory` row; with the fix restored it passes 10/10. Monotonic
  non-decreasing in-use bytes is the leak signature; bounded working-set
  oscillation is not.

### Validation (2026-11-02)

- The guardrails of the time (format, boundary, lockstep, stdout, symbols,
  leaks, docs) were green.
- C suite excluding benchmarks: 157/159. The two failures are environmental
  and pre-existing: `device_hardware` asserts a non-CPU device (lavapipe is a
  CPU device by definition) and `tile_gpu_compute` segfaults under lavapipe.
  Neither is affected by this work.
- Attribution gating verified by building both configurations and comparing
  the shipped object: the name-format machinery is present only with
  `-Dobserve_attribution=true`.

## Attribution completion (ADR-0132 through ADR-0134)

All four `optics_gfx_observe_capability` bits now have consumers outside the ledger,
and the guardrail enforces that rather than trusting the ADR.

| ADR | Status | Evidence |
|---|---|---|
| 0132 | Landed | Debug names are derived per live instance from the ledger (`vk_image#5`, `vk_buffer#12`) and rendered into per-slot row storage, so the driver can never receive a pointer into dead stack. The previous five call sites passed `char buf[80]` to `vkSetDebugUtilsObjectNameEXT`, which relies on the driver copying the string; that pattern is deleted. Verified in an attribution build: 40 concurrently live 2x2 images all created, distinct instance ids retained through ring recycling, all released, no leak rows. |
| 0133 | Landed | `OPTICS_GFX_OBSERVE_PASS_LABELS` rides `optics_gfx_frame_begin_pass`/`end_pass` — the one seam every GPU backend routes through — so Vulkan canvas, tile-compute coverage and scene are labelled without touching a backend file, and the CPU rasterizer has no command buffer to label and needs no `#ifdef`. `optics_gfx_pass_desc` gained `label` (append; ABI guard unchanged). Function pointers are gated twice: capability bit *and* `VK_EXT_debug_utils` actually advertised. |
| 0134 | Landed | Per-material kinds (`filter_mica`, `filter_frosted`, `filter_acrylic`, `filter_liquid_glass`, `filter_backdrop_layer`, owner `material`) and `scene`'s `scene` kind. `optics_scene` now retains its device — it previously could not settle a row at all, which is the structural reason it was skipped. `tests/material/integration/test_material_leak.c` asserts per material that the material row and the gfx-owned `vk_image`/`vk_pipeline` rows both return to their exact previous counts. |

**Fixed because the new guardrail failed on it:** `optics_gfx_observe_instance_of`
and the name ring were dead on arrival — the ring stored per-instance ids but
every slot shared one name buffer, so instance N+1 overwrote the string instance
N had given the driver. Slots now own their storage, `optics_gfx_observe_entry`
exposes `instance`, and `optics_gfx_observe_name_object` and
`optics_gfx_vk_cmd_begin_label` have consumers so neither is a switch nobody reads.

**Still open, recorded not hidden:** material (5 sites), ui (4) and glyph (32)
allocate with libc rather than `optics_gfx_device_alloc`, contrary to the contract at
`core.h:711`. That is a real defect, orthogonal to leak detection, and needs its
own change with its own measurement. `OPTICS_GFX_OBSERVE_SITES` consumers exist but no
kind currently declares a non-`OPTICS_GFX_SITE_NONE` slot beyond gfx's own creators.

## Host-allocation contract (ADR-0135, ADR-0136)

The `core.h` rule that peer code must allocate through the device allocator is
now enforced and tested, and the funnel carries ownership so adoption does not
regress attribution.

| Item | Result |
|---|---|
| `optics_gfx_device_alloc` | Descriptor form carrying `owner`/`kind`/`scope`. Positional form deleted (intentional ABI break; no `_ex` tier). |
| `optics_gfx_device_free` | Same descriptor; the pair is repeated because a host may free from a different call site. A mismatch is reported as an unmatched release. |
| `optics_gfx_allocator.realloc` | **Deleted.** No library ever called it; `optics_gfx_arena` only defined it. Growth is allocate-copy-free, which the ledger can observe. |
| material | 5 filters migrated; a leaked filter is now attributed to `material/material`, not `gfx/core`. |
| ui | funnel migrated; icon-mask cache and snapshot nodes migrated with real device reach. |
| glyph | cache, atlas, itemize and layout migrated (66 sites). Platform-interop TUs (47 sites) stay on libc **by rule**, because they allocate foreign objects freed inside the foreign API. |
| Guardrail | Raw `malloc`/`calloc`/`realloc`/`free` in `material`/`ui`/`text` fails `tools/check_leaks.py`, except in device-less files declared in `DEVICE_LESS_FILES` and only on lines carrying a marker from a **closed** vocabulary (`process-registry`, `no-device`, `paired-platform`, `transient`). A context-bound file cannot silence itself. |
| Contract test | `tests/gfx/integration/test_hostile_allocator.c` installs an allocator that tags every block, poisons frees, counts bytes, and can fail the Nth allocation. It requires material and ui traffic to pass through it and asserts zero live bytes at teardown. |

### Bugs the migration exposed (all pre-existing, all fixed)

1. **`optics_ui_snapshot_release` reached back through `ui *`.** A snapshot's last
   release can arrive from a host after `optics_ui_release`, so the old
   `snapshot->ui` would have been a use-after-free the moment anyone held a
   snapshot past context teardown. The snapshot now retains its **device**
   instead — refcounted, and the lifetime the snapshot actually needs.
2. **The device-less allocation path returned unzeroed memory.** `calloc` became
   `malloc` in the fallback, turning a zero-initialised snapshot struct into
   garbage. This crashed 56 ui tests immediately and was caught within the same
   iteration.
3. **`optics_gfx_arena` carried a `realloc` member it never called** — deleting it was
   the only way to make the allocator struct honest.

### Verified

- The guardrails of the time: 7/7 green.
- C suite: 160/162. The two failures are environmental and pre-existing
  (`device_hardware` asserts a non-CPU device on lavapipe; `tile_gpu_compute`
  segfaults under lavapipe).
- `test_hostile_allocator` 24/24, `test_pass_labels` 4/4, `test_material_leak`
  24/24, `test_resource_leak` 47/47, `test_observe` 59/59, guardrail negative
  tests 17/17.

## Material slabs and batched dispatch (ADR-0139)

A material now allocates to its own coverage and dispatches per coalesced
region instead of per body. ADR-0139 supersedes the "output extent == input
extent" clause of ADR-0046/ADR-0079.

| Item | Result |
|---|---|
| Output contract | `optics_material_output` (image + capture-space placement) replaces `optics_gfx_image **` on every material's apply. Breaking, no compatibility path. |
| Slab geometry | `libs/material/src/material_frame.h`: 128-px ladder, 256-px floor, union of footprints. A resize that moves a few px per frame reuses the image instead of re-creating it. |
| Body table | Per-body parameters live in a host-visible, device-addressed table at a fixed 256-byte stride, asserted on both the C row and the shader's `GlassBody`. The 160-byte push block carries per-dispatch state only. |
| Batching | Footprints coalesce into disjoint regions; each region's bodies are evaluated in one dispatch in caller order. Bodies are batched, not broadcast: per-pixel work is proportional to the bodies that reach that region. |
| Ordering barriers | The per-body whole-image barrier is **deleted**. Overlapping bodies necessarily coalesce into the same region, so their order is the shader's loop order; disjoint regions impose no memory-model hazard. Proof obligation `liquid_glass_region_overlaps_any` is unit-tested exactly, because a missing barrier is UB that current GPUs serialize away and no pixel test can catch. |
| Plate composition | Two-stage base-material pass (resolve opaque background, then source-over plates in array order). Before this the last plate erased every earlier plate inside the shared region. The base covers the whole slab because the lens taps outside its own silhouette. |
| Retire tagging | The `submit_serial + 1` tag is now conditional on a frame actually recording (`recording_frames`). `optics_gfx_device_wait_idle` became a real reclamation point: 561 MiB released → 49 MiB with no extra submission, where it previously required an otherwise-pointless frame. |

### Measured

3 slots, 4K capture, titlebar-shaped footprint:

| Material | Before | After |
|---|---|---|
| liquid glass RGBA8 | 96 MiB | 11 MiB |
| liquid glass RGBA16F | 192 MiB | 22 MiB (8.7x) |
| layered backdrop RGBA8 | 192 MiB | 107 MiB |
| layered backdrop RGBA16F | 384 MiB | 214 MiB (1.8x) |

1920x1080 capture, per frame: 16 disjoint chips 0.34 ms, 64 disjoint chips
0.62 ms, 16 fully stacked bodies 0.21 ms, 64 fully stacked 0.46 ms. The stacked
case is the cheapest because it is a single dispatch.

## material slab convergence: frosted, acrylic, mica (ADR-0140)

All five materials are fully converged on footprint-sized slabs via
`material_frame.h`:

| Material | Slab ladder | Footprint dispatch | Origin contract |
|---|---|---|---|
| Liquid glass | 128 px ladder, 256 px floor | Batched coalesced regions | `optics_material_output` |
| Layered backdrop | 128 px ladder, 256 px floor | Batched plates + bodies | `optics_material_output` |
| Frosted | 128 px ladder, 256 px floor | Footprint union slab | `optics_material_output` |
| Acrylic | 128 px ladder, 256 px floor | Footprint union slab | `optics_material_output` |
| Mica | 128 px ladder, 256 px floor | Footprint union slab | `optics_material_output` |

Asymmetry completely eradicated. Capture-sized output allocations are zero across all material filters.
