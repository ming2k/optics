# Changelog

Optics ships the graphics and text libraries and their Rust bindings. Earlier
releases included the window, UI and application libraries now owned by
Portico.

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
Versioning: [semver](https://semver.org/) with the pre-1.0 allowances
documented in [docs/reference/api.md](docs/reference/api.md) — **any**
pre-1.0 release may break source or binary compatibility, so the SONAME
carries the full version and a mismatched binary fails to load instead of
silently reading a different descriptor layout.

## [Unreleased]

## [0.0.147] - 2027-01-02

### Added

- Promote Vulkan-free bindless resource accessors and cross-backend bindless
  compute pipeline creation/submission (`optics_gfx_compute_pipeline_supported`,
  `optics_gfx_bindless_compute_create`, `optics_gfx_bindless_compute_retain`,
  `optics_gfx_bindless_compute_release`, `optics_gfx_bindless_compute_submit`)
  into `<optics/gfx/core.h>`
  ([ADR-0243](docs/adr/0243-cross-backend-bindless-compute-and-d3d12.md)).
- Implement full Direct3D 12 Shader Model 6.6 bindless compute in `d3d12.c`
  matching `optics_gfx_bindless.slang` (`b0 space0` 160-byte root constants,
  `t0[] space1` sampled textures, `u0[] space2` storage textures,
  `s0[] space3` samplers, `u0[] space4` raw storage buffers), including
  `COMPUTE_WRITE`, `RGBA16_SFLOAT`/`RGBA32_SFLOAT` textures, `HOST_CACHED`
  readback buffers, and synchronous GPU DMA `optics_gfx_buffer_copy_sync`.
- Expose `optics_gfx::compute` cross-platform in Rust with
  `ComputeBytecodeFormat`, `ComputePipeline::supported`,
  `ComputePipeline::from_bytecode`, and `ComputePipeline::from_dxil`.
- Add cross-platform `test_bindless_compute` integration test exercising
  multi-pass Slang SPIR-V (Vulkan) and DXIL SM 6.6 (D3D12 WARP) compute with
  zero-leak allocator verification.

### Verification

- Linux Vulkan and Windows Direct3D 12 WARP (x64 and ARM64) CI exercise
  `test_bindless_compute`, full lint suite, and Rust MSRV 1.85 checks.
- Metal 4 rendering and presentation remain unverified on hardware.

## [0.0.146] - 2027-01-02

### Added

- Export `cargo::metadata=gfx_root` from `optics-gfx` so downstream Rust
  crates compiling custom Slang shaders can locate `optics_gfx_bindless.slang`
  automatically from Cargo Git dependencies.

### Fixed

- Remove Rust 1.88 `let`-chain syntax from `optics-gfx` compute buffer
  validation to preserve Rust 1.85 MSRV compatibility.
- Fix broken ADR-0182 cross-reference in ADR-0242.

### Verification

- Linux x86_64 Vulkan build, full lint suite (`39/39`), `version_lockstep*`,
  and `optics-gfx` Rust tests (`50/50`) passed.
- Metal 4 rendering and presentation remain unverified on hardware.

## [0.0.145] - 2027-01-02

### Added

- Expose safe Rust bindings for Vulkan bindless compute pipelines, storage
  buffers, compute-writable images, and recording-frame compute dispatches
  ([ADR-0242](docs/adr/0242-rust-bindless-compute-and-storage-buffers.md)).
- Add `OPTICS_GFX_BUFFER_HOST_CACHED` buffer location and synchronous DMA
  readback helper `optics_gfx_buffer_copy_sync` with non-coherent atom-size
  cache flush/invalidation on Vulkan.
- Support `OPTICS_GFX_FORMAT_RGBA32_SFLOAT` (16 bytes/pixel) host texture
  uploads in `gfx` and `optics-gfx`.
- Expose `Image::retain` / `Clone`, `Image::compute_writable`,
  `Image::bindless_handle`, `Image::bindless_storage_handle`, and
  `Device::default_sampler_handle` in `optics-gfx`.

### Fixed

- Retain the owning `optics_gfx_device` by default for compute-writable images
  and explicitly detach only effect-pool transients so user-owned compute
  images never dangle after device handle release.

### Verification

- Linux x86_64 Vulkan build, `version_lockstep_tree`, `version_lockstep`,
  `version_lockstep_static`, and `optics-gfx` Rust tests (50/50) passed.
- Metal 4 rendering and presentation remain unverified on hardware.

## [0.0.144] - 2027-01-02

### Fixed

- Fix a first-frame crash on Windows ARM64 when rendering with Direct3D 12
  WARP. Fills, shadows and clips now share one shape evaluator in the
  optimized canvas compositor.
- Preserve transformed canvas quads in the native GPU compositor. Adjacent
  quads now agree on pixel ownership even under fractional shear.

### Verification

- Windows CI now exercises system WARP on ARM64 and x64, including
  offscreen frame submission, image sampling and rounded clipping.
- Metal 4 rendering and presentation remain unverified on hardware.

## [0.0.143] - 2027-01-01

### Added

- Add capability queries and Rust bindings for synchronous, single-buffer
  compute on Direct3D 12. Applications supply trusted, precompiled DXIL.
  A dispatch blocks presentation until the GPU finishes or the device is
  removed. See [the API contract](docs/reference/api.md).
- Set `OPTICS_GFX_D3D12_WARP=auto` to try hardware first and fall back to
  software rendering if no compatible adapter is available. Hardware
  remains the default. Set the variable to `1` to force WARP.

## [0.0.142] - 2027-01-01

### Changed

- Formatted `optics-gfx` indexed-pass Rust integration tests to match `rustfmt`.

### Platform coverage

- Verified Linux Vulkan, Meson version lockstep, and Rust workspace tests.

## [0.0.141] - 2027-01-01

### Added

- Indexed 3D passes support `IndexedBlend` (`Opaque`, `Alpha`, `Additive`),
  foreground depth-cleared `overlay` layering, and per-texture `IndexedFilter`
  / `IndexedAddress` sampling across Vulkan and WebGPU (ADR-0238).
- `CanvasCommands` exposes `draw_glyph_run` and `draw_glyph_run_host`, and
  `Frame` / `Canvas` expose `borrow_raw` for zero-readback host integration.
- `optics_text` supports `-Dtext_font_discovery=none` for pure in-memory font
  loading without system font discovery dependencies (ADR-0239).

### Platform coverage

- GPU tests covered Linux Vulkan and WASI WebGPU. Metal 4, Android devices and
  physical display presentation remain unverified for this release.

## [0.0.140] - 2027-01-01

### Added

- Rust renderers can use `IndexedPipelineCache` to reuse a bounded set of
  [indexed pipelines](docs/reference/api.md#indexed-pass) when switching
  fragment programs or projected depth sizes. A failed selection keeps the
  previous pipeline active.
- `Path::add_ellipse` appends a closed clockwise ellipse with independent
  horizontal and vertical radii to a Rust Canvas path.

### Fixed

- `optics-build` now checks each native dependency's project build directory
  when Cargo supplies no package path and no component override is set.
  Changing that directory also triggers a new probe.

### Platform coverage

- GPU tests covered Linux Vulkan. Metal 4, Android devices and physical
  display presentation remain unverified for this release.

## [0.0.139] - 2026-12-31

### Added

- Stage the Optics source release matching a Cargo lockfile with
  [`tools/prepare-source.py`](tools/prepare-source.py). The verified tree
  can be reused offline without Slang. Release archives now record the
  source commit in `REVISION`.
- Rust clients can check the loaded graphics library against the bindings
  with `optics_gfx::version_matches_headers()` and report the expected
  version using `optics_gfx::HEADER_VERSION`.
- Rust callers can use `ReadbackRegion::full` for full-frame captures and
  `ReadbackRegion::row_bytes` to check the packed RGBA8 row size against a
  destination buffer's stride.

### Changed

- Rust source builds now compile only the selected link mode and omit
  text and font dependencies for graphics-only applications. Cargo reuses
  matching native builds across invocations.
- The CPU canvas decodes gradient stops once per draw and uses the analytic
  circle distance for circular fills and strokes.

### Fixed

- Rust builds now keep selected Meson trees and SDK prefixes ahead of
  host- and target-specific pkg-config search paths, including when
  resolving native dependencies from a second project.
- Canvas stack overflow messages now include the depth limit at compile time.
  Saving canvas state in a Rust WASI reactor no longer links the C formatted
  output routines and their file descriptor imports.

### Platform coverage

- Metal 4 rendering, Android devices and physical GPU presentation remain
  unverified for this release.

## [0.0.138] - 2026-12-31

### Changed

- **Breaking version check.** Each `*_version_check` now compares all
  three components exactly. Pass the version macros of the headers used
  to compile the caller. Use `*_version_number` for ordering.

- **Breaking distribution split.** The Optics umbrella exposes graphics
  and optional text. Window, UI, motion, application hosting and the Android
  Activity have moved to Portico with new headers, C symbols, package names
  and Rust crates. Rebuild from a clean directory and follow the
  [migration notes](README.md#migration).
- Run the Rust Vulkan integration tests on Android arm64. Cross-compiled
  test binaries no longer embed host library search paths. The Android
  release verifier checks both projects' native test coverage and the
  eight installed SDK libraries.

### Fixed

- Keep Android SDK linker flags relative to the consumer’s NDK sysroot
  when Meson prefers static libraries.
- Import independently allocated NV12 and P010 planes without a pixel copy
  on supported Linux layouts even when native disjoint binding is unavailable.
  Exclusive image snapshots share the original GPU ownership state.
- Keep Vulkan pass images and reusable filter intermediates alive through
  frame retirement. Report command recording failures before executing
  dependent work. Rust callers can materialize blur and shadow outputs
  before drawing them. Shadow leases retain the device.
- Preserve pending glyph atlas uploads on failure and advance the upload
  epoch only on success. Keep CPU glyph runs intact across page rollover.
- Retain Vulkan depth targets through frame retirement when multiple
  surfaces share a device. Rust pass recording rejects incompatible depth
  attachments before changing the frame.
- Fail Vulkan image creation cleanly when allocation or view creation fails.
  Leave the output empty and keep live resource counts accurate on retirement.
- Preserve the Vulkan offscreen image ring and readback snapshot when a
  resize allocation fails. Reject dma-buf exports of a slot being recorded
  and keep explicit synchronization retryable after allocation failure.
- Honor explicit offscreen format and color preferences on fixed-format
  native drivers when the list includes the supported format and sRGB.
  Validate the full list and retain the selected values across resizes.
- Resolve Rust source include paths and target library paths consistently
  when the build host uses Windows path separators.
- Preserve D3D12 device loss across subsequent operations. Waiting for
  an idle device now reports removal even when no further GPU work was
  submitted. A failed resize leaves the last valid dimensions intact.

### Platform coverage

- This source release includes precompiled shaders. Android device
  coverage remains experimental. Windows CI uses WARP. Physical display
  timing and macOS Metal 4 hardware remain unverified for this release.

## [0.0.137] - 2026-12-29

### Changed

- **Breaking skin ABI**. In `optics_ui_widget_content`, replace
  `preedit_underline` and `preedit_clause` with `preedit_marks` and
  `preedit_mark_count`. Rebuild C and Rust consumers with matching headers
  and libraries. See the [skin contract](docs/reference/api.md).

### Fixed

- Text fields use the composed lines for caret placement, IME positioning,
  scrolling and clause underlines. Preedit previews selection replacement
  without modifying the committed text.
- A click in a composing field preserves the replacement range. Underlines
  cover overlapping shaped cells, including accents on committed letters.

## [0.0.136] - 2026-12-29

### Added

- `<optics/gfx/indexed.h>` and the Rust `IndexedGeometry`, `IndexedTexture` and
  `IndexedPipeline` types draw depth-tested triangle lists on Vulkan and
  WebGPU. Each draw selects an atlas region and a fragment program. Up to
  32 custom programs can use normals, tangents, two parameter vectors and
  an optional projected depth texture. A Canvas overlay can share the frame.
  The indexed vertex, draw, pass and pipeline layouts changed. Rebuild
  consumers and deploy the matching WASI bridge and WGSL together.
- `optics_gfx_surface_device` exposes a surface's owning device. Rust
  `Surface::device` retains it. `optics_gfx_frame_cancel` discards an unfinished
  recording at a pass boundary. Rust recording guards now cancel on drop
  on all drivers.

- `optics_text_caret_cells` exposes shaped visual cells and their logical byte
  ranges. The Rust text binding uses extended graphemes for caret, hit,
  movement and selection queries.
- `optics_text_caret_ink` and Rust `Text::caret_ink` report the neighbouring
  foreground edges at the requested draw origin. CJK glyph origins round
  to the nearest device pixel. Text fields paint the caret beneath glyphs.
- `optics_text_set_spacing_policy` and Rust `Text::set_spacing_policy` configure
  Latin and CJK letter tracking and the inter-script gap together. The
  built-in mono family keeps its existing spacing. `optics_text_spacing`
  returns the gap between independently styled fragments. Proportional
  text now spaces decimal digits beside CJK on either side. Splits before
  CJK punctuation preserve the following mixed gap.

- `PlaceOpts::tooltip` constructor in `optics-ui` for hit-transparent centered
  tooltips in `Band::Tooltip` (`PlaceMode::Tooltip`).
- Rich text completeness in `liboptics_ui` and `optics-ui` ([ADR-0204](docs/adr/0204-styled-text-spans.md)):
  `strikethrough` and zero-allocation `interactive` span hit-testing (`out_hovered_span`,
  `out_clicked_span`, `SpanHit`, pointer cursor, hover underline), configurable
  `line_gap` (`LabelBuilder::line_gap`), and automatic container-width reflow for
  spanned and `max_width`-bounded wrapped labels.
- `optics_ui_image_fit` (`OPTICS_UI_IMAGE_FILL`, `OPTICS_UI_IMAGE_CONTAIN`,
  `OPTICS_UI_IMAGE_COVER`), intrinsic/aspect-ratio-preserving sizing in
  `optics_ui_image`, safe `Frame::picture` / `ImageBuilder` / `ImageFit` in
  `optics-ui`, and `optics_ui_button_opts.overflow` (`ButtonBuilder::ellipsis`).
- Rust builder `optics_ui_box` and cross-alignment parity in `optics-ui`
  (`FlexBuilder::items_start`/`items_end`/`items_stretch`,
  `LabelBuilder::tooltip`/`min_width`/`min_height`/`max_height`,
  `ButtonBuilder::min_width`/`max_width`/`min_height`/`max_height`,
  `SelectableBuilder::tooltip`/`min_width`/`max_width`/`min_height`/`max_height`).
- First-class pointer modality (`optics_window_pointer_kind`, `optics_ui_pointer_kind`,
  Rust `PointerKind`, `Input::pointer_kind` / `Input::set_pointer_kind`) across
  `liboptics_window`, `liboptics_ui`, `liboptics_app`, and `optics-ui`
  ([ADR-0230](docs/adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)):
  Android and Wayland touch contacts stamp `TOUCH` and park the cursor off-screen
  after release, Wayland tablet proximity stamps `PEN`, and `OPTICS_UI_POINTER_TOUCH`
  suppresses hover styling, hover feedback, link-span hover cursors, and hover
  tooltips while preserving press/click/focus and accessibility descriptions.
- Direct-manipulation touch scroll dragging and exponential momentum fling in
  `optics_ui_scroll_begin` / `optics_ui_scroll_end` ([ADR-0230](docs/adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)):
  8 logical px dominant-axis touch-slop disambiguation, inner-to-outer nested
  axis claiming, touch scrollbar track-click suppression, `reduced_motion` fling
  suppression, and zero steady-state frame allocations.
- Thread-safe Android `a11y_prefs` implementation reading `Configuration.fontScale`,
  `Settings.Global.animator_duration_scale`, and `Settings.Secure.high_text_contrast_enabled`
  via JNI with live updates on startup, resume, and configuration changes
  ([ADR-0230](docs/adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)).
- Safe Rust Android NativeActivity bindings in `optics_window::android` (`BindOpts`,
  `SaveStateCallback`, `ContentRect`, `bind`, `unbind`, `content_rect`) under
  `#[cfg(target_os = "android")]` ([ADR-0230](docs/adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)).
- Uniform version macros and runtime accessors on `liboptics_app` and `optics-app`
  (`OPTICS_APP_VERSION_*`, `optics_app_version{,_number,_check,_string}`,
  `optics_app::version{,_number,_check}`), matching the other four libraries.
- Rust API parity additions across `optics-window`, `optics-ui`, and `optics-app`:
  `optics_window::{A11yPrefs, query_a11y_prefs, watch_a11y_prefs, stop_a11y_prefs_watcher, now_ns}`,
  `optics_ui::{Style::merge, ButtonBuilder::image, ButtonBuilder::skip_tab, LabelOpts::line_gap}`,
  and `optics_app::{Config::no_clear, AppBuilder::on_announce, HeadlessAppBuilder::on_announce, AnnouncementPriority}`.

### Changed

- **Breaking C/Rust ABI**. Use matching 0.0.136 libraries and headers. Expanded `optics_window_input`, `optics_ui_input`,
  `optics_ui_text_line`, `optics_ui_widget_content`, `optics_ui_text_span`,
  `optics_ui_label_opts`, `optics_ui_image_opts`, and `optics_ui_button_opts`;
  bound `optics_app::StartHost<'a>`, `StopHost<'a>`, and `RecordHost<'a>` to
  callback lifetimes (`encoder(&mut self) -> &mut Encoder`, `ui(&mut self) -> &mut Ui`,
  `optics_gfx_device(&self) -> &Device`). Rebuild C and Rust consumers together.
- Constrained text decorations (`OPTICS_UI_BUTTON_LINK` hover underline, span
  backgrounds, underlines, and strikethroughs) to the owning node's solved box
  via `clamp_to_box`, fixed `OPTICS_UI_BUTTON_LINK` padding measurement, and
  clamped oversized intrinsic/flexible children in `optics_ui_wrap` to the
  available line width so ellipsized and wrapped children stay contained.
- Automatic widget hints wait 500 ms and stay near the pointer position
  captured at reveal. Explicit rectangle placement is unchanged. Hosts
  should schedule UI builds during dwell via `optics_ui_anim_pending`.
  Waiting alone causes no repaint.
- Unified `optics_ui_box.tooltip` into the single placement tree
  ([ADR-0229](docs/adr/0229-unified-single-tree-tooltips-and-placement-physics.md)).
  Tooltips now render in `OPTICS_UI_BAND_TOOLTIP` (or promote to a higher
  owner band such as `OPTICS_UI_BAND_NOTIFY`), inherit theme surface, corner
  radius, border, scaled `shadow_overlay`, opacity and scoped frame clips,
  wrap long text cleanly, populate `semantics.description` when unset, and stay
  allocation-free in steady-state frames.
- Implemented `OPTICS_UI_PLACE_TOOLTIP` (gap separation, automatic vertical
  flip on bottom overflow, `anchor_align`, and viewport margin clamping) and
  `OPTICS_UI_PLACE_BACKDROP` (fills the resolved placement area) in the layout
  solver.
- Made `OPTICS_UI_BAND_TOOLTIP` and `OPTICS_UI_PLACE_TOOLTIP` hit-transparent
  by default (opt into occlusion and input with `interactive = true`),
  preventing hover flicker and click swallowing.
- Unified damage comparison against the activated snapshot's node baseline so
  all widgets — including tooltips — preserve damage across skipped frames and
  return cleanly to zero damage if a skipped mutation reverts.
- Documented strict window-thread affinity for `optics_window_request_animation_frame`
  and `Application::request_frame` across all backends (use
  `optics_window_post_to_main_thread` / `Application::post` from foreign threads).

### Fixed

- Text hits now account for every automatic gap in mixed scripts. Insertion
  stops and selections meet at gap midpoints. Ink offsets and compressed
  opening brackets no longer move a stop outside the line.

- Hardened ICC profile parsing (`libs/gfx/src/core/icc.c`) against 32-bit offset
  wraparound, oversized CLUT allocations, and out-of-range CLUT coordinates, and
  corrected ICC v4 `mAB` (`lutAtoBType`) evaluation to ICC.1 §10.10 order
  (`A -> CLUT -> M -> Matrix+Offset -> B`) with end-to-end 5-stage GPU test coverage.
- Aligned D3D12/Metal native runtime (`libs/gfx/src/native/runtime.c`) extension-chain
  validation and `optics_gfx_frame_abandon` state transitions with the Vulkan backend.
- Eliminated lazy-init and logger data races in the process-global observation
  ledger (`libs/gfx/src/core/observe.c`).
- Fixed glyph-cache tombstone count leakage on same-key reuse, oversized-glyph
  atlas poisoning, and missing null checks in Android/Fontconfig font adapters.
- Rejected cross-parent duplicate UI node IDs within a frame, bounds-checked
  snapshot node capture, wired `OPTICS_UI_BAND_MODAL` Tab focus trapping
  ([ADR-0039](docs/adr/0039-lens-modal-dialog.md)), and replaced `O(N)` `memmove`
  in the debug borrow tracker with an `O(1)` circular ring.
- Fixed `optics_ui::patterns::DataGrid::show` bounds checking against short
  `cell_texts`, `Ui::damage_rects` empty-slice count queries, composable
  `.style()` merging in widget builders, RAII container/scope closing on panic
  in `optics-ui`, and `HeadlessApp` panic short-circuiting.
- Fixed Linux accessibility notifications for animation, contrast and text
  scale changes. Removing a theme watcher keeps active accessibility
  watchers running. Contrast updates no longer trigger a color scheme change.
- Fixed Linux startup colour-scheme detection to query the XDG Desktop Portal
  (`org.freedesktop.appearance` / `color-scheme`) before falling back to `gsettings`,
  atomic `pointer_kind` stamping across the pre-fold event seam, Android
  `AMotionEvent_getToolType` (mouse/stylus/touch) and hover event delivery,
  macOS `a11y_prefs` observer notification center (`NSWorkspace.notificationCenter`),
  Linux portal `Settings.Read` nested-variant unwrapping, Win32 high-DPI
  `text_scale` normalization and IMM32 `GCS_COMPATTR` bounds, Android `dt`
  clamping, and headless window touch/modality handling.

### Verification limits

- macOS CI remains disabled; Metal 4 rendering and Cocoa runtime behavior still
  require hardware verification.

## [0.0.135] - 2026-12-29

### Added

- Ordered custom font fallback chains across `liboptics_text`, `liboptics_ui`,
  `optics-text` and `optics-ui`
  ([ADR-0228](docs/adr/0228-custom-font-fallback-chains-and-unregistration.md)).
  `optics_text_font_family_desc.fallback` and
  `optics_ui_font_family_desc.fallback` now accept any live custom family
  handle registered on the same context in addition to built-in generic
  families (`SANS`, `SERIF`, `MONO`).
- Explicit custom font family unregistration via
  `optics_text_unregister_font_family`, `optics_ui_unregister_font_family`,
  `Text::unregister_font_family`, `Ui::unregister_font_family` and
  `Frame::unregister_font_family`, plus `FontFaceDesc`,
  `Text::register_font_family` and `Text::register_font` in `optics-text`.
  Unregistering releases font bytes and style-slot faces, splices dependent
  fallback chains around the removed family, and invalidates cached glyphs,
  layouts, retained `memo` subtrees and custom-font drawlist hashes.

### Changed

- **Breaking C/Rust ABI**. Rebuild C applications and Rust bindings against
  `0.0.135`. Custom font family handles now carry a non-zero 23-bit
  generation alongside the slot index so recycled slots never alias stale
  handles; passing a stale or unknown custom handle as `fallback` fails with
  `OPTICS_GFX_ERROR_INVALID_ARGUMENT`.
- `optics-text-sys` now binds `optics_text_family` as a `newtype_enum` so
  runtime generational handles remain sound in Rust.

### Verification limits

- Metal 4 rendering and presentation remain unverified on hardware; macOS CI
  remains disabled. Android support remains experimental. Linux and Windows
  CI exercise Vulkan via Lavapipe and Direct3D 12 via WARP; verify physical
  GPU rendering, display pacing and disjoint DMA-BUF zero-copy import on
  target hardware.

## [0.0.134] - 2026-12-28

### Added

- [Popup menus](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/reference/api.md#popup-menus) support submenus, checked
  accessibility state and repeated leaf actions in C and Rust.

### Changed

- **Breaking C ABI**. Rebuild applications and Rust bindings together.
  In `0.0.134`, both `optics_ui_menu_item` and `optics_ui_menu_opts` grew.
  Zero-initialize the new fields for flat menus. Rust struct literals need
  the new fields. Alternatively, use `MenuItem::new` and `MenuItem::separator`.

### Fixed

- A popup opened before the first frame now appears on that frame. Root
  widget IDs stay consistent across the first `optics_ui_begin` call.

### Verification limits

- Metal rendering and presentation remain unverified on hardware. Android
  support remains experimental. The Linux Intel GPU tested rejected the
  disjoint NV12 import. Verify separate-plane support on the target driver
  before relying on zero-copy video.

## [0.0.132] - 2026-12-28

### Added

- Experimental [Android C support](docs/how-to/run-on-android.md) for
  arm64-v8a, API 33+ and qualifying Vulkan 1.3 devices. Build standalone
  gfx, a Canvas NativeActivity or the full UI demo. The window backend
  handles surface replacement, opt-in device recovery, instance state,
  pacing, density, touch and hardware keys. The UI Activity adds keyboard
  composition, insets and a virtual accessibility tree. System fonts use
  AFontMatcher inside apps and the NDK font iterator in standalone processes.
  The packager verifies signed debug and unsigned release APKs. Run the
  Android Meson suite over ADB to compare Vulkan and CPU pixels on hardware.
  The [device runner](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/run-on-android.md#test-both-examples-together)
  checks both Activities and records the installed package hashes.

### Changed

- **Breaking C ABI**. Rebuild C applications and Rust bindings against
  `0.0.132`. Surface info includes
  buffer rotation, window events include per-contact touch input, and the
  UI and window input structs carry scoped IME edits and selection offsets.
  Canvas applies the window rotation automatically.
- Vulkan callers should resize for `OPTICS_GFX_ERROR_SURFACE_LOST` and
  replace the surface for `OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST`.
  Unchanged suboptimal swapchains continue presenting.
- The light and dark presets use revised neutral colors. Checkbox marks
  and switch knobs choose a contrasting color for light accents.

### Fixed

- Avoid double sRGB conversion on Vulkan sRGB attachments and premature
  resource retirement during concurrent window teardown.
- Keep Vulkan depth and stencil attachment layouts consistent across barriers
  and drawing. Report format enumeration failures and retry changing lists
  within a fixed limit.
- Clear cancelled touches and stale composition when input filters consume
  events. Reject stale Android accessibility actions after a failed tree update.

### Verification limits

- Android support is experimental. The development builds ran on Adreno
  740 and Mali-G610 MC2. The final shader changes still need a Mali rerun.
- Metal 4 hardware verification was unavailable. macOS CI remains disabled.

## [0.0.131] - 2026-12-28

### Added

- The source release now includes Cargo directory checksums. Applications
  with a locked Optics Git tag can [use the release archive](docs/how-to/use-release-archive.md#keep-a-git-dependency-and-lockfile)
  for both Rust and native sources without a second checkout.

### Changed

- **Breaking C ABI**. Rebuild the libraries, applications and Rust bindings
  together against `0.0.131`. Remove `.size` from `optics_ui_desc`,
  `optics_ui_theme` and `optics_ui_input`. Replace `OPTICS_UI_DESC_INIT` with
  `{}`. Pass `.theme = &palette` to copy a palette during creation. Omit
  the pointer for the default theme. An explicit transparent palette stays
  transparent.
- Remove `struct_size` from `optics_gfx_device_limits`, `optics_ui_stats`
  and `optics_ui_devtools_metrics`. Use `{}` for both
  `OPTICS_GFX_DEVICE_LIMITS_INIT` and `OPTICS_UI_DEVTOOLS_METRICS_INIT`.
  Passing a null device to `optics_gfx_device_get_limits` clears a valid
  output and returns `OPTICS_GFX_ERROR_INVALID_ARGUMENT` on every backend.
- Replace `optics_gfx_surface_desc.hdr_preferred` with the
  [ordered color spaces](docs/how-to/manage-color.md#hdr-output)
  `BT2020_PQ`, `SCRGB`, `SRGB`. The default request is sRGB.
- Request [dma-buf features](docs/reference/api.md#semantic-device-capabilities)
  explicitly through `optics_gfx_device_features_desc` or Rust
  `DeviceFeatures`. Passing Vulkan extension names alone leaves those
  features disabled. Window completion FDs work independently.
- Text diagnostics use the `text` log category. Update filters matching
  `glyph`. Linux hosts using `A11Y_FORCE` should set
  `OPTICS_WINDOW_A11Y_FORCE` instead.

### Fixed

- UI and text contexts and UI arenas honor the device allocator. A failed
  font backend releases its partial state before switching to measurement
  with monospace metrics. Custom allocators must supply both callbacks.
- A new clipboard request keeps the queued text bound to the original
  editor. Direct delivery works after an earlier request completes or
  is cancelled.
- Vulkan rejects duplicate color-space, offscreen-format and dma-buf
  surface descriptors before overwriting owned storage.
- Linux AT-SPI registers the application root and exposes accessible
  properties, object references, action lists and Unicode text ranges
  using the protocol's wire types. Private clients using methods such as
  `GetCurrentValue` must read the corresponding property.

## [0.0.130] - 2026-12-27

### Fixed

- Clicking an open combobox trigger again closes the list without changing
  the selection. The list can open above the trigger when space below is limited.
- An empty text field with `select_all_on_focus` now keeps the first character
  when the user types a second one.

### Changed

- Source releases now compare two independent builds of the shader bundle
  and compressed archive. Offline checks exercise installed C and C++ libraries
  and a Rust application outside the Optics workspace.
- When Slang is missing, Meson identifies the matching release archive.
  See the [Meson, Cargo and Flatpak guide](docs/how-to/use-release-archive.md).

### Verification

- Linux CI uses Lavapipe and Windows CI uses Direct3D 12 WARP. Physical GPU
  and display behavior require separate hardware testing.
- macOS CI remains disabled. Native macOS builds, Metal 4 rendering and
  presentation remain unverified for this release.

## [0.0.129] - 2026-12-27

### Added

- The [Meson release archive](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/README.md#building-the-libraries-without-slang)
  includes verified built-in shaders for Vulkan, D3D12, Metal and WebGPU.
  Download `optics-0.0.129.tar.xz` from the release assets to build the
  libraries without Slang using Meson or Cargo path dependencies. Git
  checkouts and GitHub's automatic source archives still require Slang.
  Use `-Dshader_mode=source` to regenerate shaders locally.

### Fixed

- On Wayland, changes to window state or capabilities at the same size
  no longer force a GPU repaint or keep host animation running. Optics
  acknowledges the configure without a new buffer when pixels are unchanged.
- Linux [Vulkan device selection](docs/explanation/vulkan-backend.md#device-selection)
  now checks push constants, compute workgroups and shader indexing features
  before ranking GPUs. A preferred but incompatible GPU no longer hides
  an eligible alternative. Device logs identify rejected adapters and the
  checks they failed. Fixed-capacity descriptor sets no longer require
  variable descriptor counts.

### Verification

- Linux CI covers x86-64 and ARM64 with Clang and LLD, including ASan and
  UBSan. ARM64 exercises Vulkan through Lavapipe. Physical GPUs require
  separate testing on each target board. GCC remains supported.
- Windows CI covers CLANG64 and UCRT64 with Direct3D 12 WARP.
- macOS CI is disabled. Native macOS builds, Metal 4 rendering and
  presentation remain unverified for this release.

## [0.0.128] - 2026-12-26

### Fixed

- On Wayland, dragging a [client-side title bar or resize edge](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/window-decorations.md)
  with a finger now starts a native move or resize using the first touch
  contact's serial. Mouse and tablet input no longer interfere with the drag.

### Verification

- Metal 4 coverage remains limited to static review. Native macOS builds,
  rendering and presentation remain unverified.

## [0.0.127] - 2026-12-26

### Added

- Wayland negotiates xdg-shell up to v7. C hosts can read
  `optics_window_get_frame_hints` and Rust hosts can read `WindowState`
  for tiled and constrained edges, suspension, fullscreen availability
  and system menu support. [Client-side frames](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/window-decorations.md)
  can request the system menu during a secondary pointer press.
- Single-line text fields support a trailing accessory inset. Password
  fields can reveal text for one frame while retaining clipboard, undo,
  accessibility and input method protections.
- Linux Vulkan applications can queue dependent dispatches with
  [`optics_gfx_compute_submit`](docs/reference/api.md#queued-vulkan-compute).
  The host can submit up to eight batches without waiting for the GPU.
  After the last submission, `optics_gfx_bindless_retire` lets callers
  release owned descriptor slots safely while GPU work is still in flight.

### Changed

- macOS and Metal 4 CI are disabled. No resources are available for native
  verification (无资源可用). Coverage is limited to static review.
- **ABI change.** Rebuild C and Rust consumers with matching libraries.
  `optics_ui_textedit_opts` gains `reveal_password` and `trailing_inset`.
  Rust callers using exhaustive `TextEditOpts` or `WindowState` literals
  must initialize the new fields or use struct update syntax with defaults.
- On Wayland, animation-driven presentation pauses when the compositor
  reports `suspended`. Explicit host wakes still run. Resuming forces a
  full repaint.

### Fixed

- Canvas cache entries now miss when a contour or layer would make replay
  incomplete. Nested replay retains the child images and samplers.
- Canvas reports invalid glyph runs, premature sampling of deferred effects,
  analytic rectangle failures and deferred backend errors at pass end.
  CPU replay of GPU-only text now reports missing host coverage.
- Text batches select the glyph's actual atlas page even when the first
  glyph comes from an older page.
- Vulkan rejects invalid push constant ranges, oversized dispatches and
  graphics bindings from another device before recording commands.
- Rust builds honor explicitly selected Meson trees and prebuilt packages,
  use the selected headers and rebuild cached C sources after local edits.
- Text fields discard stale undo and redo records when the host replaces
  the buffer contents. Replaying an old edit could split a UTF-8 character.
- Moving between lines before deleting text in the same frame keeps the
  caret on a UTF-8 character boundary.
- Vulkan dedicated allocations use the exact resource size, including
  when a window resize produces an image whose size is not a multiple
  of its binding alignment.
- Vulkan texture uploads now synchronize with compute shader reads,
  including updates to a sampled texture between dispatches.
- Both Wayland presentation modes acknowledge the configuration associated
  with each submitted buffer. The presentation thread discards stale queued
  frames before drawing, preventing a rapid resize or maximize from pairing
  an earlier buffer with a newer configuration.
- Leaving a tiled layout restores the last floating dimensions when the
  compositor delegates sizing to the client. Interactive resizing respects
  constrained edges while keeping resizable tiled dividers available.

## [0.0.125] - 2026-12-26

### Added

- Applications can query the configured frame owner, window state and
  available controls with `optics_window_get_state` or Rust `window_state`.
  Wayland hosts can [provide client-side decorations](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/window-decorations.md)
  and start interactive resizing during a primary pointer press. Apps with
  integrated controls can opt in with `Config::client_side_decorations()`.

- [Pointer cursors](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/set-pointer-cursors.md) support static shape
  overrides and independent tool images at up to four densities on Wayland,
  Win32 and Cocoa. C callers use `optics_window_cursor_create` for tools.
  Rust callers keep a `window::CustomCursor` until the tool is retired.
- Window and UI cursor choices now include hidden, diagonal resize, move,
  copy and zoom. UI hints also support busy, crosshair and forbidden.
- `optics_ui_set_control_cursor_policy` and Rust `Frame::set_control_cursor_policy`
  let an application use the arrow over controls while links keep the hand.

### Changed

- Wayland builds link `wayland-cursor` to supply themed fallback images when
  the compositor lacks `cursor-shape-v1`. Win32 immediately follows the latest
  UI hint when an application releases its pin.
- Rust consumers with exhaustive `Cursor` or `CursorHint` matches must handle
  the new variants. Existing C discriminants keep their values.

### Fixed

- Wayland waits for the negotiated frame owner before presenting. Changes
  to available controls reach the host even at the same window size.
- Cursor updates cover the logical image extent on the dedicated Wayland
  surface. Removing an input seat during pen contact releases the tool
  and its cursor so a replacement seat can bind cleanly.

- Display lists serialize empty streams safely, count each rounded shadow
  once and reject inconsistent command and glyph lengths. Failed image
  snapshots preserve the caller's sampler reference.
- Removing a UI clip invalidates the newly exposed area, including when
  intermediate builds were skipped before presentation.
- Wayland reports fractional scaling support and checks build dependencies
  for portal dialogs and theme watching. Linux sends the initial folder as
  a decoded path to the file chooser.
- Desktop file pickers agree on multi-selection sizes, terminators and
  error codes. URI decoding rejects encoded NUL bytes. Rust retains
  pattern-only filters and rejects invalid UTF-8 selections as a whole.

- Paragraph cache hits preserve the current text colour, including after a
  measurement query with no output buffers.
- Text edits larger than the undo buffer now clear the undo history and
  apply safely. Subsequent edits can be undone as usual.
- Caret placement and line navigation now reflect edits made earlier in
  the same frame.
- UI damage queries now agree on the affected area when a frame exceeds
  the internal rectangle limit.

## [0.0.124] - 2026-12-25

### Breaking changes

- `optics_gfx_device_wait_idle` now returns a checked `optics_gfx_result`.
  Rust callers use `device.wait_idle()?`. Rebuild consumers against the
  matching SDK. WebGPU reports unsupported for synchronous waits.

- Windows now requires Direct3D 12 with Shader Model 6.6 and enhanced barriers.
  macOS requires macOS 26 and a Metal 4 GPU. Both builds use native canvas
  pipelines. Vulkan interop, custom compute and image effects remain Linux-only.
  See [platform support](docs/dev/cross-platform.md) for verification limits.

### Added

- [Render in a browser](docs/how-to/render-in-browser.md) with a static
  `wasm32-wasip1` CPU or WebGPU build. Rust callers can borrow the CPU
  framebuffer with `Canvas::pixels()`.

- C and Rust DMA-BUF imports accept an explicit BT.601, BT.709 or BT.2020 NCL
  matrix and full or limited range for NV12 and P010
  ([ADR-0214](docs/adr/0214-video-sample-representation.md)).

### Changed

- Use `python3 tools/check_shader_targets.py --target all` for cross-platform
  shader checks. The undocumented `--require-dxil` alias has been removed.

- CPU Canvas converts only accumulated damage after the first RGBA8
  snapshot and reuses adjacent identical pixels during conversion.
  WebGPU uses the preferred canvas format and dispatches compute work
  only for active tiles on sparse updates. WebGPU, Metal and
  Direct3D 12 encode aligned solid rectangles compactly and skip previous
  contents on full clears. Rebuild and deploy WASM, bridge and shader together.

- Explicit Vulkan validation now requires the Khronos layer and a working
  debug messenger. Use `OPTICS_GFX_VALIDATION_AUTO` for best-effort diagnostics.

### Fixed

- Wayland uses the compositor's wheel steps when supplied, so wheel speed
  stays consistent when the surface distance per notch varies.

- WebGPU, Metal and Direct3D 12 evaluate each analytic shape band once
  to avoid diagonal seams in translucent discs.

- WebGPU, Direct3D 12 and Metal now use the CPU canvas conversion for
  additive blends with accumulated alpha above one. This prevents darkening
  when encoding the result to RGBA8.

- Component pkg-config files now require matching Optics versions. The default
  Meson test run also rebuilds and checks static archives alongside shared
  libraries when both are enabled.

- CPU Canvas preserves gaps between dirty rectangles and blends overlapping
  damage only once. Vulkan waits retire resources through the submission
  serial observed while the queue was locked.

- Direct image draws and vector patterns share planar video conversion.
- Vulkan storage buffer windows respect device alignment, range and usage.
  Graphics shaders declare read-only storage access. Samplers use anisotropy
  only when the device enables it.
- Image updates synchronize copy-on-write transfers. Multi-planar DMA-BUF
  queries and imports declare the same plane view formats.
- Incremental builds refresh embedded shaders in the same build invocation.
- Wayland shutdown releases tablet proxies, including tools still connected.
- Canvas decoding now accounts for the high ten bits of P010 samples.
- A later matrix ICC profile replaces any earlier lookup table on the same image.
- UI feedback queued in a previous frame keeps its original kind and role
  when a widget reuses the same ID.

## [0.0.122] - 2026-12-24

### Added

- `ui`, `app`, Rust bindings (`optics-ui`, `optics-app`): semantic interaction feedback seam (ADR-0213) with a bounded allocation-free feedback ring in `liboptics_ui` (`optics_ui_feedback_kind`, `optics_ui_feedback_event`, `optics_ui_emit_feedback`, `optics_ui_take_feedback`), automatic emissions across core widgets and input/navigation paths, and a per-frame `optics_app_opts.feedback` sink in `liboptics_app` and safe Rust wrappers.

### Changed

- Build & docs: remove obsolete `OPTICS_TEXT_HAVE_FTHB` macro, unused `spirv-val` lookup in `libs/gfx/meson.build`, stale `ui/devtools.h` entry in `crates/optics-ui-sys/build.rs`, and refresh architecture/reference documentation and Win32/Cocoa A11y capability test expectations.

## [0.0.121] - 2026-12-23

### Added

- `optics-build`: publish the resolved C header search directories (including `extra_pkg_config_includes`) as semicolon-separated `DEP_OPTICS_<MOD>_INCLUDE_PATHS` (`cargo:include_paths=...`) from every `optics-*-sys` crate, and document it in `docs/how-to/use-optics-from-rust.md`.

### Fixed

- `optics-build`: avoid prepending checkout headers over installed `pkg-config` includes when `OPTICS_USE_INSTALLED` is set, and ignore empty path environment variables consistently.

## [0.0.120] - 2026-12-23

### Fixed

- `ui`: push and restore the encoder clip rect when rendering live and ghost nodes with `has_frame_clip` (`optics_ui_clip_begin` / `optics_ui_clip_end`) so partially overlapping placed nodes are pixel-clipped, and skip empty clip rects before display-list cache lookup.

## [0.0.119] - 2026-12-22

### Added

- `gfx` / `window` / `text` / `ui`: adopted compile-time native GPU backend boundary and cross-native Slang shader ABI ([ADR-0212](docs/adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)):
  - Added `optics_gfx_native_surface_kind`, `optics_gfx_device_desc.presentation`, and `optics_gfx_surface_native_desc` (`OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC`) in `<optics/gfx/core.h>` so `libs/window` (Wayland, Win32, Cocoa) creates presentation surfaces without including Vulkan/D3D12/Metal headers.
  - Moved backend-agnostic `optics_gfx_bindless_handle`, `optics_gfx_bindless_binding`, `optics_gfx_sampler`, and `optics_gfx_buf_ref_pack` into `<optics/gfx/core.h>`; enforced zero GPU-API header leakage above `libs/gfx` in `tools/check_library_purity.py`.
  - Migrated all internal canvas and effect `.slang` shaders from BDA pointers (`T*`) to bindless storage buffers (`OpticsBufRef`), and added `tools/check_shader_targets.py` (`lint - optics:shader_cross_targets`) to verify SPIR-V 1.6, DXIL SM 6.6, and Metal MSL compilation on Linux.
- `ui` / `optics-ui`: added `optics_ui_place_opts.unclamped` / `PlaceOpts::unclamped` (ADR-0060 amendment) so off-canvas sheets, curtains, and drawers can translate smoothly across display edges while remaining clipped by `bounds` / `clip_begin`.

### Changed

- `ui`: `optics_ui_place_hovered` now respects `prev_clip` so clipped portions of placed overlays do not report hover.

### Removed

- `ui` / `optics-ui`: removed `optics_ui_slider_opts.scroll_wheel` and `SliderOpts::scroll_wheel`; sliders never intercept mouse-wheel or trackpad scroll events so ancestor scroll containers always scroll uninterrupted.
- `ci`: retired `tools/ci/zig-win32-check.sh` and the `windows-zig-compile-check` job in `.github/workflows/ci-cross.yml`; Windows TUs are verified directly on the native `windows` CI runner.

## [0.0.118] - 2026-12-22

### Changed

- `ui`: resolve hover cursors declaratively post-layout against final widget geometry, scroll/frame clips, and z-order bands, while preserving per-node cursor hints across subtree memoization and keeping `optics_ui_set_cursor_hint` as an explicit frame-level override.
- `ui`: schedule a follow-up frame when scroll offsets change so child hover visuals settle under a stationary pointer without waiting for unrelated input.

## [0.0.117] - 2026-12-22

### Changed

- `gfx` / `text` / `ui` / `crates`: `optics_gfx_color` (`0xAARRGGBB`) now stores straight (unpremultiplied) sRGB in `R, G, B` with linear alpha in `A`, premultiplying in floating-point linear light during decoding to eliminate low-alpha quantization flicker across CPU and Vulkan backends (ADR-0211).
- `ui`: `optics_ui_hysteresis_step` now accepts a typed `const optics_ui_hysteresis_step_opts *` descriptor.

### Removed

- `gfx`: retired `optics_gfx_color_rgba_premul`; use `optics_gfx_color_rgba` instead (ADR-0211).

## [0.0.116] - 2026-12-22

### Added

- `gfx`: language-agnostic `<optics/gfx/shader_abi.h>` header defining `set = 0` bindless bindings, handle bit-packing, and the 160-byte push-constant budget (ADR-0210).
- `ui` / `optics-ui`: `optics_ui_scroll_opts.padding`, `optics_ui_theme.scrollbar_edge_inset` / `scrollbar_content_gap`, and `optics_ui_slider_opts.scroll_wheel` opt-in mouse-wheel adjustment (default off so scrolling passes through to ancestor scroll containers).
- `optics-app`: `Application::request_frame`, `Application::post`, and `Application::geometry` safe runtime controls.

### Changed

- `gfx`: `optics_gfx_compute_pipeline_desc` and `optics_gfx_graphics_pipeline_desc` now accept SPIR-V word arrays, entry point, and `push_constant_bytes` directly with strict runtime validation (ADR-0210).
- `window`: `optics_window_supports` returns C23 `bool` instead of `int`.

### Removed

- `gfx` / `tools` / `optics-build`: retired `tools/optics-sc`, `optics-gfx-shaders.pc`, `<optics/gfx/shader.h>`, `optics_gfx_shader_module`, `-Ddev_shader_reload`, and `optics-build::compile_shader`; `.slang` snippets are now internal-only under `libs/gfx/src/shaders/` (ADR-0210).

## [0.0.115] - 2026-12-20

### Added

- `optics-app`: windowed `AppBuilder::on_event` pre-fold event interception hook, mirroring `HeadlessAppBuilder::on_event` and the C `optics_app_opts.on_event` seam (ADR-0107), so hosts of `Application::run` can claim global shortcuts or observe lifecycle events before ui folds them into frame input.
- `optics-ui`: `Frame::set_text_scale`, `Frame::set_reduced_motion`, and `Frame::set_caret_blink` accessibility/lifecycle hooks, so an `optics-app` build loop can apply persisted host preferences (text size, reduced motion, caret policy) per frame without retaining a raw `Ui` pointer.
- `optics-ui`: reusable modal `patterns::dialog` (`Dialog`, `DialogChrome`, `DialogSize::{Normal,Large,XLarge}`) composing the existing banded `place` primitives for scrim + centered elevated surface + title/close chrome.
- `optics-window`: safe read-only event accessors (`optics_window::event::key_press`, `is_close`, `resize`) so hosts using `on_event` can claim global shortcuts or observe lifecycle events without writing `unsafe` code against the raw event union.

### Fixed

- `ui`: stationary tooltips now let the window idle. Damage follows the last presented tooltip and covers both its old and new painted bounds when it changes or moves.

## [0.0.114] - 2026-12-18

### Fixed

- `ui`: ignore sub-half-pixel floating-point residuals when determining scroll overflow and share the flow-child extent calculation across layout measure, arrange, clamping, and scrollbar chrome emission so gutter reservation, scroll clamping, and thumb visibility never disagree.

## [0.0.113] - 2026-12-18

### Added

- `gfx`: prefer `HOST_CACHED` memory for retained upload buffers with automatic explicit flush for non-coherent mappings and cacheability-segregated pooling (ADR-0209); add strip-parallel worker pool to the CPU canvas backend.
- `ui` / `optics-ui`: retained subtree memoization (`optics_ui_memo_begin` / `optics_ui_memo_end`, `Frame::memo`, `Frame::memo_forced`, `MemoView`, `MemoView::reactive`) with zero steady-state heap allocations.
- `optics-ui`: `Frame::caller_scope`, `Frame::for_each`, `Ui::set_panic_on_duplicate_id`, `SignalVersion` / `Signal::version_handle`, and scoped reactive effects (`EffectHandle`, `create_effect_scoped`).
- `optics-build`: `OPTICS_PREBUILT_DIR` support for resolving prebuilt pkg-config metadata, headers, and shaders.

### Changed

- `crates` / `docs`: enforce `rust_2018_idioms` and binding safety cleanups across Rust crates, and update architecture and how-to documentation.

## [0.0.112] - 2026-12-17

### Added

- `text` / `ui` / `optics-ui`: runtime custom font family registration from in-memory TTF/OTF/TTC bytes (`optics_text_register_font_family`, `optics_ui_register_font_family`, variable-font `wght` probing, and `FontFamily::Custom`, ADR-0208).
- `gfx` / `ui` / `optics-gfx`: rounded-rect layer clipping (`corner_radii` / `corner_curvature` on `save_layer` and `optics_ui_viewport`).
- `ui` / `optics-ui`: retained motion query and easing helpers (`optics_ui_node_motion_get`, `optics_ui_approach`), per-container auto-hide overlay scrollbars (`theme.scrollbar_auto_hide`), and `OPTICS_UI_DATAGRID_ACTION_ROW_DOUBLE_CLICKED` emission.
- `window` / `ui` / `app`: `GRAB` and `GRABBING` cursor shapes across Wayland, Win32, Cocoa, and Rust crates.

### Fixed

- `optics-text`: `Text::language` now returns an owned `Option<String>` to eliminate aliasing UB against `set_language`, and FFI string casts use `.cast()` for `aarch64` portability.
- `optics-window` / `optics-app`: reclaim boxed closures on `post_to_main_thread` failure (preventing memory leaks) and propagate callback panics cleanly out of `Application::run`.
- `gfx` / `text` / `ui` / `window`: batched image upload barrier coalescing, fast output-pass sRGB blit, C23 `[[nodiscard]]` and typed-enum compliance, node re-incarnation `motion_observed` reset, dead internal code removal, and documentation convergence.

## [0.0.111] - 2026-12-17

### Added

- `gfx`: retained host-coherent upload buffers (`optics_gfx_upload_buffer_*` / `optics_gfx::UploadBuffer`, ADR-0206) for zero-repack SHM texture uploads with fence-protected write access.
- `gfx`: frame GPU timestamp scopes and upload-batch timestamp collection (`optics_gfx_frame_timestamp_{begin,end,uploads}`, `optics_gfx_frame_collect_timestamps`, and safe `optics_gfx::Frame` wrappers, ADR-0207).
- `gfx`: compute tile-clear shader (`canvas_tile_clear.comp.slang`) and canvas rendering/effect plan refinements.
- `text` / `ui` / `window`: text layout/paragraph shaping updates, UI placement/palette/label refinements, and window locale/theme/accessibility updates.

## [0.0.110] - 2026-12-15

### Fixed

- `gfx`: track `host_coherent` memory allocations and latch completed readback across frame slot reuse.

### Changed

- `tests`: register a silent, headless default Meson test setup (`default` / `sanitizer`) excluding `bench`, `fuzz`, and `conformance`; gate real-window conformance tests behind `OT_REQUIRE_CONFORMS()` (`OPTICS_TEST_REQUIRE_CONFORMS=1`) on all platforms and extract `tools/ci/run-conformance-sway.sh` for isolated headless Wayland conformance runs.

## [0.0.109] - 2026-12-15

### Added

- `optics-build`: automatic, cross-process-locked, version-isolated Meson build fallback when neither a prebuilt `OPTICS_BUILD_DIR` nor a matching system `pkg-config` installation is present, enabling zero-config static `cargo run`/`cargo build` for downstream Git consumers (override with `OPTICS_NO_AUTO_BUILD=1` or `OPTICS_CACHE_DIR`).

## [0.0.108] - 2026-12-15

### Added

- Portable headless window and application sessions (`<optics/window/headless.h>`
  and `optics_app_headless_*` in `<optics/app.h>`) supporting both deterministic
  CPU canvas and offscreen Vulkan GPU surfaces with pre-fold event injection,
  RGBA8 pixel readback, and semantic accessibility tree inspection/actions
  without a display server.
- Rust headless semantic automation bindings (`optics_app::HeadlessApp`,
  `optics_app::HeadlessConfig`, `optics_app::Application::quit`,
  `optics_app::StartHost::try_optics_gfx_device`, and
  `optics_ui::Snapshot::accessibility_nodes` / `A11yRole` / `A11yNode`).
- Swapchain present-stage timing trace hook (`optics_gfx_present_trace` /
  `optics_gfx_frame_set_present_trace`) integrated into Wayland pacing traces
  (`surface_lock_ns`, `queue_lock_ns`, `wsi_ns`, `thread_cpu_ns`).
- Three-layer cross-machine performance suite (`bench_suite`, `e2e_perf_invariants`,
  Schema v1 JSON reporting with atomic file replacement, and fail-closed
  `OPTICS_PERF_BASELINE` comparison) documented in
  `docs/dev/standards/performance.md`.
- DMA-BUF offscreen ring integration coverage (`test_dmabuf_ring`).

### Changed

- `gfx` offscreen DMA-BUF memory FDs are cached per ring slot and duplicated on
  export rather than re-exporting device memory on every frame, and closed
  cleanly on surface image destruction.
- Wayland presenter thread name shortened to `optics-present` to fit Linux's
  15-character `pthread_setname_np` limit.

### Fixed

- Cocoa (`app_cocoa.m`), Win32 (`app_win32.c`), Wayland (`app_wayland.c`), and
  backend-less window hooks dispatch cleanly to active thread-local headless
  sessions.
- `optics_app` active-application context is thread-local so concurrent headless
  sessions never race on `optics_app_prefers_dark()` or `optics_app_toggle_devtools()`.

## [0.0.107] - 2026-12-13

### Added

- Add a regional damage benchmark and regression coverage for damage history,
  rotating image repair, and preservation of unchanged pixels.

### Fixed

- Start the Wayland pacing collector's shutdown self-test clock after the
  child is ready so slow interpreter startup cannot change the expected signal.

## [0.0.106] - 2026-12-11

### Added

- Wayland pacing traces can stream numbered, nonblocking datagrams to an
  external collector (`OPTICS_TRACE_PACE_FD` via
  `tools/probes/capture_wayland_pace.py`, with optional `--duration`) so events
  survive interrupted runs, and record `decision`, `acquire`, and per-frame
  `host_record_ns` timings.
- `default_theme` accepts `--pace-label` to drive a continuous small-region
  sidebar counter across scrolling and page switches for Wayland pacing
  qualification.

### Changed

- `gfx` Vulkan partial-paint passes clear only the disjoint damage rectangles
  and clip root-pass draws to each intersecting damage rectangle instead of
  shading untouched gaps between bands.
- `gfx` Vulkan device-addressable buffer pools start at 1 MiB and grow
  progressively toward the standard block size to reduce cold residency
  overhead for small scratch allocations.
- `text` caches bounded hinted FreeType outlines for fractional subpixel glyph
  positions so new horizontal phases rasterise without re-running font hinting;
  cached outlines are freed on `optics_text_compact` and context release.

### Fixed

- Wayland display pacing distinguishes bufferless keepalive frame callbacks
  from callbacks attached to real painted frames, allowing new host animation
  or UI damage to replace an idle grant immediately while keeping active
  frames paced in lockstep.

## [0.0.105] - 2026-12-10

### Added

- `text` lays out styled spans: `optics_text_paragraph_opts.spans` partitions a
  paragraph into `optics_text_span`s that inherit the paragraph style field by
  field. Spanned lines carry runs in visual order (bidi-correct), each with its
  span index and a baseline-aligning `y`. `line_gap` adds leading without
  fixing the line height. Colour changes do not re-lay out text (ADR-0204).
- `ui` labels take spans (`optics_ui_label_opts.spans`, `optics_ui_text_span`:
  size, weight, colour, background, family, italic) and wrap as one paragraph.
  Rust: `Frame::rich_text(&[TextSpan])`.
- Scroll areas can hold their end: `optics_ui_scroll_opts.anchor =
  OPTICS_UI_SCROLL_ANCHOR_END` (chat transcripts, logs). Rust:
  `ScrollBuilder::anchor`, `Frame::scroll_offset`, `Frame::scroll_to`.
- `optics_ui_stats` reports typed overflow causes (`optics_ui_overflow`) and the
  first sibling id collision (`duplicate_count`, `duplicate_id`,
  `duplicate_parent_id`). Rust: `Ui::stats()` with `Stats` / `Overflow`.
- Rust parity with the C descriptors: `FlexBuilder::{align, self_align, style,
  tooltip, disabled, error}`, `LayoutOpts` mirrors every layout and box field,
  `patterns::PopupMenu` exposes `width` / `item_height`, `key::char` for
  printable shortcuts, and a safe `IconPath` / `VectorIcon` builder with a typed
  `IconId` plus `Frame::register_icon` (ADR-0203).

### Changed

- Widget identity (ADR-0203): a label keys only an interactive widget (button,
  checkbox, slider, selectable). Labels, separators, icons, images and id-less
  fields are positional, so equal text, two separators or two icon-only buttons
  no longer collide and silently drop a node. `optics_ui_current_id(ui, "")`
  returns 0.
- `"##key"` suffixes are interpreted only by keyed widgets; other text
  containing `"##"` (a Markdown heading, code) is drawn and announced in full.
- A style- or clip-depth overflow no longer makes the frame unpresentable; only
  arena exhaustion does.

### Fixed

- Wayland frame pacing traces retain recent events in memory and write them
  after shutdown, so slow stderr cannot stall frame updates. An unrecoverable
  frame failure ends the window run with a failure status in both presentation
  modes. Acquire timeouts keep the frame dirty for retry.
- An inherited whole-label text span uses the plain label's placement and
  fitting, including alignment within a fixed or stretched box.
- Vulkan swapchain layout transitions now share the acquire wait's first-use
  stage. The canvas enables the required fragment discard capability and
  preserves its push-constant layout without requesting shader integer-64
  support for padding.
- Vulkan blur, backdrop and shadow compute shaders use explicit mip sampling
  on the baseline device. Custom compute shaders can use
  `optics_gfx_bindless_sample_level` from the installed bindless header. The
  Vulkan device also enables non-uniform indexing for bindless storage buffers.
- The `custom_effect` example reports rendering and output failures with a
  nonzero exit status and releases resources on every exit path.

- `window` hands the compositor the damage it drew instead of the whole surface
  (ADR-0205). Every presenter now records its damage in the surface's ledger at
  frame begin, so the Vulkan present carries it as `VkPresentRegionsKHR`.
  Before, every frame was recorded as full, and Mesa damaged the whole buffer
  on every commit, overriding the backend's own per-rectangle
  `wl_surface_damage_buffer`. The compositor re-composited the whole window on
  every frame; on a throttled 120 Hz laptop panel that pushed its flips to every
  second vblank, so optics animated at 60 Hz. The canvas pass is now scoped by
  gfx's repaint scope, which also covers the history a non-content-backed image
  missed.

### Breaking (ABI)

- `optics_ui_overflowed` and `optics_ui_has_duplicate_ids` (use
  `optics_ui_get_stats`). Rust `Ui::overflowed` / `Ui::has_duplicate_ids`
  (use `Ui::stats`).
- The outer `box` of `optics_ui_place_opts` and `optics_ui_pressable_opts`:
  `layout.box` is the container's only box.
- Rust `patterns::popup_menu` (use `PopupMenu::new(id).show(...)`) and the
  raw-command `Ui::register_icon(cmds, runs, paint)` (use `VectorIcon`).

### Migration

- `optics_ui_overflowed(ui)` → `optics_ui_get_stats(ui, &s) && s.overflow`;
  `optics_ui_has_duplicate_ids(ui)` → `s.duplicate_count > 0`.
- `(optics_ui_place_opts){.box = {.id = "m"}, .layout = {...}}` →
  `(optics_ui_place_opts){.layout = {.box = {.id = "m"}, ...}}`; the same for
  `optics_ui_pressable_opts`.
- Code that found a label by `optics_ui_current_id(ui, text)` gives the label an
  explicit `box.id`.
- Rust `LayoutOpts` literals keep compiling; `PlaceOpts` gains no `box`.

## [0.0.104] - 2026-12-08

### Added

- `gfx` can draw and record analytic Gaussian shadows for rounded rectangles
  and squircles on CPU and Vulkan canvases. `ui` uses these shadows for widget
  boxes, with coverage masked by the caster silhouette.
- C and Rust UI expose quintic ease-out and a critically damped spring preset.
  Rust UI also exposes `Color::lerp` for premultiplied colour interpolation.
- Rust `gfx` effect images accept `ImageDrawOpts` through `draw_with`, including
  opacity, clipping, tint, and rounded geometry.

### Fixed

- Destroying a CPU canvas frees pooled compositing layers, including layers
  already restored. Destroying a Vulkan device frees its one-shot command
  pools and tracking storage.
- Copy-on-write image updates reclaim the old image backing when its final
  snapshot is released concurrently.
- DMA-BUF imports rejected by Vulkan with an incompatible external allocation
  return `OPTICS_GFX_ERROR_UNSUPPORTED` and leave the caller's descriptors open.
- Lavapipe disjoint DMA-BUF imports return `OPTICS_GFX_ERROR_UNSUPPORTED`
  before Vulkan binds the planes, avoiding a crash when a plane is left unbound.

## [0.0.103] - 2026-12-08

### Changed

- **`gfx`: `shaderDrawParameters` is a required device feature.** Slang lowers
  `SV_VertexID` to `gl_VertexIndex - gl_BaseVertex`, so the canvas's own vertex
  shaders, and any user shader that reads `SV_VertexID`, declare the SPIR-V
  `DrawParameters` capability. Devices without the feature were already unable
  to run them; selection now says so up front. Every Vulkan 1.3 desktop driver,
  lavapipe and MoltenVK support it.

- **`text`: trailing spaces hang when a line is fitted.** A line whose text
  fits exactly now breaks at the space after it. Before, the break was lost
  whenever text plus that space overflowed, and the line fell back to an
  earlier opportunity (UAX #14, CSS `white-space`). Which lines this changed
  depended on the font's space width.

- **`window`: one key-id rule for every backend (ADR-0202).** Native key codes
  now map to key ids in one shared, headlessly tested translation unit
  (`src/platform_keymap.c`) instead of a switch in each backend. Named keys map
  by native code. Every other key maps by the character it produces with no
  modifiers in the active layout: printable ASCII, letters lowercased. Keypad
  keys report the key they act as (Enter is `RETURN`, digits and operators
  their ASCII, Num Lock off the navigation ids). Behaviour changes:
  - Win32 no longer leaks raw virtual-key codes. Numpad 1 was `'a'`, Page Up
    `'!'`, Insert `'-'`; Numpad 1 is now `'1'`, and keys with no id produce no
    key event.
  - Win32 letter ids come from the layout character, as on Wayland and Cocoa.
    On non-Latin layouts, `Ctrl+<letter>` shortcuts now match nothing on every
    backend.
  - Cocoa reads `charactersByApplyingModifiers:0`. Shift+A was `'A'` and is
    now `'a'`, and the release edge always carries the press's id. The minimum
    macOS is now 10.15, set as the deployment target; Objective-C builds with
    `-Werror=unguarded-availability-new`, and the pre-10.15 fallbacks are gone.
  - Wayland reports keypad Enter as `RETURN`, keypad digits and operators as
    ASCII, and keypad navigation as the navigation ids.

### Added

- **`ui`: native text-editing keys on macOS (ADR-0202).**
  `optics_ui_desc.key_convention` selects `OPTICS_UI_KEYS_PC` (Ctrl bindings)
  or `OPTICS_UI_KEYS_MAC` (Cmd as the shortcut modifier, Option for words,
  Cmd+arrows to line and document ends, Cmd+Backspace/Delete to the line
  ends). Zero (`OPTICS_UI_KEYS_NATIVE`) is the platform's own, so macOS hosts
  get Mac bindings with no change. `optics_ui_get_key_convention` returns the
  resolved value so app shortcuts can use the same modifier; `app`'s devtools
  hotkey now does, and `optics_app_opts.key_convention` forces one for an app.
  Rust: `Ui::key_convention()` / `Frame::key_convention()` returning
  `KeyConvention`, `KeyConvention::shortcut_mod()`, and
  `Config::key_convention()` in `optics-app`.

- **Platform support tiers (ADR-0202).** `docs/dev/cross-platform.md` states
  each platform's tier (Builds / Renders / Conforms) as the strongest gate its
  CI runs. The Windows job now runs the `integration` suite, including
  `canvas_consistency` against the CPU oracle, on MSYS2's Mesa lavapipe, and
  both Linux (headless Sway) and Windows run the `conformance` real-window gate
  with native input injection and frame-capture pixel verification.

- **`gfx`: pollable completion `sync_file` for windowed frames.**
  `optics_gfx_frame_request_completion_fd` and
  `optics_gfx_frame_take_completion_fd` opt in to a separate exportable
  `SYNC_FD` binary semaphore on windowed submissions without interfering with
  WSI present signalling. Rust: `Frame::request_completion_fd()` and
  `SubmittedFrame::take_completion_fd()` in `optics-gfx`.

- **`window`: cross-platform frame capture on Win32 and Cocoa.**
  `OPTICS_WINDOW_CAPTURE` frame capture is now wired into both presenter-thread
  and synchronous submit/present paths of the Win32 and Cocoa backends (matching
  Wayland), with atomic file replacement and sharing-violation retry on Windows.

### Fixed

- **`gfx`: long strokes rasterize on every libc.** The coverage rasterizer's
  crossing test used an absolute tolerance of `1e-6`, below one float ulp at
  canvas coordinates (7.6e-6 at |x| ~ 64). Edges on one line, evaluated from
  different endpoints, read as crossing, and each split re-found them. Whether
  that exhausted `COV_MAX_SPLITS` depended on how `qsort` orders equal keys, so
  a 2600-point ring stroke failed on Windows (MSVCRT) and passed with glibc.
  The tolerance is now a few ulps of the compared coordinates, and the
  active-edge order has a total tie-break. The same stroke takes 30 splits
  instead of 9,259. `canvas_cpu_unstable_sort` reruns the CPU canvas tests
  against an interposed unstable `qsort` on Linux.
- **`ui`: `<optics/ui.h>` compiles as C++.** The `optics_ui_insets_*`
  helpers returned compound literals, which C++ lacks (clang 19 rejects them
  under `-Wpedantic`).
- **`gfx`: headless devices are free of validation errors.**
  `VK_EXT_swapchain_colorspace` was enabled on instances without
  `VK_KHR_surface`, and `VK_EXT_hdr_metadata` on devices without
  `VK_KHR_swapchain`. Both are now WSI-only, like `VK_KHR_incremental_present`.
- **`window`: the Cocoa accessibility bridge compiles.** `cocoa_walk.origin`
  was declared `NSRect` but holds a point.
- **`text`: fribidi is included as `<fribidi.h>`**, the form `fribidi.pc`
  supports on every platform (Homebrew LLVM does not search
  `/usr/local/include`).
- **Tests and tools run on Windows.** `optics_test_setenv` replaces POSIX
  `setenv`/`unsetenv`; `check_leaks.py` finds MinGW `.obj` files; and
  `check_library_purity.py` no longer trips over MSYS2 Python's mixed path
  separators.
- **CI proves what it claims.** `spirv-val` is installed on every runner, so
  jobs get past Configure. GPU lanes find the lavapipe ICD by glob and set
  `OPTICS_TEST_REQUIRE_GPU=1`; before this, the Ubuntu lane's stale ICD path
  skipped every GPU test while the job stayed green. clang-format is pinned to
  22.1.8, and `tools/format.sh` refuses other major versions. The sanitizer
  build installs `libclang-rt-19-dev`.

- **`ui`: field-wise theme equality without padding UB.** Replaced
  `memcmp(&ui->theme, ...)` with `optics_ui__theme_equal()` (with reflexive
  NaN handling and a `static_assert` on struct tail size) so unspecified struct
  padding bytes never trigger spurious repaints or infinite animation loops.
- **`build`, CI: Apple Silicon macOS deployment target.** `meson.build` now
  sets the macOS deployment target to `11.0` on `aarch64` and `10.15` on
  `x86_64`, and the macOS CI lane runs on Apple Silicon.
- **Docs: drag-and-drop on Windows and macOS.** `cross-platform.md` listed
  drag-and-drop as Wayland-only. Win32 and Cocoa have implemented it since
  ADR-0086, and `optics_window_supports` already said so.

## [0.0.102] - 2026-12-07

### Added

- Windowed Vulkan surfaces forward display damage to the compositor when
  `VK_KHR_incremental_present` is available. Damage accumulates across writes
  until a successful present, and the swapchain falls back to a full present
  when regional damage is unavailable.

## [0.0.101] - 2026-12-06

### Fixed

- **`optics-build`: a static link names each Optics archive once.** With
  pkgconf 1.8 (Ubuntu 24.04), `pkg-config --static` repeats an upstream
  module's closure, so `optics-window-sys` emitted
  `cargo:rustc-link-lib=static:-bundle=optics_gfx` twice, and rustc refuses a
  library named twice when either occurrence carries link modifiers
  (`overriding linking modifiers from command line is not supported`). Every
  static Rust build on Ubuntu 24.04 failed to compile; pkgconf 2.x merges the
  repeat, which hid it. Each archive is now emitted once, at its last
  position, which keeps dependents ahead of their dependencies; system
  libraries pass through unchanged. Unit tests pin the repeated closure, the
  unrepeated one, and the Windows verbatim form.

## [0.0.100] - 2026-12-06

### Added

- **`optics_gfx_frame_get_target_info` — the recording frame describes its own
  target (ADR-0200).** A caller-owned `optics_gfx_graphics_pipeline` needs the
  target's pixel format (`color_format` is required and must match the
  attachment) and its device-pixel extent (viewport/scissor units), and neither
  was reachable: `optics_gfx_frame` is opaque, and `window`/`app` never expose the
  surface. The new accessor returns `optics_gfx_frame_target_info` — device-pixel
  `width`/`height` and the negotiated `format` — from one snapshot, so a resize
  cannot produce a viewport that disagrees with its attachment format. `window`
  and `app` are unchanged; no host ever holds a surface. Rust:
  `Frame::target_info()` returning `TargetInfo`.

- **`examples/getting_started/shader_window` — a fragment shader in a real
  window.** The starter between `canvas_window` (vectors) and `custom_effect`
  (compute, headless): a full-screen fragment shader with `resolution`, `aspect`,
  `time` and `pointer` in its push block, drawn by `prepare` into the frame's
  default attachment. Its pipeline takes `color_format` from
  `optics_gfx_frame_get_target_info`, so it draws correctly on an RGB10A2/HDR
  container and at any device-pixel ratio, and its `time` is elapsed
  `optics_window_now_ns`, so it animates at the same speed at any refresh rate.
  The fragment stage owns the push block (`optics-sc` emits
  `shader_window_frag_push` with per-offset `static_assert`s) and the vertex stage
  is compiled with `--no-push-struct`, so there is exactly one struct for one
  layout.

- **Planar YCbCr and multi-plane dma-buf import (ADR-0201).**
  `optics_gfx_image_import_dmabuf` accepts 1..=`OPTICS_GFX_DMABUF_MAX_PLANES`
  planes: multi-plane modifiers and the new `OPTICS_GFX_FORMAT_NV12` /
  `OPTICS_GFX_FORMAT_P010` (2-plane 4:2:0, limited range). The canvas samples
  luma and CbCr through per-plane bindless views and decodes with BT.2020 NCL
  when the import's colour tag has BT.2020 primaries, BT.709 otherwise. Planes in
  one buffer share one allocation; planes in distinct buffers import as a
  disjoint image when the modifier supports it, and are `UNSUPPORTED` (fds left
  with the caller) when it does not. The planar formats are import-only:
  `optics_gfx_format_to_vk` maps them to `VK_FORMAT_UNDEFINED`, so image,
  target, surface and pipeline creation refuse them. Status: scaffolding — no
  in-tree caller imports a dma-buf.

- **Integration tests.** `frame_target_info` creates its surface with an
  explicit offscreen format so the reported format cannot be satisfied by a
  constant, and draws with it into the default attachment. `shader_window_pixels`
  runs the starter's shader pair headless and asserts per-pixel variation plus
  that both `time` and `pointer` change the readback. `dmabuf_ycbcr` imports an
  NV12 frame from a memfd-backed `/dev/udmabuf` and compares every pixel with
  the BT.709 decode drawn through the same canvas path.

### Changed

- `optics_gfx_image_update_region` packs strided and premultiplied rows straight
  into the mapped staging buffer; the intermediate heap copy is gone.
- `docs/how-to/write-a-custom-effect.md` documents the graphics-pipeline path
  that the format accessor and the new starter complete, including the
  both-stages-share-one-push-extent rule and the `--no-push-struct` split.

### Breaking (ABI)

- `optics_gfx_format` grows `OPTICS_GFX_FORMAT_NV12 = 15` and
  `OPTICS_GFX_FORMAT_P010 = 16` (Rust `Format::Nv12` / `Format::P010`).
- **Rust: one `Image::import_dmabuf(&Device, DmabufImage)` (ADR-0201).**
  `import_dmabuf(device, w, h, format, modifier, fd, offset, stride)`,
  `import_dmabuf_borrowed`, `import_dmabuf_with_acquire_fence` and
  `import_dmabuf_with_color_space` are removed. `DmabufImage` carries the
  planes (`DmabufPlane { fd: OwnedFd, offset, stride }`), the optional acquire
  fence, the `DmabufOwnership` lease (newly exposed; `Borrowed` by default) and
  the colour space. Every fd is consumed on success and closed on error.
  Migration: a caller of `import_dmabuf_borrowed` passes
  `fd.try_clone_to_owned()?` — the old function let gfx close a descriptor the
  caller was told it still owned.
- **Rust: `DMABUF_DEVICE_EXTENSIONS` and `DMABUF_SYNC_DEVICE_EXTENSIONS` are
  removed.** Request `DeviceFeatures::DMABUF` / `DeviceFeatures::DMABUF_SYNC_FILE`.

## [0.0.99] - 2026-12-04

### Added

- **The shader contract now covers the graphics interface (ADR-0199).**
  `optics-sc` reflects a vertex shader's input locations and float32 formats
  into the generated header and `optics_gfx_shader_info`, and counts a fragment
  shader's `SV_Target` outputs, and reflects the vertex→fragment varyings on
  both sides. `optics_gfx_graphics_pipeline_create` now requires the pipeline's
  `vertex_binding` to match the shader's inputs (location and component count,
  no missing or extra attribute), requires exactly one fragment colour output,
  and requires every fragment input to have a vertex output at the same
  location with the same component count and scalar class. A mismatch is
  `OPTICS_GFX_ERROR_INVALID_ARGUMENT` with the offending location, instead of a
  frame reading the wrong bytes.

- **`optics-build::compile_shader` for Cargo consumers (ADR-0199).** A build
  script now calls one function instead of spelling `slangc` flags:
  `ShaderCompile` / `ShaderStage` / `compile_shader` discover `optics-sc`, the
  contract and the shared snippets through `pkg-config optics-gfx-shaders`,
  emit `cargo:rerun-if-changed`, optionally pass `--out-rs`, and return the
  tool's diagnostics verbatim. `crates/optics-gfx-sys` now binds
  `<optics/gfx/shader.h>`.

### Changed

- **Canvas and tile push layouts are tied to reflection (ADR-0199).** Every
  generated canvas header states each reflected field's offset even under
  `--no-push-struct`; `renderer.c` `static_assert`s the shared
  `optics_gfx_canvas_push` members against them. The tile compute shaders now
  emit generated structs, replacing the hand-written push blocks in
  `backend_vk.c` and `test_tile_gpu_compute.c`.
- **`optics-sc` compares reflection offsets with SPIR-V.** A pointer field
  spelled `[[vk::offset(N)]]` made `slangc`'s reflection JSON report offset 0
  while SPIR-V carried N; `canvas_sdf.frag` was affected and is now spelled with
  explicit padding. The tool rejects any future disagreement by field name.
- **`optics-sc --no-spirv-val` is removed.** SPIR-V validation is not optional
  (ADR-0156 / ADR-0197); a build that cannot run `spirv-val` now fails.
- **`optics_gfx_shader_module_create` rejects a word array that is not SPIR-V.**
  The module requires a five-word header starting with the SPIR-V magic number,
  so a hand-built descriptor cannot hand arbitrary memory to
  `vkCreateShaderModule` and call it bytecode.

### Fixed

- **`optics-gfx` (Rust): an offscreen surface's explicit format list dangled
  before `optics_gfx_surface_create` read it.** `create_with_color_options`
  translated `SurfaceColorOptions::offscreen_formats` into a `Vec` inside the
  pNext expression and stored that temporary's `as_ptr()`, so the pointer was
  already freed when the C library copied the array. An SDR-deep-color or HDR
  caller that pinned a container could therefore read freed memory, pick a
  garbage format, or fail. The translated values now live in a local that
  outlives the C call. New
  `crates/optics-gfx/tests/offscreen_formats.rs` creates an offscreen surface
  with a two-entry format list; reverting the fix makes the test fail and
  Valgrind report invalid reads in `optics_gfx_surface_create`.

- **`optics-sc`: `--no-push-struct` emitted a malformed C struct once the push
  offsets were recorded for the shared canvas union.** Field rows carry only a
  name and offset on that path, so the C emitter's type column was empty. The
  C emitter now takes the same `want_push_struct` branch as the Rust emitter:
  a host-owned layout gets the extent and offset macros, never a half-typed
  struct.

## [0.0.98] - 2026-12-04

### Added

- **`optics-sc`: the shader toolchain driver, and `optics-gfx-shaders`: the
  contract as a pkg-config module (ADR-0197).** Shader support is now three
  layers. The **contract** lives once, in
  `<optics/gfx/shaders/optics_gfx_abi.h>` (preprocessor-only, included by both C
  and Slang), and publishes `shaderdir`, `shader_abi`, `push_constant_bytes` and
  `optics_sc` through `pkg-config optics-gfx-shaders` — a module, not a library,
  so nothing links it. The **toolchain** is `optics-sc`, a native C23
  executable installed to `${bindir}` that owns every `slangc` flag, runs
  `spirv-val --target-env vulkan1.3` on every artifact, reflects the result and
  emits a C header (`#embed` of the `.spv` beside it, the reflected push struct
  with `static_assert`ed size and offsets, the word count, workgroup and
  storage-image format), a Rust module (`pub static SPIRV: [u32; N]`, so
  `include_bytes!`'s alignment-1 array is never handed to a pipeline), and a
  JSON sidecar for inspectors. The **runtime** keeps consuming plain SPIR-V and
  gains no new API in this phase. `optics-sc build --debug` passes `-g -O0` so a
  captured frame is debuggable. `optics-sc check` re-validates a shipped
  artifact against an installed contract. New `tests/gfx` gate
  `shader_artifact_*` runs that check over every fixture, and
  `tools/check_versions.py` now cross-checks `shader_abi`, the header and the
  push budget.

- **`liboptics_ui`: a text field carries its own adornment.**
  `optics_ui_textedit_opts.leading_icon` / `.leading_icon_size` place a glyph
  inside the field's chrome; the widget reserves its box plus `gap` out of the
  text viewport, so caret, selection, scroll, hit-testing and IME geometry all
  start after it. Rust: `TextEditBuilder::leading(icon, size)`, plus `radius(r)`
  for the corner-radius atom. `content.icon_origin` publishes where a skin draws
  it (ADR-0196).
- **`liboptics_ui`: navigation reports the routes it can reach (ADR-0198).**
  `optics_ui_nav_opts.out_reachable` (an `optics_ui_nav_reachable`) lists, after
  `optics_ui_nav_end`, the distinct routes of the history: the current route
  and every back/forward entry. Keep what you hold per route while its route is
  listed and dispose it once it is not. The whole set arrives every frame, so
  the rule holds for any command sequence, a same-frame redirect included.
  Rust: `NavResult::reachable()`. The widget gallery uses it to unregister the
  controls page's runtime icon.

### Added (developer tooling)

- **`tools/check_leaks.py`: leak coverage is a gate, and it closed the ledger
  (ADR-0130, amended).** The inventory is derived from `libs/*/include`, so a new
  public `optics_*_create` fails the build until someone declares where its
  release is exercised: `tools/config/leak-lanes.toml` maps each kind to a
  `file::symbol` that must call **both** the constructor and its release (directly
  or through a same-file helper), or `tools/config/leak-exempt.toml` carries a
  reason plus a `replaces` reference that must resolve. A kind with no release
  twin is a failure unless the exemption declares why. The capability check reads
  the *build* — the `observe_attribution` option record plus the compiled
  `observe.c` symbol table — so a debug-only capability cannot ship in release and
  a configuration that stopped reaching the compiler is caught too. 18 public
  kinds: 11 laned, 7 exempted. `--self-test` drives the matchers over synthetic
  sources; four tree mutations were verified to fail it.
- **`liboptics_gfx`: `VkCommandPool`, `VkFence`/`VkSemaphore` and `VkSurfaceKHR`
  are now in the ledger (ADR-0130).** They were declared in
  `<optics/gfx/observe.h>` and recorded by nothing, so a leaked pool or semaphore
  was invisible at every drain point. One typed chokepoint pair per concept
  (`vk_cmd`, `vk_fence` — one row for fences and semaphores, same drain
  assertion) now covers 14 constructions and 39 destructions across
  `surface.c`, `oneshot.c`, `frame.c`, `dmabuf.c`, `image.c`, `effect.c`,
  `dmabuf_acquire.c` and `dmabuf_stub.c`. `VkSurfaceKHR` is a window row: it is
  created and destroyed by the backends, so both the Wayland and Win32 paths
  record it, and `fd_observe.h`'s process-scope helpers lost their `wl_` prefix
  and `window/wayland` owner because they serve every backend.
- **`VkShaderModule` left the vocabulary instead of getting a row.** It lives for
  microseconds inside the factory that uploads it, so a drain row could never fire
  meaningfully; `tools/check_gpu_object_ledger.py` classifies it `temporary` and
  fails the build if the create and destroy ever stop sharing a function. That
  required inlining `make_module` in the canvas renderer: the code was changed to
  fit the guarantee rather than the guarantee weakened to fit the code.
- **New lanes and drain assertions.** `test_resource_leak.c` gained `lane_surface`,
  `lane_canvas` and `lane_effect_filters`; `test_pipeline_swap.c` now asserts that
  surface teardown returns `vk_fence` to zero and drops `vk_cmd` by at least a slot.
  Both are mutation-checked: leaking one pool in `destroy_per_frame` fails with
  `vk_cmd=2`, and skipping one fence destroy in `oneshot.c` fails with
  `vk_fence != 0`.

- **`liboptics_gfx`: `VkPipeline` objects are now accounted for end to end
  (ADR-0197 §6c).** A pipeline handle is recorded when the driver returns it and
  cleared only when it is actually destroyed — by the retire queue, by the canvas
  cache teardown, or in a creation-failure path — through one pair of calls
  (`optics_gfx_pipeline_object_created` / `..._destroyed`). Three defects went
  with it: the `vk_pipeline` row used to track the *wrapper* (released before the
  object died, so an inline destroy and a leak were both invisible), compute
  pipelines were never counted, and canvas pipelines were never counted. A leaked
  or prematurely destroyed `VkPipeline` now appears in the device drain report,
  and the row spans exactly the object's lifetime. The row counts objects, not
  bytes: the driver does not report a pipeline's memory, and byte accounting
  stays on `VkDeviceMemory`. Reported at teardown only if the caller chained
  `optics_gfx_observe_opts` with a logger — which the new lane in
  `tests/gfx/integration/test_resource_leak.c` does, and which was the reason its
  first version asserted nothing: `device_desc.log` is the message logger, not the
  ledger's. `VkPipelineLayout` gets the same treatment (`vk_pipeline_layout`
  row): it had the identical lifecycle — three create sites, five destroy sites,
  zero accounting — so fixing pipelines alone would have repaired an instance of
  the class. `tools/check_gpu_object_ledger.py` (`lint`, with a `--self-test`)
  now enforces the invariant instead of a comment: a create is legal only in a
  function that also calls its accountant, and a destroy only inside the
  chokepoint, which must keep both its raw `vkDestroy*` and its ledger release.
  All 49 Vulkan ownership entry points are now classified (accounted /
  temporary / file-scoped / module-owned / device) so a new Vulkan object type is
  a build break until someone says who owns it — guarding five symbols and
  calling the ledger "total" was the earlier mistake.
  Both pipeline factories also collapse their per-error-path cleanup into one
  `fail:` epilogue — the old shape repeated the `vkShaderModule` destroys at every
  `goto fail`, so the next error path added would have forgotten one. All three
  factories also create into a local handle and assign on success: Vulkan leaves
  the output handle undefined when creation fails, so the previous
  "destroy it anyway" reasoning held only when the driver happened not to write.
  The layout row is **`vk_layout`**, not a new kind: `observe.h` already declared
  that name for `VkPipelineLayout / VkDescriptorSetLayout`, and a second name for
  one row splits the ledger in two. The gate now parses the closed vocabulary
  from `observe.h` and rejects any gfx kind literal outside it, which turned up
  pre-existing rot: `vk_target`, `vk_staging` and `vk_memory_external` were
  recorded but undeclared (now declared), and `vk_shader`, `vk_cmd`, `vk_fence`
  and `vk_surface` were declared and recorded by nothing (now marked
  `[unaccounted]`, so the debt is greppable and gate-enforced).

- **`tools/check_canvas_parity.py`: the CPU-oracle claim is now a gate
  (ADR-0197).** `tests/gfx/integration/test_canvas_consistency.c` carries a
  manifest (`PARITY_COVERED(name)` / `PARITY_EXEMPTED(name, "path::symbol", "why")`)
  and the gate requires every `CANVAS_PIPE_*` in
  `libs/gfx/src/canvas/internal.h` to be either witnessed there or exempted with a
  reference that resolves. A new fragment pipeline therefore cannot ship without
  a parity draw or an argued exemption, and a stale or doubled claim fails the
  build (`lint` suite). The parity scene gained real glyph coverage — three
  uniform-coverage atlas cells, the one pipeline whose GPU and CPU inputs differ
  (texture sampling vs host coverage) — so the manifest states a fact rather than
  an intention.
- **`tests/gfx/integration/test_pipeline_swap.c` (ADR-0197).** Replacing a
  pipeline with frames in flight is the mechanism the developer loop rests on and
  had no test. It now asserts, per factory, that a release *parks* the
  `VkPipeline` (a delta on the retire FIFO around each release, mutation-checked:
  an inline `vkDestroyPipeline` fails it), that the FIFO drains to zero after the
  device is idle, that the wrapper ledger balances, and — when the validation
  layer is installed — that the whole 150-replacement churn produces no validation
  error. A *leaked* `VkPipeline` is not observable through any portable API, and
  the test says so rather than pretending otherwise.
- **`tests/gfx/integration/test_external_consumer.sh` (ADR-0197).** Writes its own
  shader *and* its own C file into a scratch directory, compiles with the
  discovered `optics-sc`, and links a consumer — discovering everything through
  `pkg-config optics-gfx-shaders`. Runs as a `tooling` test against the build tree
  (`--uninstalled`) and in CI against a staged install (`--prefix`).
- **`-Ddev_shader_reload=true` (ADR-0197).** Compiles
  `libs/gfx/src/dev/reload.c` into the library and exports
  `optics_gfx_dev_module_reload` — read a freshly compiled `.spv` from disk and
  create a module from the generated header's reflected facts. Off by default and
  absent from a normal build (`nm -D` on the release library shows no such
  symbol), so the shipped library keeps "no compiler, no file I/O". Header at
  `libs/gfx/dev/reload.h`, deliberately not installed. New
  `tests/gfx/integration/test_dev_shader_reload.c` runs in such a tree and proved
  the helper's first version wrong: a 16-byte text file was accepted as a module
  until the SPIR-V magic check was added.

### Changed

- **`liboptics_gfx` (breaking): pipelines take a validated shader module, not raw
  bytes (ADR-0197).** New `<optics/gfx/shader.h>`:
  `optics_gfx_shader_module_create` accepts the bytecode plus the facts
  `optics-sc` reflected, and rejects by name what used to be silent — unaligned
  bytecode, an empty module, an unknown stage, a push block past
  `OPTICS_GFX_PUSH_CONSTANT_BYTES`, a storage format gfx cannot bind, and an
  artifact built against another `OPTICS_GFX_SHADER_ABI`
  (`OPTICS_GFX_ERROR_UNSUPPORTED`). `optics_gfx_compute_pipeline_desc` loses
  `spirv`, `spirv_word_count`, `entry_point` and `push_constant_bytes` for one
  `module` field; `optics_gfx_graphics_pipeline_desc` loses its eight shader
  fields for `vertex_module` / `fragment_module` and rejects a pair whose push
  extents differ. The generated `<stem>.shader.h` now also defines
  `<STEM>_MODULE_DESC`, a ready-made descriptor, so no reflected fact is re-typed
  at a call site. Modules are refcounted and device-free; a pipeline retains the
  ones it was built from.
- **`liboptics_gfx`: new `OPTICS_GFX_ERROR_FORMAT_MISMATCH` (11) and
  `optics_gfx_deferred_pass_desc.module` (ADR-0197).** A deferred pass that names
  its shader module is checked against every output image at registration, so a
  shader built for `rgba16f` writing an `RGBA8_UNORM` target is a named error at
  the caller's line instead of a black frame. Naming the module is optional; a
  pass that omits it gives up that check and nothing else.
- **Every shader in the tree is now built by `optics-sc` (ADR-0197).** The 21
  library artifacts and 6 test fixtures move from hand-written `slangc` command
  lines to one artifact table each in `libs/gfx/meson.build` and
  `tests/gfx/meson.build`; output is byte-identical to the previous rule.
  Consequences visible in the source: the 30 hand-written `#embed` blocks and
  their byte arrays are gone (`#embed` now appears only inside a generated
  header, and `tools/check_library_purity.py` fails the tree if it appears
  anywhere else), `make_module`/pipeline creation take the reflected word count
  instead of `sizeof`, and the effect push blocks are the shaders' own structs
  generated from reflection, with `static_assert`s on every field offset. The
  canvas push block stays hand-owned: ten pipelines share one union
  (`optics_gfx_canvas_push`), so those artifacts pass `--no-push-struct` and the
  header states the extent only.
- **`liboptics_gfx` effects select a storage variant by index, not by file name
  (ADR-0197).** `effect_blur_shaders[2]`, `effect_backdrop_shaders[2]` and
  `effect_shadow_shaders[2]` carry the bytecode, the reflected push extent and
  the storage-image format per variant, so the `is16f ? a : b` triples at each
  call site become one lookup. A `static_assert` pins index 0 to `rgba8` and
  index 1 to `rgba16f` from the reflected formats: swapping the two `-D` defines
  is now a compile error rather than a black frame.

- **`liboptics_ui` (breaking): a theme is a literal palette.**
  `optics_ui_set_theme` no longer rewrites zero colours: `transparent` is a
  value, not "unset". `color_surface_sunken = transparent` is now a transparent
  well instead of being silently replaced by `color_hover`/`color_bg`, and the
  status tones and slider colours stop inheriting from the accent. Tokens a
  caller's struct is too old to reach still default through the size tag.
  `optics_ui_theme_normalize` now fills geometry only. Start from a preset
  (`_default`, `_dark`, `_classic`) (ADR-0196).
- **`liboptics_ui` (breaking): a widget's fill is its `bg` atom or its well.**
  `textedit`, `checkbox` and radio consult `OPTICS_UI_STYLE_BG` (alpha 0 = paint
  no surface) and otherwise rest on `color_surface_sunken`; the old
  `border_width > 0` switch is gone, so `bg` means what the cascade says it
  means. Hover is now a wash composited over the resting surface for single-line
  fields too, and a transparent base derives no hover/pressed colour.
- **`liboptics_ui`: concentric text inset computed from the corner arc.**
  `r - sqrt(r² - (r - pad)²)` replaces the `radius * 0.8` estimate, which pushed
  a pill field's text (and caret, and click target) 799 px right at radius 999.
  Radii past half the box height are clamped to it, because that *is* a pill.
- **`liboptics_ui`: the text-edit viewport is a four-sided inset.**
  `optics_ui_widget_content.edit_inset` becomes `optics_ui_insets` (it was a
  symmetric point). With a leading adornment the left inset is wider than the
  right, and a symmetric clip would have cut `glyph + gap` off the right edge —
  precisely the strip `scroll_follow` treats as visible, so the caret could
  scroll into a region the clip removed. The default skin now clips to the same
  rectangle the widget's own geometry assumes.

### Breaking (ABI)

- `optics_ui_textedit_opts` and `optics_ui_widget_content` grow fields
  (appended). Binaries built against the previous header must be recompiled; the
  SONAME carries the full version, so a mismatch fails to load.
- **`optics_ui_node_state` takes a destructor (ADR-0198).** The signature is now
  `optics_ui_node_state(node, bytes, release)`, with
  `optics_ui_node_release_fn release` run exactly once per allocation,
  immediately before the bytes are freed (at reap after the leave grace, or at
  `optics_ui_release`). Size and release together are the node's fixed state
  type: a mismatch returns `nullptr`. `optics_ui_release` now tears down the
  node store first, so destructors run while text, icons and the device are
  alive. Migration: plain-data state passes
  `nullptr`; state that owns a buffer, gfx object or handle passes the function
  that releases it, and stops leaking it when its view goes away.
- `optics_ui_nav_opts` grows `out_reachable` (appended).

## [0.0.97] - 2026-12-03

### Added

- **`liboptics_ui`: rounded images.** `optics_ui_image` clips to a rounded
  rectangle when the call carries an explicit `OPTICS_UI_STYLE_CORNER_RADIUS`
  style atom (opt-in, so the theme radius never starts rounding existing
  textures). Rust: `Frame::image_rounded`.
- **`liboptics_ui`: column pressables.** `optics_ui_pressable_opts.axis`
  (zero = `OPTICS_UI_ROW`, the previous behaviour) lets an interactive container
  stack its children vertically.
- **`liboptics_app`: `optics_app_prefers_dark()`** reports the running
  application's resolved scheme (forced dark, or the live desktop preference),
  so hosts that paint their own palette can follow light/dark switches without
  a second watcher. Rust: `Application::prefers_dark`.
- **`liboptics_window`: developer frame capture.** With
  `OPTICS_WINDOW_CAPTURE=<path>` the Wayland backend writes presented frames to
  `<path>` as a PPM, replaced atomically and throttled by
  `OPTICS_WINDOW_CAPTURE_INTERVAL_MS` (default 250, floor 1), for verifying
  rendered output on compositors that refuse screen-capture protocols.

### Changed

- **`liboptics_gfx`: SDF shapes batch into one draw.** Per-shape parameters
  (inverse transform, corner radii, box, stroke, curvature, coverage) move out
  of push constants into a per-frame instance ring read through buffer device
  address, and a new `canvas_sdf.vert.slang` carries the instance index in the
  vertex stream's spare lane as a flat integer. Consecutive rounded rects,
  circles, rings, and shadows therefore coalesce into one `vkCmdDraw` instead of
  one draw per shape. Canvas pipelines are also memoized per (kind, blend), so a
  frame that alternates SDF, glyph, solid, and image work no longer takes the
  device-wide pipeline-cache mutex on every switch.

### Fixed

- **`optics-ui` (Rust): `column().id(..)` laid out as a row.** The builder's
  interactive path ignored the column axis; it now passes
  `OPTICS_UI_COLUMN` to the pressable.
- **`liboptics_ui`: a scoped theme override no longer forces a follow-up
  frame.** `optics_ui_set_theme` called mid-frame and restored before
  `optics_ui_end` left the tree converged, but the frame still requested an
  animation frame. A component that scopes a theme per frame therefore
  repainted forever and never quiesced, including under reduced motion.
- **`liboptics_window`: an animation frame requested inside `build()` is
  honoured.** All three backends now feed a `request_animation_frame` raised
  during the build into the display pacer's stay-active input; before, the very
  frame that asked for an immediate follow-up could still fall back to the
  pacer's idle tick.

## [0.0.96] - 2026-12-02

### Changed

- **`liboptics_ui`, `liboptics_app`: the runtime developer inspector is replaced by
  in-process DevTools (ADR-0195, breaking).** `<optics/ui/inspector.h>` and
  `optics_ui_inspector` are superseded by `<optics/ui/devtools.h>` and
  `optics_ui_devtools`: a dockable **Elements / Rendering / Frame / Input & A11y**
  drawer built from ordinary widgets, an element picker that reads the presented
  frame, and zero-damage visual overlays (layout bounds, clip, damage, focus,
  live regions). On the application shell, `optics_app_opts.inspector` (a `bool`)
  becomes `optics_app_opts.devtools`, an `optics_app_devtools_mode`: `OFF`
  (default), `ENV` (enabled when `OPTICS_DEVTOOLS=1` or `open`), or `ON`
  (active immediately); `optics_app_toggle_devtools()` toggles the active run. The
  platform shortcut moves from F12 to Ctrl+Shift+I (Cmd+Option+I on macOS).
  Rust: `Config::inspector()` becomes `Config::devtools(DevtoolsMode)` plus
  `optics_app::toggle_devtools()`. DevTools are behind a compile-time gate —
  Meson `-Ddevtools=enabled|disabled|auto` (`auto` = debug builds only) — so a
  release build contains none of their UI code, overlays, or key bindings; the
  introspection accessors in `<optics/ui.h>` stay in every build. See
  [Inspect and Debug a UI](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/inspect-ui.md) and
  `tests/ui/test_devtools.c`.
- **`liboptics_ui`: `optics_ui_split_handle_v` is now `optics_ui_split_handle`**
  (breaking) with an `axis` field on `optics_ui_split_opts` for stacked panes.
  The old handle was built on `optics_ui_separator`, which never reports a
  press, so it could not be dragged; the new one is a pressable strip
  `handle_width + 2 * hit_expand` thick that drags relative to the press (it no
  longer assumes the pane starts at the window origin) and resizes from the
  keyboard (arrows along its axis, Home/End). Rust: `split_handle` with
  `SplitOpts::stacked`. Covered by `tests/ui/test_split_handle.c`.
- **`liboptics_ui`: `optics_ui_tree_view` follows the WAI-ARIA tree pattern.**
  Rows under a collapsed item are hidden (collapsing previously only changed
  the chevron); the tree is a single Tab stop and takes arrow keys only while
  focus is inside it (it previously consumed them globally, stealing Left/Right
  from text fields built after it); Up/Down/Home/End move focus with the
  selection and scroll it into view; a chevron click toggles without
  selecting; selection tints the whole row; indent guides mark each level;
  rows expose `OPTICS_UI_ROLE_TREEITEM` under an `OPTICS_UI_ROLE_TREE`
  container with `SELECTED`/`EXPANDED`. New
  `optics_ui_tree_opts.focus_selected`. Covered by `tests/ui/test_tree_view.c`.

### Added

- **`liboptics_window`: UI Automation (Windows) and NSAccessibility (macOS)
  transports.** The accessibility bridge is no longer Linux-only: `a11y_win32.c`
  answers `WM_GETOBJECT` with a UIA fragment root over the same semantic snapshot
  the AT-SPI bridge serves (Invoke / Toggle / ExpandCollapse / SelectionItem /
  Value patterns), and `a11y_cocoa.m` publishes an `NSAccessibilityElement` graph
  from it (`AXPress` and focus requests route back through the host seam). Both
  are driven by one platform-neutral mapping in `a11y_util.c` — role →
  affordances, UIA control type, AX role — which is unit-tested on every platform
  (`tests/window/test_a11y_util.c`), so the three transports cannot disagree about
  what a role is. New host seam `optics_window_ui_host.a11y_focus` keeps moving
  focus distinct from activating a node (a screen reader moves focus constantly;
  it must never press what it passes). `optics_window_supports(CAP_A11Y)` now
  reports 1 on Windows and macOS, where those transports are linked.
  **Validation status:** both transports are compile-verified only (zig
  `x86_64-windows-gnu` gate; the macOS CI lane) and need Narrator/NVDA and
  VoiceOver runs on hardware — recorded in
  [Implementation Status](docs/dev/architecture-implementation-status.md).
- **`liboptics_ui`: `optics_ui_pressable_opts.skip_tab`** — focusable by pointer
  and `optics_ui_set_focus` but not a Tab stop, for roving focus in composite
  widgets. `optics_ui_button_opts.skip_tab` is the same option for buttons.
- **`liboptics_ui`: `optics_ui_datagrid` is a keyboard-navigable grid.** One Tab
  stop for the whole grid; Up/Down walk the body rows with the selection and the
  stop following focus, Up from the first row reaches the header row, Left/Right
  pick the column there, Return sorts it, Home/End jump to the ends. Previously
  every visible row and every column header was its own Tab stop (14 stops for a
  4-column, 10-row grid with no arrow keys at all), so keyboard users could only
  sort by tabbing through the entire body.
- **`liboptics_ui`: `optics_ui_datagrid` headers are `COLUMN_HEADER`s** whose sort
  order is announced through the new accessible description
  (`optics_ui_semantics.description` → AT-SPI `Accessible.Description`), and rows
  are named by their cell content instead of `row_7`. Sort state was previously
  expressed only as a chevron glyph, which assistive technology cannot read.
- **`liboptics_window`, `liboptics_ui`: accessible descriptions.** Semantics carry
  `description` (`optics_ui_a11y_desc.description`, internal
  `optics_ui__node_describe`) next to the name, and the AT-SPI bridge answers
  `Accessible.GetDescription` from it instead of always returning empty. The
  presented snapshot owns a copy, like `name` and `value` — the arena ui built the
  string from is reset at the next `optics_ui_begin`, long before the accessibility
  walk reads it.
- **`liboptics_ui`: stable row identity for `optics_ui_tree_view`** —
  `optics_ui_tree_item.id` names an item, and rows are keyed on it. Rust:
  `TreeItem::id()`. `optics_ui_tree_opts.label` names the tree for assistive
  technology (`TreeView::label()` in Rust).
- **`liboptics_ui`, `liboptics_window`: the `COLUMN_HEADER`, `TREE` and
  `TREEITEM` accessibility roles** — `OPTICS_UI_ROLE_TREE`,
  `OPTICS_UI_ROLE_TREEITEM`, `OPTICS_WINDOW_ROLE_TREE`,
  `OPTICS_WINDOW_ROLE_TREEITEM` mapped to AT-SPI `TREE` (65) and `TREE_ITEM`
  (91), and `OPTICS_UI_ROLE_COLUMN_HEADER` / `OPTICS_WINDOW_ROLE_COLUMN_HEADER`
  mapped to `COLUMN_HEADER` (10) — so a tree is announced as a tree of items
  instead of a run of table rows.
- **`liboptics_ui`: every declared accessibility role now has a producer.** Six
  roles were in the public vocabulary, mapped to AT-SPI, and emitted by nothing,
  so assistive technology saw anonymous buttons: `TABLE`/`ROW` now come from
  `optics_ui_datagrid` (rows named by their cell content, `SELECTED` on the
  active row), `MENU`/`MENUITEM` from `optics_ui_popup_menu` and the combobox
  list, `DISCLOSURE` from the combobox trigger (with `EXPANDED`), and `DIALOG`
  from `optics_ui_palette`, whose accessible name comes from the new
  `optics_ui_palette_opts.label` (Rust `Palette::label()`; default
  "Command palette"). Menu, combobox-list and palette rows are no longer Tab
  stops (WAI-ARIA keeps lists out of the tab sequence), which also keeps Tab
  traversal off an open popup's items.

### Fixed

- **`liboptics_ui`: a wrapped row is no longer laid out as a single line.** A wrap
  row with no explicit width takes the width its parent stretches it to, which
  does not exist during the bottom-up measure pass, so it was measured one line
  high; arrange then grew the row to its real line count while the siblings
  behind it kept the one-line offset and overlapped it (and the row's own
  auto-height parent under-reported its height). A wrap row's height now
  settles inside the frame: `flex.c` breaks lines in one place that measure and
  arrange both read, and the solver re-passes until no wrap row needs more
  height than it was given (ADR-0105). Covered by
  `tests/ui/test_layout.c` (`test_wrap_row_measures_all_its_lines`).
- **`liboptics_ui`: tree rows keep their identity across a collapse.** Rows were
  keyed by array position, so when a subtree collapsed, the row that moved into
  a vacated index inherited that index's persisted animation state and the
  keyboard cursor pointed at the wrong item: a hover highlight carried over to a
  different node, and focus could follow it. Rows are now keyed on
  `optics_ui_tree_item.id` and the cursor is re-found by id, so hover, focus and
  the cursor stay on the item (ADR-0035). Unnamed items fall back to their
  position. Covered by `tests/ui/test_tree_view.c`
  (`stable_identity_cases`).
- **`liboptics_ui`: a tree whose selection is hidden keeps its cursor, focus and
  Tab stop.** When the caller left `selected` on a row inside a collapsed
  subtree, no row was the Tab stop (Tab escaped the tree), arrows still moved
  from the invisible row, and the caller's stale selection overrode the cursor
  on every frame so keyboard navigation could not move it. The cursor now clamps
  to the collapsed ancestor, a caller's selection only seeds the cursor when it
  *changes*, and focus left on a vanished row moves to the Tab stop row
  (WAI-ARIA roving focus). Covered by `tests/ui/test_tree_view.c`
  (`hidden_selection_cases`).
- **`liboptics_ui` DevTools (ADR-0195): Elements panel.** Geometry is read from
  the presented frame (every rect and the box model previously read `0x0`,
  because DevTools builds before the frame is laid out); translucent palette
  colours are premultiplied (they rendered over-bright); the node tree is a
  collapsible `optics_ui_tree_view` with a draggable divider to the details
  pane; the selection is always revealed and collapsing over it moves it to
  the collapsed node. The element picker now takes its press from the
  application, so picking a widget no longer presses or activates it, and Esc
  cancels it. Covered by `tests/ui/test_devtools.c`.

### Removed

- **`liboptics_ui`: `<optics/ui/inspector.h>`, `optics_ui_inspector`, and
  `tests/ui/test_inspector.c`** — replaced by `<optics/ui/devtools.h>` (ADR-0195,
  see Changed above).

## [0.0.95] - 2026-12-01

### Added

- **`liboptics_gfx`: `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY`** — first-class usage
  for monotonic sampled images whose `optics_gfx_image_update_region` calls only
  write previously unused, disjoint texels. Snapshots remain immutable and keep
  retired backing images alive, while in-place region updates skip whole-image
  copy-on-write stalls (ADR-0193). Covered by
  `tests/gfx/integration/test_image_update.c`.
- **`liboptics_text`: scoped atlas upload batching** — `optics_text_begin_batch`
  / `optics_text_end_batch` coalesce per-run glyph rasterisations into a single
  per-page GPU region upload when the outermost batch ends (preserving
  page-rollover and clear flushes), and `optics_text_stats.atlas_uploads`
  exposes the upload counter (ADR-0193). Covered by
  `tests/text/integration/test_text_render_pipeline.c`.

### Changed

- **`liboptics_ui`: single-flush text compilation** — `compile_visuals` brackets
  scene traversal in `optics_text_begin_batch` / `optics_text_end_batch`,
  eliminating per-node atlas COW and upload stalls on scale/DPI transitions
  (ADR-0193).
- **`liboptics_ui`: text-scaled control metrics & single-row stretched grids** —
  all pattern defaults (`segmented`, `tab_strip`, `combobox`, `datagrid`,
  `menu`, `tree_view`, `palette`, `toast`) now derive their height from the
  scaled font metric (`optics_ui__control_height`), single-row stretched grids
  fill their container's inner height, and `segmented` uses an equal-track grid
  so segments flush-fit without a trailing dead band (ADR-0194). Covered by
  `tests/ui/test_text_scale.c`.
- **`liboptics_ui`: resolved-box centering & dark accent contrast** — button,
  label, image, and selectable skins centre icons and text against the solved
  box (`center_x` / `center_y` / `text_height`), and `optics_ui_theme_dark()`
  deepens `color_accent` to `#2563eb` for 5.2:1 contrast with white text.
- **`examples/showcase/widget_gallery`**: text scale and reduced-motion toggles
  apply atomically at the top of `on_build` alongside theme polarity (ADR-0193).

## [0.0.94] - 2026-12-01

### Added — Capability closure program (ADR-0186 … ADR-0192)

- **`liboptics_text`: UAX#14 paragraph layout (`optics_text_paragraph_layout`)**
  — pinned Unicode 15.1.0 break classes and pair rules (`uax14.c`), mandatory
  breaks, soft wrap on break opportunities, CJK/emoji breaks, alignment,
  `max_lines` + ellipsis truncation, line boxes with baseline/height, and
  line-aware caret queries (`paragraph_x_for_byte`, `paragraph_byte_at`) that
  fall back to the paragraph's own resolved style. Results are cached per
  context (content+style+width+flags), so steady-state frames allocate nothing;
  high-water scratch is released by `optics_text_compact`. Stage 1 also moves
  `optics_ui_label` onto the engine and deletes its ASCII-space wrapper
  (ADR-0186). Covered by `tests/text/unit/test_uax14.c` and
  `test_text_paragraph.c`.

- **`liboptics_ui`: a navigation stack (`optics_ui_nav_*`)** with a bounded
  history of opaque route indices, browser semantics (push truncates the
  forward tail, `replace`, `back`, `forward`), focus save/restore across a
  route swap, and an edge-triggered change signal. The host owns the route
  table; ui never parses a string. `<optics/ui/patterns.h>`. Covered by
  `tests/ui/test_nav.c` (ADR-0188).
- **`liboptics_ui`: a public introspection contract** — `optics_ui_get_stats`
  (`optics_ui_stats`), `optics_ui_node_at` (topmost node in presented paint
  order, respecting band order and scroll clipping), `optics_ui_node_child_count`,
  `_band`, `_paint_rect`, `_semantics`. Additive ABI (ADR-0189).
- **`examples/showcase/widget_gallery`: the new components have real callers.**
  The Controls page drives `optics_ui_progress` from the exposure slider, a
  `optics_ui_combobox` for density and a "Notify me" button that pushes a
  `optics_ui_toast`; Ctrl+K opens the `optics_ui_palette` over the five pages,
  and an activation navigates through the nav stack.
- **`examples/showcase/widget_gallery`: navigation and the inspector are real
  callers.** The page switch is an `optics_ui_nav_*` stack (sidebar click /
  `1`–`5` push, Backspace or Alt+Left/Right walk history, focus restored per
  route), and the gallery runs with `optics_app_opts.inspector = true` so F12
  opens the inspector on a live application (ADR-0188/0189).
- **`liboptics_ui`: the runtime developer inspector** — `<optics/ui/inspector.h>`
  and `optics_ui_inspector`: F12 toggle, an ABS panel in `OPTICS_UI_BAND_NOTIFY`,
  Tree / Layout / Damage / A11y / Frame panels, and an element picker built on
  `optics_ui_node_at`. `optics_app_opts.inspector` (Rust `Config::inspector()`)
  binds it; `window` still never includes a UI header. The static panels join
  `tests/ui/test_zero_alloc.c`; `tests/ui/test_inspector.c` covers the rest
  (ADR-0189).
- **`liboptics_ui`: `optics_ui/inspector.h` is installed** with the other ui
  headers.

### Fixed — Release inspection

- **`liboptics_ui`: `optics_ui_badge` paints its pill.** A label never paints
  its box's surface atoms, so the badge drew bare text (and a filled badge's
  `color_bg` text was invisible on the light theme). It is now a fit row
  container holding the label; caller style atoms override the badge look.
- **`liboptics_text`: caret queries honour justification.**
  `optics_text_paragraph_x_for_byte` / `_byte_at` measure inside the run that
  owns the position, so carets on a justified line match the drawn glyphs.
  **ABI:** their per-call `style` field is removed; they always use the style
  the paragraph was laid out in.
- **`liboptics_ui`: fixed-capacity text copies never split UTF-8** —
  announcements, toasts, clipboard paste staging and drain, and drag-and-drop
  payloads cut on a code point boundary (D-Bus rejects split sequences). An
  unknown announcement priority is delivered as polite.
- **`liboptics_ui`: navigation.** `optics_ui_nav_replace` no longer carries the
  replaced page's focus onto the new page, and nested nav scopes restore the
  outer scope on `nav_end` (ADR-0188).
- **`liboptics_ui`: palette and combobox.** The palette's stale-highlight
  fallback skips disabled commands, and `highlight` is documented as the
  out-only pointer it always was. The combobox scopes its parts on the id
  stack and keeps state in a dedicated state node (ADR-0188 §3a).
- **`liboptics_ui` (ABI): theme tokens `color_success`, `color_warning` and
  `shadow_overlay`**, appended to `optics_ui_theme`. Toasts use the status
  tones; menu, combobox popup, toast and palette cast the one overlay shadow
  instead of four hardcoded ones. Rust: `Theme::with_success`,
  `with_warning`, `with_overlay_shadow`, `success()`, `warning()`.
- **`liboptics_ui` (ABI): `optics_ui_inspector_metrics.struct_size` removed** —
  nothing read it, and a struct embedded by value cannot version on its own.
  The inspector panel uses the theme border token.
- **`liboptics_gfx`: one layer-area rule.** Both canvas backends narrow a
  layer through one shared `canvas_layer_area` (damage scope + framebuffer
  clamp) instead of two copies.
- **`liboptics_window`: the pacer's unused `presented_time_ns` /
  `present_dropped` inputs are removed**; they return in ADR-0187 stage 2 with
  the capture that fills them.

### Changed — Behaviour and platform truth (clean break, pre-1.0)

- **`liboptics_gfx` (behaviour): `save_layer` `bounds` is a bound, not a hint.**
  Both backends intersect `bounds` (transformed to physical pixels) with the
  active clip and damage scope, draw only inside it, and composite only inside
  it. The CPU backend no longer allocates and frees a full-extent layer buffer
  per save: storage is pooled per depth and only the layer area is cleared and
  blended. A caller that relied on `bounds` being ignored was relying on the
  defect; `tests/gfx/unit/test_display_list.c`'s `layer_bounds_are_hints` case
  becomes `layer_bounds_are_bounds`, and `test_canvas_layer_bounds` is new
  (ADR-0190).
- **`liboptics_ui`: ellipsis and line metrics come from the paragraph engine.**
  `optics_ui__ellipsize_to_arena` no longer re-fits a run codepoint by
  codepoint: it asks `optics_text_paragraph_layout` for one ellipsized line and
  copies the returned byte range. `optics_ui_text_line` gains `height` and
  `baseline`, filled from the paragraph line box (ADR-0186 stage 2a).
- **`crates/optics-ui` (Rust): the new patterns are mirrored 1:1** —
  `patterns::ComboBox` / `ComboBoxItem` / `ComboBoxResult`, `patterns::ToastQueue`
  / `ToastLevel`, and `patterns::Nav` / `NavResult` with `nav_push` /
  `nav_replace` / `nav_back` / `nav_forward`. Safe borrows, CString lifetimes
  kept inside the call, and headless smoke coverage for all three.
- **`liboptics_ui`: `optics_ui_progress`** adds the determinate progress bar:
  one node carries the track and the value rect, clamped to [0, 1], and the
  semantic record is `OPTICS_UI_ROLE_PROGRESS` with the percentage (or a
  caller's `value_text`) as its value — never a slider. Rust:
  `Frame::progress`. Covered by `tests/ui/test_progress.c`.
- **`liboptics_ui` (inspection): `optics_ui_node_style`** returns the style a
  widget actually resolved (bg/fg/border/spacing/corner atoms, text size and
  weight). Resolved style is captured for one node per frame, and only while a
  host asks (the inspector does), so widgets pay nothing otherwise. The
  inspector's Layout panel shows it, the Tree panel rows carry the node's size,
  and Up/Down/Home/End walk the flattened tree. Covered by `tests/ui/test_inspector.c`.
- **`liboptics_ui`: `optics_ui_progress`** adds the determinate progress bar:
  one node carries the track and the value rect, clamped to [0, 1], with an
  indeterminate mode that advances a fixed-width segment and marks the frame
  animating; the semantic record is `OPTICS_UI_ROLE_PROGRESS` with the
  percentage (or "in progress") as its value - never a slider. Rust:
  `Frame::progress`. Covered by `tests/ui/test_progress.c`.
- **`liboptics_ui`: `optics_ui_badge`** adds the filled/outlined status pill
  (a styled label, so semantics stay ROLE_LABEL). Rust: `Frame::badge`.
  Covered by `tests/ui/test_badge.c`.
- **`liboptics_ui` (inspection): `optics_ui_node_style`** returns the style a
  widget actually resolved (bg/fg/border/spacing/corner atoms, text size and
  weight). Resolved style is captured for one node per frame, and only while a
  host asks (the inspector does), so widgets pay nothing otherwise. The
  inspector's Layout panel shows it. Covered by `tests/ui/test_inspector.c`.
- **`liboptics_ui`: `optics_ui_stats.pending_announcements`** exposes the
  live-region ring depth; the inspector's Frame panel shows it.
- **`liboptics_ui` / `liboptics_app`: a live-region announcement channel.**
  `optics_ui_announce` queues up to four fixed-size messages (oldest dropped
  when full); `optics_ui_take_announcement` drains them FIFO with priority.
  `optics_app_opts.announce` receives each message once per frame,
  `optics_ui_nav_opts.route_titles` announces a route change politely, and the
  Rust surface exposes `Frame::announce` / `AnnouncementPriority` — so a host
  with a verified platform transport can speak navigation. The library
  deliberately emits no AT-SPI/UIA/Cocoa event itself until that signature is
  verified. Covered by `tests/ui/test_announce.c` and `test_nav.c`.
- **`liboptics_ui`: `optics_ui_palette`** adds the command palette: a modal
  `BAND_MODAL` panel with a real query field (selection, IME and paste work),
  case-insensitive substring filtering over a host-owned command table,
  Up/Down traversal that skips disabled rows and scrolls the highlight into
  view, Enter to activate and Escape to close. Covered by
  `tests/ui/test_palette.c`.
- **`liboptics_ui`: `optics_ui_toast_push` / `optics_ui_toast`** add a bounded,
  host-owned notification queue: fixed capacity (a burst drops the oldest, never
  the newest), text copied in, aged by the frame delta, rendered as a
  bottom-right `BAND_NOTIFY` stack whose cards carry a level accent on the
  leading edge and a close affordance. Allocation-free on both paths. Covered
  by `tests/ui/test_toast.c`.
- **`liboptics_ui`: `optics_ui_combobox`** joins the patterns layer: a
  descriptor-driven trigger with the selected label, placeholder and chevron,
  and a transient `BAND_POPUP` list. Up/Down traverse the list skipping disabled
  rows (wrapping), Enter commits, and Escape/click-outside close it through the
  engine's dismissal pass - the host keeps no open flag. Returns
  `optics_ui_combobox_result` (trigger id + rect, open, changed) for focus and
  automation. Covered by `tests/ui/test_combobox.c` (69 checks).
- **`liboptics_text` (ABI): justification with per-gap runs.**
  `OPTICS_TEXT_ALIGN_JUSTIFY` distributes the leftover width at the line's
  UAX#14 opportunities (spaces and ideograph boundaries) and reports
  `optics_text_line_run` offsets through `optics_text_line_run`,
  `paragraph.runs` and `line.first_run/run_count`; the last line and truncated
  lines stay start-aligned, and an RTL/mixed line stays start-aligned too
  (`run_count == 0`) rather than being stretched in logical order.
  `optics_ui_label_opts.justify` renders one text command per run. The UAX#14 pair table is now pinned by a conformance test
  over all 400 ordered class pairs. ADR-0186 moves to **Accepted**.
- **`liboptics_ui`: textedit is soft-wrapped by the paragraph engine (ADR-0186
  stage 2b).** One paragraph layout per frame is the line authority for
  click/drag hit-testing, Up/Down/Home/End, triple-click line selection, caret
  geometry, content extents and rendering; `find_line`, `line_length`,
  `prefix_width` and `hit_test_line` are deleted. A field narrower than its text
  now wraps into visual lines, and a trailing newline shows the empty last
  line. Covered by `tests/ui/test_textedit.c`.
- **`liboptics_text` (ABI): `OPTICS_TEXT_ALIGN_JUSTIFY` is removed** rather than
  silently behaving as START; per-gap justification returns with run offsets in
  ADR-0186 stage 3.

- **`liboptics_gfx`: presentation timing is explicit (ADR-0187 stage 1).**
  `optics_gfx_surface_info.present_mode` reports the mode the swapchain was
  created with (`NONE`/`FIFO`/`MAILBOX`/`IMMEDIATE`), so `vsync = false` no
  longer implies MAILBOX without evidence. No present-id, present-wait or
  timing entry point is public until the present-timing bundle lands (stage 2);
  the degraded-only `optics_gfx_frame_present_ex`,
  `optics_gfx_surface_wait_present` and `optics_gfx_surface_present_timing`
  are deleted and descriptor tag 56 is retired. The pacer names the clock it used (`WALL`/`COMPOSITOR`/`PRESENT`) through new
  inputs and the decision. Covered by
  `tests/gfx/integration/test_offscreen.c` and
  `tests/window/test_display_pacer.c`.
- **`liboptics_window`: `optics_window_now_ns`**, one monotonic clock
  (`CLOCK_MONOTONIC` / `QueryPerformanceCounter`) replacing the Wayland, Win32
  and Cocoa backends' private copies. `liboptics_app` times each ui build on it
  and feeds the inspector's `cpu_frame_ms` (previous build), so the Frame panel
  shows a measured number instead of "n/a". Covered by
  `tests/window/test_clock.c` and `tests/app/test_host_binding.c`.
- **`liboptics_ui`: `optics_ui_stats.damage_rects` is defined during a build**
  — it reports the count the last `optics_ui_end` resolved instead of `0`.
  Covered by `tests/ui/test_inspector.c` (ADR-0189).
- **`liboptics_window`: `optics_window_supports(OPTICS_WINDOW_CAP_A11Y)`
  reports the linked bridge.** A Wayland build without libsystemd previously
  answered `1` from a table literal while `a11y_init` returned `-1`; the answer
  is now the bridge's own symbol, so it is still static per build and truthful.
  Asserted by `tests/window/test_capability.c` (ADR-0191).
- **Docs: ADR-0122, ADR-0123 and ADR-0146 are superseded.** ADR-0122's
  Win32/Cocoa display-link and projected-present-time claims, ADR-0123's and
  ADR-0146's hardware-subsurface claims were not true of the tree.
  [ADR-0187](docs/adr/0187-presentation-timing-pulse-contract.md) restates the
  pacing contract, and
  [ADR-0190](docs/adr/0190-layer-composition-bounded-layers-and-transient-surfaces.md)
  defines the layer tiers (in-surface landed, native transient surfaces gated).
  `patterns.h`'s `ADR-Pattern-00N` citations now resolve to ADR-0188.
- **Docs: ADR-0186 (paragraph layout) is Draft and not landed; ADR-0187/0191
  platform timing and a11y parity items are gated.** The implementation ledger
  in `docs/dev/architecture-implementation-status.md` names exactly what is
  reachable and what is not.

### Fixed — Default skin chrome and the surface ramp

- **`liboptics_ui` (ABI): a hovered selectable row asks for the hand cursor.** `optics_ui_selectable_opts.pointer_cursor` (bool, default false = desktop arrow) becomes `optics_ui_selectable_opts.cursor` — `optics_ui_cursor_policy` with `AUTO` (default), `ARROW` and `POINTER` (Rust `SelectableOpts::cursor` / `CursorPolicy`, builders `.pointer()`, `.arrow()`, `.cursor()`). The interaction seam already asks for the hand on EVERY interactive widget under the pointer — buttons, tabs, pressable rows, menus — and the row was the one widget that reset that request back to the arrow, so a navigation rail (a column of clickable rows) was the single place in an application where nothing reacted to the pointer. `AUTO` leaves the seam's request alone, `ARROW` restores the desktop convention for rows that select data rather than navigate, and a row never steals the cursor from its container. Covered by `tests/ui/test_selectable.c`.
- **`liboptics_ui`: a selectable row insets by the GAP token, not the container padding.** A list row took `theme.padding` (12 by default) on all four sides, so a row was `font + 24` tall — 38px at the default font, 42px pitch in any list with a normal gap — and the selected surface wrapped its label in a cushion twice the size the text needed. Rows now inset by `theme.gap` (8): 30px tall, 8px of surface padding on both axes, and the text gutter a heading can align to. `padding` keeps its container meaning; a caller that wants a denser or airier row sets the GAP atom on the row style. Covered by the existing `tests/ui/test_selectable.c` pixel assertions (the selected surface still spans the row box, corners rounded).
- **`liboptics_ui`: `OPTICS_UI_ICON_CHECK`** joins the built-in chrome glyphs (`optics_ui_icon_id`, id 5; Rust `Icon::Check`). It is a stroked polyline in the 24×24 icon box, inset from the edges and weighted to stay legible down to ~12 device pixels.
- **`liboptics_ui`: the default checkbox draws that glyph.** A measured checkbox used to paint a centred white square inside the accent square — a placeholder shape rather than a mark — and the box's corner radius came straight from the card scale (a 14px box with a 4px radius, i.e. a bubble). The mark is now the check icon with a box-scaled stroke, and the radius is capped at 3px. Covered by `tests/ui/test_audit_fixes.c`.
- **`liboptics_ui`: a disabled button keeps a readable label.** The skin filled the control with `color_disabled` *and* drew the label in the same colour, so every disabled action rendered as a bright slab with no text. The fill is now the control's own resting colour tinted toward `color_disabled`, and the label keeps `55%` of the foreground's contrast against that fill (≥ 2:1, asserted in `tests/ui/test_audit_fixes.c`). The link variant dims the same way instead of switching to a fill colour.
- **`liboptics_ui`: surface tokens are a real ramp.** `optics_ui_theme_dark` / `_default` shipped `color_surface_sunken` three levels from `color_surface`. A borderless theme draws control boundaries with surface steps rather than strokes (ADR-0105), and a well the colour of its container is an invisible control: unchecked checkboxes, empty text fields, segmented tracks and slider tracks. The sunken token is now a clear step below the resting surface in both themes. Note for theme authors: `color_surface_sunken` must contrast with `color_surface` **and** `color_bg`.
- **`liboptics_ui`: the stock scrollbar colours are premultiplied.** `optics_gfx_color` is premultiplied AARRGGBB, so the theme's translucent white thumb (built with `optics_gfx_color_rgba`) kept `RGB = 255` and composited as an opaque white bar. Both stock themes now build those tokens with `optics_gfx_color_rgba_premul`.
- **`liboptics_ui`: a primary button's hover and pressed states ride the accent.** Pressed used the resolved `bg_pressed` — a neutral surface — so pressing (or selecting) a primary control turned it grey, and an ambient `bg` scope turned it grey permanently. Hover lifts the accent, pressed deepens it; both stay accent-coloured whatever the surrounding surface.

### Fixed — Container surfaces, scroll chrome and layout

- **`liboptics_ui`: `optics_ui_layout_opts.box.style` paints the container.** Row / column / stack / grid containers read only `opts.bg` / `.border` / `.border_width` / `.corner_radii` and ignored the style atoms in their own `box`, although the field is documented as the box's "sole source of … style". A container built with only `box.style.bg` (the shape every card helper in `examples/showcase/common/design.h` uses) rendered nothing behind its children. The direct fields still win; the style atoms fill what they leave unset. Style atoms are not a scope for children — that remains `optics_ui_push_style`.
- **`liboptics_ui`: scroll areas keep their content off the scrollbar.** The gutter reserved for the bar now includes a small gap, and it is reserved during *measure* as well as arrange. Reserving it only at arrange time clipped the last few pixels of every intrinsically sized row — a trailing badge, a right-aligned value — under the thumb, and left the thumb flush against the content's edge.
- **`examples/showcase/widget_gallery`: the shell fills the display.** The root row grew to the height of its tallest page, so the sidebar footer landed below the window and the rail could not scroll. The shell row now takes `box.flex = 1`; the navigation list scrolls inside the rail and the appearance footer stays pinned.

### Changed — `examples/showcase`: one design language

- **`examples/showcase/widget_gallery`: the rail has a spatial hierarchy, and its selection hangs.** The wordmark stands alone (24px gap), the section heading sits 4px above the list it names, and the appearance block is its own group at the foot. The list gutter is 12px while prose (wordmark, headings, footer) sits at 16px, so a selected row's surface hangs one optical step (4px) past the heading it belongs to — a background that ends exactly on a glyph edge reads as inset by that glyph's side bearing. (`DS_OPTICAL_HANG`; the row surface itself stays full-bleed inside the list viewport, so the scroll clip never truncates it.) The rail draws no seam: the colour step between the two planes is the separation, so the divider stroke is transparent at rest (the split handle keeps its widened hit area and resize cursor).
- **`examples/showcase/common/design.h`** maps the whole palette onto the theme token set (bg / fg / border / hover / active / disabled / surface / sunken / elevated / scrollbar / slider) instead of bg and accent only, and adds `control_bg` for the surface a card hands to its controls (pushed once per card as a style scope, so default buttons stop resting on the page colour). Translucent tokens are premultiplied. Card content stretches; the type scale is one ramp (`DS_TYPE_*` replaced ad-hoc 12.5 / 13.5 / 11.5 sizes); the page column is capped at a readable measure (`WG_CONTENT_MAX_WIDTH`).

### Fixed — Text containment and the text-edit viewport (ADR-0185)

- **`liboptics_ui`: text edits scroll.** A single-line `optics_ui_textedit` whose content is wider than the field scrolls horizontally to keep the caret visible, and a multi-line field scrolls on both axes. Previously the text, selection and caret ran out of the field over neighbouring widgets, and `scroll_y` was never assigned. Pointer hit-testing and the IME caret rect follow the scroll. An unfocused field rests at its origin. A focused flexed field whose solved width changes requests one follow-up frame so the scroll converges on the solved geometry.
- **`liboptics_ui`: the default text-edit skin clips its content** (text, selection, preedit marks, caret) to the viewport, and draws the border after the content.
- **`liboptics_ui`: `OPTICS_UI_TEXT_OVERFLOW_CLIP` clips.** Replay cuts a measured text run at the extent the damage walk reports for it. Previously an over-long run painted past its box, and past its reported damage, which left stale pixels under regional repaint. Runs that fit take no clip.
- **`liboptics_ui`: tab titles ellipsize.** `optics_ui_tab_strip` builds titles with `OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS`, and a closable tab always reserves its close button's slot, so a long title neither runs under the button nor re-truncates on hover.
- **`liboptics_ui`: a text edit drops its selection when it loses focus.** Previously a select-all-on-focus field kept painting its highlight after the user clicked elsewhere. Only the blur transition clears, so a selection set on a field before focusing it (e.g. a rename seeding the file stem) still applies.
- **`liboptics_ui`: a multi-line text edit with more than eight lines no longer writes past its arena line table.**

### Changed

- **Documentation: the build/run guide is user-facing and local development has its own page.** The former `docs/dev/build-and-run.md` moved to [Build and Run from Source](docs/how-to/build-and-run.md) and now covers only configuring, running, reading, and reporting on the shipped programs; contributor material (Cargo runs, debugging, sanitizers, profiling, probes, the rebuild/relaunch loop, and fast unit tests) lives in [Local Development](docs/dev/guides/local-dev.md). The manual pre-release smoke sequence moved to [Release](docs/dev/guides/release.md#manual-pre-release-smoke-run).
- **`liboptics_ui` (ABI): `optics_ui_textedit_opts.rest_at_end`** (Rust `TextEditOpts::rest_at_end`, `TextEditBuilder::rest_at_end`). An unfocused single-line field whose value is wider than the field rests scrolled to its end, so a path field shows its leaf. Off by default: unfocused fields still rest at the origin.
- **`liboptics_ui` (ABI): `optics_ui_widget_content.edit_inset`** (`optics_gfx_point`) carries the text-edit viewport's symmetric inset for custom skins. Text-edit payload geometry is now scroll-offset node-local, and `edit_text_x` is used as given (a non-positive value no longer falls back to the padding). The default skin's command stream gains a `CLIP_PUSH`/`CLIP_POP` pair.

## [0.0.93] - 2026-11-29

### Added — Published custom-effect seam (ADR-0182)

- **`liboptics_gfx`: the bindless descriptor contract is public ABI.** `<optics/gfx/vulkan.h>` publishes the four shader-visible bindings as `optics_gfx_bindless_binding` (`SAMPLED_IMAGE = 0`, `STORAGE_IMAGE = 1`, `SAMPLER = 2`, `STORAGE_BUFFER = 3`, `COUNT = 4`, plus `NONE`), the packing constants `OPTICS_GFX_BINDLESS_BINDING_SHIFT` / `OPTICS_GFX_BINDLESS_SLOT_MASK` / `OPTICS_GFX_BINDLESS_SLOT_LIMIT`, and the host half of the packing rule: `optics_gfx_bindless_handle_pack`, `optics_gfx_bindless_handle_binding`, `optics_gfx_bindless_handle_slot`. Previously all of it lived in `libs/gfx/src/core/internal.h`, so a caller writing a custom effect could only learn the contract by reading gfx's source and copying a shipped shader. Values are ABI: append only, never renumber.
- **`liboptics_gfx`: `<optics/gfx/shaders/optics_gfx_bindless.slang>` is installed.** The shader half of the contract — the four array declarations, the slot mask, and `optics_gfx_bindless_sample` / `_fetch` / `_store` / `_slot` / `_binding`. Include it instead of restating binding numbers. `OPTICS_GFX_BINDLESS_STORAGE_RGBA16F` selects the `rgba16f` storage variant (ADR-0069). Every in-tree shader now consumes it; the tree no longer contains a second copy of the contract to drift.
- **`liboptics_gfx`: `optics_gfx_bindless_register_storage_buffer`** with `optics_gfx_bindless_storage_buffer_desc` (`type`/`next`, `buffer`, `offset`, `range`) makes binding 3 reachable. The heap reserved 4096 storage-buffer slots that no public call could fill. The window is validated: an `offset` past the buffer, a `range` outside it, or `range == 0` (not "the whole buffer" — `VK_WHOLE_SIZE` is) returns `OPTICS_GFX_ERROR_OUT_OF_RANGE`.
- **`liboptics_gfx`: `OPTICS_GFX_PUSH_CONSTANT_BYTES`** (`<optics/gfx/core.h>`, 160) publishes the push-constant budget `optics_gfx_device_create` already enforces, so a shader may size itself to it without querying. `OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES` is now an alias of it, pinned by a `static_assert`.
- **`examples/getting_started/custom_effect.c`** — the seam as a runnable program: capture → blur → a caller-owned compute effect registered with `optics_gfx_frame_register_pass` and required with `optics_gfx_frame_require_pass` → composite → PPM. Headless, public headers only.
- **`docs/how-to/write-a-custom-effect.md`** — the whole path: the contract tables, the push-constant budget, joining the frame plan, the common shapes, and a troubleshooting table keyed to the error codes the API actually returns.
- **`tests/gfx/integration/test_bindless_contract.c`** dispatches the installed `optics_gfx_bindless.slang` against the published host accessors in one submission, so neither half can drift. It covers the packing rule against literals, the push budget, bindings 0/1/2 through pixels, binding 3 through a real table read, and every window-validation refusal.

### Added — Coverage the tree was missing

- **`tests/gfx/integration/test_blur_filter_current.c`.** `optics_gfx_blur_filter_current` had no caller anywhere in the tree: its three documented error branches and its "the query registers no second pass" property were unverified. The test pins all of them, plus GPU readback proving the borrowed handle carries the blurred pixels.
- **`tests/ui/test_shadow_render.c`.** ADR-0180's analytic shadow had only command-stream assertions (`test_compositional_cmds` checks `OPTICS_UI_DRAW_SHADOW` and the damage extent), so no test in the tree proved it reached a pixel. This one measures the halo on the CPU backend: bounded by offset + blur + spread, absent above the card when the offset clears the blur, silent for `blur == 0` and for zero alpha, and wider for a larger `blur`.
- **`library_purity_selftest`** joins the `lint` suite: `tools/check_library_purity.py --self-test` pins every branded-material spelling the boundary claims to reject (ADR-0183).

### Fixed — Presenter surface continuity and theme-background damage (ADR-0184)

- **`liboptics_window`:** Added presenter-side surface continuity tracking (`optics_window_present_state`) across Wayland, Win32, and Cocoa. Regional damage is applied only when the frame sequence is contiguous with the last presented packet, the surface was not resized or lost, and `clear_color` is unchanged; otherwise the pass upgrades to full-extent repaint. Single-rect damage covering the full extent now folds to `full`. Wayland color-scheme and accessibility-preference callbacks now wake a quiesced event loop.
- **`liboptics_ui`:** `optics_ui_scene_snapshot` now records `bg_color` and updates `presented_bg` on activation so theme background changes trigger full-frame damage even where no widget draws; mid-frame `optics_ui_set_theme` mutations are tracked for repaint.

### Fixed — C++23 strict warning compatibility in `<optics/ui.h>`

- **`liboptics_ui`:** `OPTICS_UI_STYLE_INIT` now expands to `{}` instead of `{.fields = 0}`, eliminating `-Wmissing-field-initializers` under C++23 `-Wall -Wextra -Werror`. Added the `optics_cpp23` Meson integration test (`tests/optics/test_optics_cpp23.cpp`) to enforce strict C++23 umbrella header compilation continuously.

### Fixed — `optics_gfx_blur_filter_current` reported a bare state error

- **`liboptics_gfx`:** `optics_gfx_blur_filter_current` returned `OPTICS_GFX_ERROR_INVALID_STATE` for a slot with no output without recording a diagnostic, so `optics_gfx_get_last_error` described an unrelated earlier failure. It now records its own message.

### Fixed — Documentation that asserted retired capabilities

- **Prose that stated a retired capability is corrected (ADR-0183).** Four documents described state a later ADR had replaced: ADR-0171 listed `headless_svg`, `material_gallery` and `scene_studio` as current, counted "8 high-signal binaries (5 starters + 3 flagship showcases)", and named the retired `tools/check_naming.py` as its enforcement; `examples/showcase/README.md` described the showcase in the singular; `docs/tutorials/01-getting-started.md` still asked the reader to confirm a `-Dsvg` option that ADR-0174 removed; `docs/dev/setup.md` documented a `motion` feature option and a `-Dtext=false -Dmotion=false` build that ADR-0177 removed (and omitted `observe_attribution`/`tracy`). ADR-0171's inventory is annotated in place — each removed entry marked with the ADR that removed it — while its taxonomy decision is untouched. The live inventory and option set live in `meson.build`/`meson_options.txt` and one guide, not in a second list that can drift.
- **Twenty-one ADRs move to `superseded` with `superseded_by: ADR-0174`** (0046, 0048, 0050, 0063, 0065, 0076, 0079, 0080, 0096, 0100, 0101, 0102, 0111, 0134, 0137, 0139, 0140, 0141, 0142, 0150, 0161), and `docs/adr/index.md` is regenerated to match (ADR-0183). They still said "Accepted" after ADR-0174 retired the libraries they describe, so a reader starting from ADR-0046 or ADR-0100 concluded liquid glass was a current feature. Bodies are unchanged: the lifecycle is a frontmatter transition and the historical reasoning stays as negative knowledge.
- **`<optics/gfx/effect.h>` states the operator/look boundary.** The header comment no longer references the removed material library or ADR-0063, no longer claims a `tone-map` operator that does not exist, and now documents the push-constant budget and the published seam a caller's own look uses.
- **`docs/dev/manual-testing.md` is replaced by [Build and Run from Source](docs/how-to/build-and-run.md).** The retired guide could not be executed: two of the four programs it told the reader to run (`compute_pass`, `headless_canvas`) do not exist, and `VK_LAYER_KHR_VALIDATION=1` — its recommended way to turn on validation layers — is not read by anything in the tree. Validation is `optics_gfx_device_desc.validation` (`OPTICS_GFX_VALIDATION_AUTO` resolves from `NDEBUG`), and the layer is enabled only when the loader enumerates it. The replacement is derived from the tree: it lists what the build actually produces and which of those need a live session, the startup handshake each windowed host prints, the headless program's expected `stdout` line, how to confirm `validation=on` from that handshake, the environment variables the code actually reads, and the pre-release smoke sequence with a `debugoptimized` pass so the debug-utils messenger is genuinely exercised.

### Changed — The purity gate can now detect what it forbids (ADR-0183)

- **`tools/check_library_purity.py`.** `MATERIAL_RE` is case-insensitive and matches identifier fragments and enum families instead of whole words, because `\b`-anchored names missed every shape a reintroduction actually takes — `optics_gfx_effect_liquid_glass`, `liquid_glass_apply`, `OPTICS_GFX_EFFECT_LIQUID_GLASS`. Ten of the twenty-two spellings the gate now claims to reject were invisible before, measured by running the old pattern against them.
- **Shader sources are in scope.** The boundary scan covered `libs/gfx` with `glob("**/*.[ch]")` — 73 files and zero of its 20 `.slang` files. Copying a surface material's compute shader back into the tree left the gate green. `.slang`/`.glsl`/`.comp`/`.frag`/`.vert` are now scanned.
- **`library_purity` no longer passes while the boundary is open.** The self-test data table (`MUST_MATCH`, `MUST_NOT_MATCH`, and two prose cases) makes the gate fail when it stops detecting, and keeps it a boundary rather than a keyword ban.

## [0.0.92] - 2026-11-29

### Changed — Per-edge container padding (ADR-0180, breaking)

- **`liboptics_ui`: `optics_ui_layout_opts.pad` and `optics_ui_grid_opts.pad` (`float`) are replaced by `padding` (`optics_ui_insets`: `top`, `right`, `bottom`, `left`).** Build with `optics_ui_insets_all(v)`, `optics_ui_insets_xy(h, v)` or `optics_ui_insets_trbl(t, r, b, l)`. The field is renamed so stale code fails to compile: C brace elision would otherwise accept `.pad = 8.0f` and silently mean top-only padding. Migration: `.pad = 8.0f` → `.padding = optics_ui_insets_all(8.0f)`. This applies to `optics_ui_place_opts.layout` as well.
- **Rust (`optics-ui`):** `LayoutOpts::pad` → `LayoutOpts::padding`; `.pad()` / `.pad_xy()` → `.padding()` / `.padding_xy()` on flex, stack and grid builders. `VStack::padding` / `HStack::padding` now accept `impl Into<Insets>`. The duplicate `Theme::with_pad`, `Theme::pad` and `Style::with_pad` aliases are removed; use `with_padding` / `padding`.
- **Rust (`optics-ui`):** `skin_text` takes a `&SkinTextOpts` descriptor instead of positional arguments, so custom skins can forward the overflow policy (`TextOverflow::from_raw`).

### Added — Compositional UI (ADR-0180, ADR-0181)

- **`liboptics_ui`: selective container borders.** `border_edges` (`optics_ui_edge` bitmask; 0 = all) on layout, grid and place layouts.
- **`liboptics_ui`: analytic drop shadows.** `optics_ui_shadow` (`offset_x`, `offset_y`, `blur`, `spread`, `color`) on layout, grid and place layouts. It paints under the background with no offscreen pass and the same output on GPU and CPU, and damage tracking covers the whole halo. Built-in popup menus now use a subtle elevation shadow.
- **`liboptics_ui`: single-line ellipsis.** `OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS` on `optics_ui_label_opts.overflow` and `optics_ui_selectable_opts.overflow`, forwarded to skins through `optics_ui_widget_content.overflow` and accepted by `optics_ui_skin_text_opts.overflow` / `fit_inset`. Runs are fitted **after layout** against the solved box, so text a flex parent shrinks is truncated in the same frame and restored in the same frame when the box grows back. It needs only the frame arena and works with zero steady-state allocations.
- **`liboptics_ui`: `optics_ui_viewport`** embeds an immutable `optics_gfx_display_list` in the retained scene graph. The viewport takes part in layout, focus and cursor hints, clips its content to its rect, and repaints only when its `revision` changes (0 = identify the content by list identity). Rust: `Frame::viewport(...)` plus the fluent `Frame::text`, `action`, `icon_action`, `item`, `field` and `scroll_area` builders.
- **`liboptics_ui`: `optics_ui_has_open_overlay`** reports whether a menu, dropdown or modal is open (Rust: `Frame::has_open_overlay`).

### Added — Host surfaces (ADR-0178)

- **`liboptics_window`: `optics_window_schedule_wake_ms(delay_ms)`** arms a one-shot wake of a quiesced event loop on Wayland, Win32 and Cocoa. The earliest request wins, and a 0 ms request is raised to 1 ms so the loop never polls without blocking. Rust: `optics_window::schedule_wake_ms`.
- **`liboptics_ui`: `optics_ui_set_text_context`** lets an app-owned editing surface feed the platform IME (Wayland `text-input-v3`) its surrounding text and cursor without a built-in text widget. The slice is copied into the frame arena. Rust: `Frame::set_text_context`.
- **`liboptics_window` (Wayland): native fractional scaling.** When `wp_fractional_scale_v1` and `wp_viewporter` are both present, the swapchain renders at exact device resolution (1.25×, 1.5×, …) and is mapped onto the logical surface. Otherwise the backend falls back to the nearest integer buffer scale.
- **Rust:** safe `Encoder::fill_rect` / `stroke_rect` / `fill_rrect` / `stroke_rrect`, `Text::record` / `record_outlined`, `optics_ui::Input` read accessors, and `optics_app::Application::builder` (ADR-0179, ADR-0181).

### Changed

- **`liboptics_ui`: host images and display lists are retained by ui for the frame.** `optics_ui_image`, `optics_ui_button` (`.image`) and `optics_ui_viewport` take their own reference until the next `optics_ui_begin` (or `optics_ui_release`), covering `optics_ui_end` and snapshot compilation. Callers may release theirs as soon as the call returns. Previously an image had to outlive snapshot publication, and a display list dropped early was read after free. The references are tracked in an arena-backed ledger, so the zero-allocation steady state is unchanged.
- **`liboptics_text`: five weight tiers (ADR-0179).** Style slots now resolve Light (300), Regular (400), Medium (500), SemiBold (600) and Bold (700) faces per family and italic. Weight 500 no longer renders as Regular and 600 no longer renders as Bold.
- **`liboptics_window`: frames carrying opaque host canvas content (`record` / `prepare`) always present the full extent** on every backend. ui's damage set cannot describe the host's pixels.

### Fixed

- **`liboptics_text`: glyphs no longer corrupt when the atlas opens a new page.** The outgoing page is flushed before the shared staging buffer is reused, and each glyph's 1 px gutter is cleared and uploaded, so reclaimed cells never bleed (ADR-0179).
- **`liboptics_window` (Wayland): serialized surface commits.** `wl_surface` mutations are serialized between the UI and presenter threads, and buffer, damage and frame callback land in one commit. A failed present cancels only the frame callback it stranded, never one a later frame already delivered, so pacing cannot stall either way (ADR-0178).
- **`liboptics_window` (Wayland): moving a window between outputs no longer risks a protocol disconnect, and no longer shows a stretched frame.** The buffer scale, viewport destination and opaque region used to be committed as soon as the scale or size changed, applying to the old buffer still attached. An odd-sized window moved onto a 2× output committed an illegal buffer (fatal `wl_surface` `invalid_size`), and fractional scaling showed the old buffer stretched for a frame. Surface geometry is now committed only together with the buffer rendered for it, reconciled against the swapchain extent actually acquired (ADR-0178).
- **`liboptics_window` (Wayland): the IME cursor rectangle is sent only when it changes**, rather than every frame.

## [0.0.91] - 2026-11-27

### Changed — Retire Rust `optics` facade crate (ADR-0176, breaking)

- **`crates/optics` is removed.** Consumers depend directly on the orthogonal `optics-*` crate matching the layer they need (`optics-app`, `optics-window`, `optics-ui`, `optics-text`, `optics-gfx`), enforced mechanically by `tools/check_versions.py`.
- **Upper wrapper crates re-export their public dependencies:** `optics-app` exposes `optics_app::{gfx, ui, window}` (and narrows its root `optics_ui` re-exports to the signature types `CursorHint`, `Frame`, `Input`, `Ui`, removing arbitrary cherry-picked symbols); `optics-ui` and `optics-text` expose `::gfx`.

### Changed — Absorb `motion` into `ui` (ADR-0177, breaking)

Optics is now five libraries in a single connected one-way DAG: `gfx`, `text`, `window`, `ui`, `app`. No compatibility shims are kept.

- **`libs/motion` is removed**, along with `-Dmotion`, `OPTICS_HAVE_MOTION`, `optics-motion.pc`, `<optics/motion.h>`, `optics_motion_*`, and the `no-motion` CI matrix leg.
- **`liboptics_ui`: header-only motion vocabulary at `<optics/ui/motion.h>`.** Included automatically by `<optics/ui.h>` and also standalone-includable with only `libm`. Exposes `OPTICS_UI_MOTION_DT_MAX`, `optics_ui_motion_dt_clamp`, `optics_ui_spring*` (closed-form analytic oscillator, presets, `advance_substep`), `optics_ui_motion_approach`, `optics_ui_motion_decay`, `optics_ui_ease_*`, `optics_ui_smoothstep`, and `optics_ui_hysteresis*`. The retired `prism` backdrop-lag `smoother` and redundant `optics_motion_version*` accessors are removed.
- **`liboptics_ui`: built-in widget transitions now dogfood `<optics/ui/motion.h>`.** `optics_ui__approach` delegates to `optics_ui_motion_approach` (`1 - exp(-rate * dt)`) with terminal snap (`OPTICS_UI_ARRIVE_EPS`), making built-in hover/active eases genuinely frame-rate independent.
- **Rust:** `crates/optics-motion` is removed; pure Safe Rust motion primitives now live at `optics_ui::motion`.

### Fixed

- **`liboptics_gfx`: `meson install` now installs `<optics/gfx/observe_sites.h>`.** `<optics/gfx/observe.h>` unconditionally included `<optics/gfx/observe_sites.h>`, which was omitted from `libs/gfx/meson.build`'s `install_headers(...)`, breaking compilation of any external C/C++ consumer against an installed prefix. `tools/check_library_purity.py` now mechanically requires every public header/shader under `include/` and `libs/*/include/` to appear in `install_headers(...)`, and CI verifies `meson install --destdir=...` with `pkg-config --validate` plus C23/C++23 consumer builds.
- **Public headers: strict ISO C++23 compatibility across all 35 headers.** Added missing `extern "C"` linkage guards to `<optics/gfx/observe_sites.h>`, eliminated C99 compound literals, address-of-temporary, and nested/out-of-order designators from `<optics/gfx/canvas_helpers.h>`, `<optics/gfx/math.h>`, `<optics/ui.h>`, and `<optics/ui/motion.h>`, and gave `optics_window_event`'s union payload structs canonical named types in `<optics/window/event.h>`. Enforced mechanically by `tools/check_library_purity.py` and the CI C++23 consumer gate.

## [0.0.90] - 2026-11-27

### Fixed
- **`liboptics_ui`: growing the per-context icon registry no longer leaves uninitialised slots.** `optics_ui_icon_register` copied the old slots into the grown table but left the new tail as raw allocator memory. On a headless context (`device = NULL`, libc `malloc`), a later registration could skip a slot that read as occupied, and `optics_ui_release` freed that slot's garbage `cmds`/`runs` pointers (`free(): invalid pointer`, or a crash in a process that creates many contexts). The grown tail is now zeroed. Device-backed contexts were not affected, because `optics_gfx_device_alloc` zeroes. Introduced with the per-context registry in `0.0.88` (ADR-0174).

## [0.0.89] - 2026-11-27

### Changed — Per-corner analytic squircle SDF, unified RRect geometry, and API cleanup (ADR-0175, breaking)

- **`liboptics_gfx`: first-class per-corner radii (`optics_gfx_corner_radii`).** `<optics/gfx/math.h>` adds `optics_gfx_corner_radii { tl, tr, br, bl }` (clockwise CSS/Skia order), `optics_gfx_corner_radii_uniform`, `optics_gfx_corner_radii_all`, and `optics_gfx_corner_radii_normalize` (with overflow protection for large pill sentinels and NaN/Inf clamping).
- **`liboptics_gfx`: unified `OPTICS_GFX_GEOM_RRECT` and single path/SDF families.** `OPTICS_GFX_GEOM_SQUIRCLE` is removed; `OPTICS_GFX_GEOM_RRECT` carries `{ rect, radii, curvature }` inside one 64-byte cache line. `optics_gfx_brush_image_data` replaces `clip_radius` with `clip_radii` + `clip_curvature` (validated in `canvas_valid_brush`). Display list wire format bumps `DL_VERSION` from `1` to `2` (ADR-0157). Exported path builders converge to `optics_gfx_path_add_rrect`; exported SDF primitives converge to `optics_gfx_sdf_rrect`, `optics_gfx_sdf_rrect_gradient`, and `optics_gfx_sdf_rrect_sample` across C and `optics_gfx_sdf.slang`.
- **`liboptics_ui`: single-representation corner radii.** `float radius` is replaced by `optics_gfx_corner_radii corner_radii` + `float corner_curvature` on `optics_ui_layout_opts`, `optics_ui_grid_opts`, `optics_ui_skin_rect_opts`, `optics_ui_skin_border_opts`, and internal draw commands. `drawlist.c` hashes finite floats via canonical bit patterns (`hash_f32`), eliminating `float` → `uint32_t` cast overflow UB.
- **Rust bindings (`optics-gfx`, `optics-ui`):** `optics-gfx-sys` now binds `<optics/gfx/sdf.h>` and `<optics/gfx/curve.h>`. `optics_gfx::CornerRadii` is the single workspace type (re-exported by `optics-ui`). `Path::add_rrect`, `CanvasCommands::{fill_rrect, stroke_rrect, draw_image_with}` (`ImageDrawOpts`), and `optics_ui::Frame` (`LabelOpts`, `SliderOpts`, `TextEditOpts`, `button_with_variant`, unified `icon`/`icon_button`) eliminate combinatorial variant methods, `_ex` suffixes, and redundant builder aliases.

## [0.0.88] - 2026-11-27

### Removed — Pure graphics & UI core (ADR-0174, breaking)

Optics is now six libraries: `gfx`, `text`, `motion`, `window`, `ui`, `app`. No compatibility shims are kept.

- **`liboptics_svg`, `liboptics_scene`, `liboptics_material` are removed**, along with their Meson options (`-Dsvg`, `-Dscene`, `-Dmaterial`), the `<optics/svg.h>`, `<optics/scene.h>` and `<optics/material.h>` headers, their tests, and the `material_gallery` and `scene_studio` showcases. Decode SVG, PNG, JPEG, glTF and similar formats with an external library and submit `optics_gfx_path`, `optics_gfx_image` or `optics_ui_icon_desc`.
- **`liboptics_gfx`: the 3D scene core is removed.** `<optics/gfx/scene.h>` (camera, mesh, material, skinning and scene-vector draws) and its shaders are gone. Render custom content through `optics_gfx_graphics_pipeline` inside a frame pass. The retired type tags (7, 8, 20–22, 47) stay reserved and are never reused. The observation ledger no longer has the `scene` or per-material `filter_*` kinds.
- **`liboptics_ui`: branded materials are removed.** `<optics/ui/material.h>` and the material fields of `optics_ui_theme` and `optics_ui_style` are gone.
- **`liboptics_ui`: the bundled icon pack is removed.** The 288 built-in icons and the process-global runtime registry are replaced by a per-context registry: `optics_ui_icon_register(ui, desc)`, `optics_ui_icon_unregister(ui, id)` and `optics_ui_icon_info(ui, id)`, with generational ids. `OPTICS_UI_ICON_NONE` is now `0`, so a zero-initialized `{}` means "no icon". Only `OPTICS_UI_ICON_CHEVRON_{UP,DOWN,LEFT,RIGHT}` stay built in. `optics_ui_icon_register_svg` is removed. Register your own vector commands instead.
- **Rust:** the `optics-svg`, `optics-scene`, `optics-material` crates and their `-sys` crates are removed. The `optics` facade drops its `svg`, `scene`, `scene-codecs` and `material` features, and `ui` no longer implies `svg`. `optics-gfx` drops its scene types and keeps samplers in a dedicated `sampler` module (`Sampler`, `SamplerDesc`, `Filter`, `AddressMode`). `optics_ui::register_svg_icon` is replaced by `Ui::register_icon` and `Ui::unregister_icon`.

### Changed
- **`tools/check_library_purity.py` enforces the boundary.** It now also rejects the retired library directories, external format parsers and branded OS material names in `libs/`.

## [0.0.87] - 2026-11-25

### Changed
- **`optics-scene`: built-in image codecs are opt-in (breaking).** `optics-scene` no longer links system `libpng`/`libturbojpeg` by default. `Scene::from_glb_with_materials_and_decoder(device, bytes, target, decode_image)` loads a GLB's base-colour textures through a caller-supplied `FnMut(&str, &[u8]) -> Result<DecodedImage, String>` decoder on every platform, with no codec link dependency. The previous `Scene::from_glb_with_materials`, backed by the system decoders, now requires the new `system-image-codecs` feature (`optics`: `scene-codecs`). Callers that relied on the default link either enable the feature or pass their own decoder.

### Fixed
- **`liboptics_gfx`: effects that sample a multi-pass capture are ordered against its last writer.** `optics_gfx_plan_register` bound a deferred effect's input to the *first* pass that wrote it, so blurring an image written by two Canvas passes made the frame's next pass fail with `OPTICS_GFX_ERROR_INVALID_STATE`. It now binds to the last writer, as Canvas sampling already did (ADR-0147, amended 2026-11-25).
- **`liboptics_gfx`: an ordered write-after-read is accepted.** The RenderPlan validator required every reader to reach every writer of an image, including writers after it. A Canvas pass reusing a scratch image that an earlier effect read (one shadow mask for several windows in a frame) was rejected. A reader and a writer now need a dependency path in either direction, and a Canvas pass depends on its destination's last writer and on every reader since.
- **`liboptics_gfx`: deferral never changes what an effect reads.** A Canvas pass that overwrites an image now first runs every unexecuted effect that reads it. An effect materialized after the overwrite therefore still sees the contents it was registered against.
- **`liboptics_gfx`: RenderPlan rejections carry a diagnostic.** `optics_gfx_get_last_error` names the failed rule and the two nodes for every plan gate (Canvas begin and end, upload, frame output), where it used to report nothing.
- **`liboptics_ui`: store shrink no longer hangs the UI thread.** The shrink-size loop in `optics_ui__store_reap` halved while the table was already too small, so a population in (cap/16, cap/8] after a spike (e.g. 100 live nodes at cap 1024) was rehashed into 64 slots and `store_grow` spun forever probing a full table. The loop now keeps the new table at ≤ 1/4 load, `store_grow` refuses any capacity at or over the 3/4 load limit, and `test_store_spike` holds survivors through the 300-frame shrink dwell.

### Added
- **`liboptics_ui`: store self-validation.** `optics_ui__store_validate` checks the retained store's structural invariants (power-of-two capacity, load < 3/4, probe reachability, unique ids, live-list integrity); debug builds run it after every frame that changed the table and abort with the broken invariant. See ADR-0027 (amended 2026-11-25).
- **Model-based store verification.** `test_store_model` (deterministic scenarios plus seeded random walks) and the `fuzz_ui_store_model` libFuzzer harness check `store.c` against a reference model every frame; the harness joins the `ci-fuzz` matrix with a seed corpus that includes the shrink-freeze regression.

## [0.0.86] - 2026-11-24

### Changed — Tooling simplification

- **Retired over-engineered tree guardrails and meta-selftests.** Removed
  `check_leaks.py` (and `leak-lanes.toml`/`leak-exempt.toml`),
  `check_naming.py`, `check_test_layers.py`, `check_api.py`, `check_c23.py`,
  `check_doc_links.py`, `check_adr.py`, and the four `tests/optics/*_guardrail.py`
  selftest scripts. The `lint` suite now keeps four essential tree-level checks:
  `wayland_listeners`, `version_lockstep_tree`, `library_purity`, and
  `symbol_reference`.

### Added — Expanded unit, integration, and E2E test coverage

- **Unit suites (`window`, `text`, `scene`, `material`, `app`).** Added
  `test_platform_wakeup` (cross-thread FIFO + concurrent stress),
  `test_frame_pipeline_seam` (headless dual-thread simulation of `event` +
  `display_pacer` + `frame_mailbox` + `platform_wakeup`),
  `test_text_layout_contracts` (stats, malformed UTF-8, scratch growth, and
  `optics_text_record` CPU replay), `test_scene_contracts` (version, multi-primitive
  interleaved/indexed/skinned GLB parsing, and null guards),
  `test_material_contracts` (version and null guards across all five material
  filters), and expanded `test_host_binding` (scale, async paste, drop, quiesce,
  and CPU canvas snapshot submit).
- **GPU integration suites (`text`, `scene`, `ui`).** Added
  `test_text_render_pipeline` (Vulkan atlas upload/flush, cache hit/miss stats,
  outline rendering, CJK autospace, and BiDi selection),
  `test_scene_render_pipeline` (`parse_glb` → `data_build` → `optics_scene_draw`
  readback, material table vs override, STEP/CUBICSPLINE animation, `reset_pose`,
  and GPU skinning), and `test_ui_gpu_render` (GPU vs CPU UI snapshot parity and
  interaction damage updates).
- **Public-API E2E suites.** Strengthened `e2e_interaction_session` with
  per-widget bounding-box pixel diff assertions, added `e2e_motion_session`
  (spring + hysteresis + UI multi-frame animation and reduced-motion byte-exact
  snap), and added `e2e_gpu_stack` (six-library public-API Vulkan composition:
  backdrop, blur, Frosted & Liquid Glass, animated spring, SVG icon, and UI HUD).

### Fixed — Rust build link-mode environment switches

- **`OPTICS_STATIC` / `OPTICS_DYNAMIC` respect falsy values.** `optics-build`
  now treats unset, empty, `"0"`, and ASCII case-insensitive `"false"` as
  disabled so shell invocations can override a worktree `.cargo/config.toml`
  `[env]` entry.

## [0.0.85] - 2026-11-24

### Fixed — Canvas image handles and deferred passes across DisplayList replay

- **Immutable image snapshots share a canonical RenderPlan handle.**
  `optics_gfx_image_plan_handle` resolves a snapshot to the original
  `optics_gfx_image *` until a copy-on-write split gives it a new pixel
  version. Plan producer/consumer edges, upload destinations, dependency
  scans, and `optics_gfx_plan_require_image` now agree whether an image is
  referenced directly or through the snapshot a `DisplayList` captured, so a
  list recorded before `optics_gfx_canvas_begin` no longer misses the pass
  that `canvas_begin` flushed.
- **Deferred-pass pending state follows shared image versions.** The ADR-0147
  `deferred_pending` flag is mirrored in the shared image block, so clearing
  it when a flushed pass executes is visible to every snapshot still sharing
  that version. Effect helpers read it through
  `optics_gfx_image_is_deferred_pending`.
- **`vk_image` lifetime observation covers the shared image owner.** The
  acquire is recorded where the `VkImage` is created and the release only when
  the final shared reference retires, instead of on every wrapper release.

### Changed — Documentation

- **Curated example taxonomy is documented.** Showcase and starter docs now
  describe `examples/getting_started/` versus `examples/showcase/` per
  [ADR-0171](docs/adr/0171-curated-examples-taxonomy-and-showcase-design-system.md).
- **Stale setup and smoke-test steps removed.** GLFW and `headless_demo`
  references are gone, pkg-config names are `optics-*`, and the manual
  verification checklist matches the current showcase applications.

## [0.0.84] - 2026-11-24

### Fixed — Rust `-sys` bindgen type ownership, dependency prefixes, and static CI gate

- **Unified `optics_gfx_*` FFI type re-exports across `-sys` crates.**
  `optics-ui-sys` and `optics-svg-sys` now blocklist `optics_gfx_result` and
  re-export it from `optics-gfx-sys`; `optics-scene-sys` and `optics-text-sys`
  blocklist all `optics_gfx_*` types, functions, and constants and re-export the
  used symbols from `optics-gfx-sys`.
- **Complete upstream build-dir and include-path discovery for `ui` and `app`.**
  `optics-ui-sys` and `optics-app-sys` now list `OPTICS_TEXT` and `OPTICS_SVG`
  in `dep_env_prefixes` and `text` / `svg` in `include_libs`.
- **Consistent `rpath` relay and CI static-link verification.**
  `optics-material` relays `DEP_OPTICS_GFX_RS_RPATHS` consistently with sibling
  wrapper crates, and `.github/workflows/ci.yml` now executes
  `OPTICS_STATIC=1 cargo test --workspace --locked` alongside the default
  shared-preferred test pass.

## [0.0.83] - 2026-11-23

### Breaking — Rust crates link the shared Optics libraries by default

- **The default link mode is now shared-preferred.** With no feature and no
  environment variable, the `optics-*-sys` crates link `liboptics_*.so` when it
  exists and use the archives only on a static-only tree. Previously they
  embedded the archives whenever they existed. This follows the usual `-sys`
  crate convention. A binary that relied on the old default now needs
  `liboptics_*.so` at runtime: enable `static` (or set `OPTICS_STATIC=1`) to
  keep a self-contained binary, or see
  [Make the shared libraries loadable](docs/how-to/use-optics-from-rust.md#5-make-the-shared-libraries-loadable).
- **New `static` Cargo feature, forcing a static link.** Every `-sys` crate,
  wrapper crate, and the `optics` facade has it, forwarded down the graph
  (`optics = { ..., features = ["static"] }`). It fails when an archive or a
  private dependency is missing instead of degrading to a shared link. There is
  deliberately no `dynamic` feature: Cargo features are additive and unified
  across the graph, so mutually exclusive features would let two unrelated
  dependents break each other's build.
- **`OPTICS_STATIC` / `OPTICS_DYNAMIC` remain the top-priority overrides** and
  can force either mode over the `static` feature, so a packager can still ship
  shared binaries of a crate that enables `static`.

### Fixed — Optics link-mode selection (`optics-build`)

- **Static-only build trees now link.** `probe_and_emit_link` only probed with
  `pkg-config --static` when a `liboptics_*.so` also existed next to the
  archive (`use_static && has_shared`). A tree built with
  `-Ddefault_library=static` therefore dropped every `Requires.private`
  dependency and failed with undefined symbols (`FcPatternBuild`,
  `wl_touch_interface`, `sd_bus_call_method_async`, `FT_Done_Face`, ...).
  The `--static` probe now depends on the chosen link mode alone, and a probe
  failure is reported instead of silently falling back to the partial
  `pkg-config --libs` directive set.
- **`OPTICS_STATIC` no longer loses to `OPTICS_DYNAMIC` by accident.** Both
  switches were read independently, so setting both forced the shared branch
  and then tripped the static assertion with the misleading
  "no static archive ... was found" message. A contradictory request is now a
  hard error naming both variables.
- **`PKG_CONFIG_ALL_STATIC` / `PKG_CONFIG_ALL_DYNAMIC` are honoured.**
  The `pkg-config` crate infers the mode from those variables, and they were
  registered with `cargo:rerun-if-env-changed`, but `optics-build` never read
  them: a caller could set `PKG_CONFIG_ALL_STATIC=1` and still receive a
  shared link. They are now aliases of `OPTICS_STATIC` / `OPTICS_DYNAMIC`,
  with the Optics-specific spellings taking precedence.
- **`OPTICS_DYNAMIC=1` no longer degrades into an embedded link.** `-l<stem>`
  with no shared object present silently resolves to the archive, so asking for
  the shared mode on an archive-only tree produced a static link while the
  wrapper crates published rpaths — and then failed with undefined symbols,
  because the archive's private dependencies were never emitted. The dynamic
  branch now verifies that `liboptics_*.so` exists and fails with the
  remediation.
- The remediation text no longer recommends `-Ddefault_library=static`. It
  points at `-Ddefault_library=both` (the upstream default, which builds the
  archives *and* the shared objects) and names the switch to change.
- `LinkMode` is a typed enum (`DynamicPreferred` / `Static` / `Dynamic`), and
  the decision is a pure `resolve_linkage` function. Its unit tests cover the
  three-way choice, the static-only fallback, upstream adoption, the
  environment-over-feature precedence, and contradictory switches without
  mutating the process environment.
- **One link mode per build.** Each `-sys` crate resolved its link mode on
  its own, so a mixed install could embed `liboptics_gfx.a` while
  `liboptics_ui.so` loaded `liboptics_gfx.so`: two copies of gfx in one process.
  Each `-sys` crate now publishes `cargo:link_mode=static|dynamic`, dependents
  adopt the upstream choice, and a contradiction is a hard error.
- **A static link checks the whole closure up front.** Every Optics module in
  the `pkg-config --static` closure must have its archive; a missing one is
  reported with the module named, before any directive is emitted.
- **Windows: the import library is no longer taken for an archive.** Meson names
  Windows archives `liboptics_<mod>.a`. `optics_<mod>.lib` is the DLL import
  library, which the probe used to treat as a static archive on shared-only trees.
  Archives are now linked by exact name (`+verbatim`), and the forced-shared check
  looks for the import library instead of the DLL, which installed prefixes keep
  in `bin/`.

### Added — Rust consumer and link-mode documentation

- [docs/how-to/use-optics-from-rust.md](docs/how-to/use-optics-from-rust.md)
  walks an external Rust project through building the C libraries at the
  matching version, adding the Git dependency, pointing the build at an
  uninstalled tree or an installed prefix, and making the shared libraries
  loadable at runtime.
- [docs/how-to/choose-a-static-or-shared-link.md](docs/how-to/choose-a-static-or-shared-link.md)
  documents the link modes and their precedence, what the static branch emits,
  how to prepare each Meson tree, and how to triage the link failures that the
  helper now reports.

### Breaking — retired scaffolding (ADR-0173)

- **`<optics/gfx/vault/tess_earcut.h>` is removed**, with
  `optics_gfx_vault_earcut_triangulate` and `optics_gfx_vault_polygon_signed_area`.
  No library code used them.
- **A C23 compiler with `#embed` is required** (GCC >= 15, Clang >= 19).
  Configure now fails with a message instead of failing at the first shader
  file. The generated-header shader fallback (`tools/build/spv2h.py`) and the
  build-side MSVC branches are gone.
- **Runtime identity strings use the semantic names**: the Vulkan
  application/engine name is `optics`, ledger owners are `gfx/core`,
  `ui/core`, `text/core`, `window/wayland` and `material`, and profiler zones
  are prefixed `gfx.`, `ui.`, `text.`. The xdg-desktop-portal request token is
  `optics_<sec>_<nsec>`.
- **`OPTICS_GFX_INIT` takes one spelling**, the type suffix as written:
  `OPTICS_GFX_INIT(canvas_desc, ...)`. The upper-case form and the 17
  mixed-case alias typedefs behind it (`optics_gfx_CANVAS_DESC`, ...) are gone.
- **Rust names finish the rename**: `optics_ui::FluxDiagnostic` is
  `GfxDiagnostic`, and `optics_scene`'s error variant `Flux` is `Gfx`.
- The canvas backend interface loses `submit_cover_triangles`; strokes go
  through `submit_cover` like fills (internal, not installed).

### Fixed

- **Strokes at sharp corners.** At a vertex whose miter overflowed, the
  outgoing segment started from the incoming segment's offsets, so past a
  90-degree turn its body twisted and covered about half the band; and bevel,
  miter and round joins were placed on the inner side of the turn, hidden under
  the bodies. Both are fixed; `test_canvas_stroke_pieces` pins single coverage
  and the absence of holes for every join and cap.
- **Material clears no longer overrun the scratch image.** The layered backdrop
  cleared its capture-sized scratch image with the slab's extent; every clear
  is now bounded by its own target.
- **Mica's reuse barrier** named a read instead of the earlier write in its
  source access scope; all materials now share one barrier set.
- **Tooltip text** is no longer truncated at 127 bytes.
- **Pen cursor on Wayland.** A tablet tool in proximity now shows the same
  cursor shape as the pointer (cursor-shape-v1 `get_tablet_tool_v2`).

### Changed

- Strokes are emitted as convex coverage contours (one per segment body, join
  and cap) and rasterized through the same analytic route as fills.
- The material library embeds each shader once (it carried four copies of the
  storage-clear shader and two of the glass and stats shaders) and shares its
  pipeline, slab, clear and barrier code across all five filters.
- `cursor-shape-v1` comes from the system `wayland-protocols` (>= 1.32) instead
  of a vendored copy.
- Removed the unused tab draw opcodes from the UI display list.
- The developer probes in `tools/probes/` build with `-Dexamples=true`.
- `docs/reference/symbols.md` is generated from the headers
  (`tools/gen_symbols.py`); `tools/check_naming.py` also rejects legacy
  codenames, undefined `optics_*` names and non-existent paths in live files;
  `tools/check_adr.py` keeps ADR frontmatter and the index consistent.
- The leak-coverage guardrail (ADR-0130) is back as `tools/check_leaks.py`
  (lint suite `leak_coverage`) after commit `ffe1fde9` deleted it.
- Linux CI builds with clang-19, plus a GCC 15 job in a `fedora:42` container
  (ubuntu-24.04 ships no GCC with `#embed`); the duplicate clang release job is gone.

## [0.0.82] - 2026-11-20

### Breaking — Semantic Module Naming & Unified `optics_` Namespace (ADR-0169, ADR-0170)

- **C libraries, headers, symbols, and pkg-config**: Every library moved from codename directories to canonical semantic names under `libs/<mod>/` with unified `<optics/...>` headers, `optics_<mod>_` public C symbols, `liboptics_<mod>` library names, and `optics-<mod>.pc` pkg-config files:
  - `flux` → `gfx` (`liboptics_gfx`, `<optics/gfx.h>`, `optics_gfx_*`)
  - `glyph` → `text` (`liboptics_text`, `<optics/text.h>`, `optics_text_*`)
  - `reticle` → `svg` (`liboptics_svg`, `<optics/svg.h>`, `optics_svg_*`)
  - `vista` → `scene` (`liboptics_scene`, `<optics/scene.h>`, `optics_scene_*`)
  - `prism` → `material` (`liboptics_material`, `<optics/material.h>`, `optics_material_*`)
  - `transit` → `motion` (`<optics/motion.h>`, `optics_motion_*`)
  - `iris` → `window` (`liboptics_window`, `<optics/window.h>`, `optics_window_*`)
  - `lens` → `ui` (`liboptics_ui`, `<optics/ui.h>`, `optics_ui_*`)
  - `aperture` → `app` (`liboptics_app`, `<optics/app.h>`, `optics_app_*`)
- **Meson feature options & umbrella flags**: Feature options renamed to `-Dtext`, `-Dscene`, `-Dmaterial`, `-Dmotion`, `-Dsvg`. Umbrella `<optics/optics.h>` feature macros renamed to `OPTICS_HAVE_TEXT`, `OPTICS_HAVE_SCENE`, `OPTICS_HAVE_MATERIAL`, `OPTICS_HAVE_MOTION`, `OPTICS_HAVE_SVG`, `OPTICS_HAVE_UI`, `OPTICS_HAVE_APP`.
- **Rust workspace layout & crates**: Crates moved from `bindings/crates/` to repository-root `crates/` under `optics-<mod>` / `optics-<mod>-sys` names with shared `optics-build` script helper; `optics` facade features renamed to `gfx`, `text`, `svg`, `material`, `scene`, `motion`, `window`, `ui`, `app`.
- **Zero-stutter API & window/app boundary (ADR-0172)**: Eliminated redundant module stutter across public symbols and finalized the `window`/`ui`/`app` seam (`<optics/window/host.h>`).
- **Environment variables & runtime log prefixes**: Renamed legacy environment variables (`FLUX_GPU_PREFERENCE` → `OPTICS_GFX_GPU_PREFERENCE`, `FLUX_TEXT_FONT` → `OPTICS_TEXT_FONT`, `IRIS_A11Y_FORCE` → `OPTICS_WINDOW_A11Y_FORCE`, `FLUX_ALLOW_SOFTWARE_DEVICE` → `OPTICS_GFX_ALLOW_SOFTWARE_DEVICE`, `PRISM_GOLDEN_SRC`/`UPDATE` → `OPTICS_MATERIAL_GOLDEN_SRC`/`UPDATE`) and console log prefix (`[flux ...]` → `[optics_gfx ...]`).

### Changed

- **Examples & probes (ADR-0171)**: Reorganized examples into `examples/getting_started/` (`headless_canvas`, `headless_svg`, `compute_pass`, `canvas_window`, `hello_app`) and `examples/showcase/` (`widget_gallery`, `material_gallery`, `scene_studio`); moved developer pacing probes (`frame_skip_demo.c`, `paint_static_demo.c`) to `tools/probes/`.
- **Tooling**: Added `tools/check_naming.py` (`semantic_naming` lint gate + `naming_guardrail_selftest`) to enforce the ADR-0170 semantic naming contract.

### Fixed

- **Build**: Eliminated remaining `-Wsign-compare` and `-Wunused-variable` warnings in `tests/gfx/integration/test_graphics_pipeline.c` and `tests/ui/test_widgets.c` so the full tree builds cleanly under `-Dwerror=true`.

## [0.0.81] - 2026-11-18

### Breaking — Flux dma-buf image leases (ADR-0168)

- `flux_surface_export_dmabuf` and `flux_surface_export_dmabuf_explicit` now
  return a `flux_surface_dmabuf_lease`. The ring slot returns
  `FLUX_ERROR_BUSY` from `flux_surface_begin_frame` until
  `flux_surface_dmabuf_lease_release` is called; resize is refused while any
  lease is live. The Rust binding returns `ExportedDmabuf { dmabuf, lease }`.
- `flux_result` gains `FLUX_ERROR_BUSY`.
- `flux_surface_export_dmabuf_pooled` / `_pooled_explicit` provide the explicit
  persistent ScreenCast slot-table contract without a lease.

## [0.0.80] - 2026-11-16

### Breaking — library graph (ADR-0166)

- **iris** no longer depends on lens. `<iris/app.h>` and `<iris/event.h>` do not include `<lens/lens.h>`; iris has its own input and accessibility vocabulary (`IRIS_KEY_*`, `IRIS_MOD_*`, `IRIS_BUTTON_*`, `iris_role`, `iris_semantics`). `iris_app_opts` loses `build`; `iris_start_fn` / `iris_stop_fn` lose their `lens *` parameter; `iris_app_config` is gone. A UI layer plugs into the frame loop through the new `<iris/host.h>` (`iris_ui_host`), and `iris_app_opts.ui == nullptr` is a window with canvas content only. `iris_a11y_update` takes the UI host.
- **aperture** (new library): `aperture_app_run(&(aperture_app_opts){...})` runs a lens UI in an iris window and replaces the lens-flavoured `iris_app_run`. Rust: new `aperture-sys` / `aperture` crates own `Application`, `Config`, `RunError`; the `iris` crate keeps window, cursor, dialog and theme APIs and no longer depends on `lens`. The `optics` facade gains an `app` feature (default) and `platform` no longer implies `ui`.
- **flux** has no module switches: the `canvas`, `scene`, `compute` and `effect` Meson options and the `FLUX_HAVE_CANVAS/SCENE/COMPUTE/EFFECT` defines are removed. Every libflux ships every module.
- **examples**: lens demos moved from `examples/iris/` to `examples/aperture/`; `examples/iris/canvas_window` is a flux-only window.

### Breaking — one creation path, descriptor rule enforced

- **flux**: `flux_canvas_create_cpu`, `flux_canvas_create_cpu_aa`, `flux_canvas_create_cpu_ss`, `flux_canvas_antialias`, `FLUX_CANVAS_SUPERSAMPLE_MAX`, `flux_canvas_desc::{antialias, supersample}`, `flux_canvas_pass_desc::antialias`, `flux_canvas_no_stencil_desc` (`FLUX_TYPE_CANVAS_NO_STENCIL_DESC` tag 24 reserved as retired), `flux_canvas_antialias_desc`, `flux_canvas_supersample_desc`, and `reticle_rasterize_opts::supersample` are removed. Both Vulkan and CPU backends run unconditionally at 1x resolution with continuous analytic coverage; Rust `CanvasAntialias`, `CanvasPassOptions::{antialias, skip_stencil}`, `Canvas::new_cpu_supersampled`, `Canvas::new_cpu_aa`, and `RasterizeOptions::supersample` are likewise removed. Use `flux_canvas_create` with `.backend = FLUX_CANVAS_BACKEND_CPU` and explicit `width` / `height`.
- **flux**: `flux_image_create_render_target` and `flux_image_create_compute_writable` are removed. Use `flux_image_create` with the new `flux_image_desc::usage` (`FLUX_IMAGE_USAGE_RENDER_TARGET`, `FLUX_IMAGE_USAGE_COMPUTE_WRITE`). `flux_image_usage_query` is renamed `flux_image_usage` and `flux_device_supports_image_usage` answers for render targets too.
- **flux**: `flux_set_diagnostic` takes a `const flux_error_info *`; `flux_camera_perspective` takes a `const flux_camera_perspective_opts *`.
- **lens**: `lens_segmented_control`, `lens_tab_strip`, `lens_datagrid`, `lens_tree_view` and `lens_popup_menu` take `(lens *ui, const <opts> *opts)`; identity, item arrays, counts and in-out selections moved into the options struct.
- **tooling**: `tools/check_api.py` now enforces the rule on real signatures (at most four parameters, at most one descriptor, no variant suffixes; math and geometry kernels exempt). Its baseline is empty.

### Fixed

- **flux**: wired live GPU compute 16×16 tile binning, exclusive prefix offset scan, and exact per-pixel-row suffix winding backdrops (`canvas_tile_bin_*`, `canvas_tile_scan_*`) with deferred pass recording into `backend_vk.c`, eliminating the 4096-segment and 64M-evaluation caps (`test_tile_b3_backdrop`, `test_canvas_edge_quality`).
- **flux**: lifted the 2048-point / 64-contour path flattening and stroking ceiling with dynamically growing scratch buffers (`canvas_flatten_path`, `geometry_stroke.c`).
- **flux**: routed `FLUX_BRUSH_IMAGE_PATTERN` (all geometry kinds, rounded clips, and strokes) and non-pixel-aligned rectangles through 1x analytic coverage (`CANVAS_PIPE_VECTOR` with `.SampleGrad` affine UVs) while preserving batched integer axis-aligned rectangle fast paths (`submit_triangles`, `CANVAS_PIPE_IMAGE`).
- **flux**: converged the CPU software backend (`backend_cpu.c`) to 1x continuous analytic coverage across all four blend modes and stroked meshes (`cpu_submit_cover_triangles`), fixed float32 1-ULP subband integration in `coverage_raster.c`, and switched `flux_canvas_cpu_coverage` (`reticle`, `lens/src/render/icon_mask.c`) to 1x analytic readback.
- **iris**: the presentation mailbox could drop a packet from circulation when a consumed packet was returned while the recycle slot was occupied, degrading the triple buffer to two packets and letting the UI thread spin in acquire. It is now a classic three-role triple buffer; `iris_mailbox_recycle` is removed.
- **aperture**: leaving high-contrast mode restores the colour scheme the theme was following rather than re-querying the system, so a forced-dark application stays dark; a preference change that does not touch contrast no longer resets an application's custom theme.

### Added

- **tests**: `tests/lens/test_zero_alloc.c` interposes the process allocator and requires zero heap calls across 600 steady-state frames under interaction. The invariant is restated accordingly: structural change (a node entering or leaving, the node store resizing) may allocate.
- **tests**: `tests/aperture/test_host_binding.c` drives the lens-to-iris seam headlessly: lifecycle, input folding, snapshots, accessibility, theme policy.

### Changed

- **build**: Moved the Cargo workspace root to the repository root (`Cargo.toml`, `Cargo.lock`) and deleted the nested `bindings/` workspace. Cargo commands now run from the checkout root, Git dependencies resolve, and Rust Analyzer no longer needs `linkedProjects` (ADR-0163).
- **tests**: Added a dedicated `tests/glyph/` suite. The pure cache and lifecycle tests are `unit`; shaping-dependent caret/selection and text-soak tests are `integration`. Added deterministic coverage for caret mapping, selection spans, visual movement, UTF-8 clusters, RTL and mixed BiDi runs.
- **reticle**: Completed the clean break from the `svg` identifier prefix in private code (`reticle_priv_*`, `RETICLE_INTERNAL_*`), corrected the public header comment, and added `examples/reticle/rasterize_svg` plus `docs/reference/reticle.md`.
- **lens**: Made `<lens/material.h>` self-contained by including `<flux/math.h>` for `flux_color`; including the header alone now compiles.
- **lens**: Replaced `lens_text_measure`'s four positional parameters and the `_ex` variant with a single `const lens_text_measure_opts *` descriptor. The `_ex` symbol is removed; callers pass `&(lens_text_measure_opts){...}`.
- **glyph**: Migrated the operation surface to single opts descriptors: `glyph_measure`, `glyph_draw`, `glyph_record`, caret/selection mapping, and `glyph_flush_atlas`. `glyph_draw_outlined` is folded into `glyph_draw_opts` instead of remaining a second entry point (ADR-0165 Wave 1).
- **vista**: Migrated GLB parse/load/build, scene material tables, bounds, humanoid lookup, animation load/apply, and `vista_draw` to single opts descriptors (ADR-0165 Wave 2).
- **prism**: Migrated every material filter apply/stats operation to single opts descriptors; `*_filter_create`/retain/release remain lifecycle primitives (ADR-0165 Wave 3).
- **iris**: Migrated multi-argument window size/activation-token, file dialog (`iris_pick_file`/`folder`/`save_path`/`files`), and `iris_file_uri_to_path` operations to single opts descriptors (ADR-0165 Wave 4).
- **flux**: Migrated operation APIs (`effect`, `compute`, `scene`, `observe`, core image upload/frame/surface/dmabuf/vulkan ops, and `canvas`/`encoder`/display-list ops) to single opts descriptors; unified `flux_scene_draw_mesh_{lit,skinned,skinned_lit}`, `flux_image_update_region_{strided,premultiply}`, `flux_encoder_draw_geometry_slot`, and `flux_canvas_submit_display_list_bound` into their canonical descriptors (ADR-0165 Wave 5).
- **lens**: Migrated remaining non-widget operations (`lens_virtual_grid_calc`, `lens_menubar`, skin helpers, ghost/scroll/textedit/clipboard/DnD ops) to single opts descriptors (ADR-0165 Wave 6).
- **docs**: Replaced references to the retired `tools/gate` and `tools/guardrails/` with the current Meson test lanes and tree-level scripts. Removed the claim that `docs/reference/symbols.md` is generated by a tool that no longer exists.
- **tooling**: Added `tools/check_versions.py` (Meson/C headers/Cargo lockstep), `tools/check_library_purity.py` (stdout and material-boundary red-lines), `tools/check_doc_links.py` (relative links and public/dev firewall), `tools/check_c23.py` (lexical/enum baseline), and `tools/check_api.py` (public suffix ratchet).
- **bindings**: Set `publish = false` on every workspace crate until the pre-generated-bindings publication gate is met; Git/path dependencies remain supported.
- **build**: Made the feature graph explicit. `lens` is built only when `canvas`, `glyph`, and `reticle` are all enabled; `iris` follows `lens`; `vista` requires `scene`. Disabling the UI stack now produces a valid flux-only build instead of undefined `glyph_*`/`reticle_*` references.
- **C23**: Completed the baseline migration: all code-level `NULL` became `nullptr`, all `{0}` initializers became `{}`, and every `typedef enum` now has an explicit `uint32_t`/`int32_t` underlying type. This is intentionally source/ABI-visible for enum-typed descriptors (pre-1.0 clean break); bindgen consumes the typed headers and the Rust workspace tests pass against them. Added `tools/check_c23.py` to the lint gate so the migration cannot regress.
- **optics**: `<optics/optics.h>` now uses explicit `OPTICS_HAVE_<MODULE>` flags from `optics.pc`/`optics_dep` instead of `__has_include`. A stale system header can no longer resurrect a module omitted by the current distribution (ADR-0164).

### Removed

- **flux**: removed the canvas ear-clipping tessellator (`geometry_tess.c` and `tess_cache`), stencil-then-cover fallback (`CANVAS_PIPE_STENCIL_*`, `CANVAS_PIPE_COVER_*`, CPU stencil accumulation), 4× MSAA option/attachment/pipeline sample variants, and CPU supersampling buffer.
- `bindings/Cargo.toml` and `bindings/Cargo.lock` (relocated to the repository root).
- The `tools/gate` runbook and all current-document references to it; the command was already absent from the tree.

## [0.0.79] - 2026-11-12

### Changed

- **reticle**: Renamed vector document compiler from `svg` (`libsvg.so`) to `reticle` (`libreticle.so`) across C headers (`<reticle/reticle.h>`), symbols (`reticle_*`), and Rust bindings (`reticle-sys` / `reticle`) to harmonize with Optics physical/optical naming metaphor (ADR-0161).
- **lens**: Eliminated the legacy 1,350-line duplicate tag scanner in `libs/lens/src/icon_svg.c`; wired `lens_icon_register_svg` directly into `reticle_parse` and `reticle_shape_at` with true line-command mapping and zero redundant allocations (ADR-0161).
- **vista**: Fully decoupled glTF 2.0 / GLB 3D scene graph, animation, benchmark, and fuzzing suites from `tests/flux/` into dedicated `tests/vista/` and `tests/vista/fuzz/`, restoring absolute Layer 0 RHI purity (ADR-0161).

## [0.0.78] - 2026-11-11

### Added

- **flux**: The first RenderPlan slice (ADR-0089/0092): a target contract,
  explicit resource handle/version/access/region/dependency IR, and a pure
  validator for cycles, unordered reads/writes, capability subsets, region
  validity, and transient budgets. It is not yet wired into execution; the
  direct Canvas path remains authoritative until the migration lands.
- **flux**: Deferred effect passes now register as `EFFECT` nodes in the
  frame's RenderPlan. Provider/requires edges are explicit node dependencies,
  and `flux_plan` keeps only the parameter arena, token epoch, command pool,
  and counters; the former `flux_plan_pass` liveness table is deleted.
- **flux**: Canvas passes now compile into the frame's RenderPlan and are
  validated before the backend opens a pass (ADR-0089 1B-1). The plan records
  the target contract, target write access, damage region, and the sequential
  pass dependency; the backend execution path is otherwise unchanged.
- **tests**: DisplayList deserialization gained a libFuzzer harness and a
  committed seed corpus (valid empty/solid/slot streams, truncation, bad
  header fields, resource-ID faults, oversized payloads), wired into the
  ci-fuzz matrix under ASan/UBSan.
- **flux**: DisplayList serialization (ADR-0157). Lists can be written to a
  canonical little-endian v1 stream with a caller-ID resource table and loaded
  back through an explicit resolver. The wire contains no pointers or native
  structs; child lists are flattened with SAVE/RESTORE isolation; malformed
  headers, IDs, lengths, opcodes, and unresolved resources fail closed without
  publishing a list or retaining a resource.
- **flux**: DisplayLists may declare dynamic image input slots. A recorded
  `flux_encoder_draw_geometry_slot` carries a slot index instead of a concrete
  image; `flux_canvas_submit_display_list_bound` binds each slot exactly once
  at execution. Missing, duplicate, out-of-range, or null bindings fail before
  any pixels are written, so a list is never silently executed with an
  unrelated image. `flux_display_list_input_mask` exposes the declared set.
- **flux**: Imported dma-buf images now carry an explicit ownership lease.
  `flux_dmabuf_ownership` distinguishes a borrowed buffer (default) from an
  exclusive transfer. Borrowed images cannot be snapshotted into a retained
  DisplayList and must use a dynamic input slot; exclusive images are
  immutable and may be snapshotted. `flux_image_snapshot` now returns a
  `flux_result` with an out-parameter so the refusal is explicit.
- **flux**: Images gain immutable snapshot handles
  (`flux_image_snapshot`). A composed display list records snapshots, not the
  mutable image handle: updating the original while a snapshot exists copies
  the old contents into a fresh owned image, so the list keeps rendering the
  pixels it captured. Snapshot handles reject `flux_image_update_region`.
  Imported dma-buf behavior follows the ownership lease below.
- **flux**: Color-managed images share their immutable color state — ICC
  profile, params buffer, and baked 3D LUT — across a snapshot/COW split.
  A Display P3-, BT.2020-, or ICC-tagged image can now be snapshotted and
  updated without duplicating or orphaning its color interpretation.
- **flux**: Image snapshot creation and content updates serialize on a
  per-device version lock. Concurrent snapshotting sees either the old or the
  new version, never a half-swapped handle; readers keep the version they
  retained. The hostile-allocator lane also drives a snapshot OOM and verifies
  the source image remains usable.
- **flux**: ICC LUT color management is covered end-to-end through a
  snapshot/COW split: the old LUT-tagged list keeps its old pixels after the
  original is updated, and a hostile-allocator sweep fails every successive
  allocation in LUT image/view/bindless/params construction until the whole
  path has been exercised, with no leaked live bytes.
- **flux**: Sampler and buffer construction are added to the hostile-allocator
  failure sweep. Together with the image, snapshot, and LUT lanes, every
  allocation in those ownership paths is failed in turn and must unwind
  without a live leak.
- **flux**: DisplayLists account for pinned image content.
  `flux_encoder_desc.max_retained_bytes` bounds the unique image bytes a list
  retains (including shared child lists); exceeding it fails publication with
  `FLUX_ERROR_OUT_OF_MEMORY` instead of pinning an unbounded working set.
  `flux_display_list_retained_bytes` exposes the published total and
  `flux_image_size_bytes` is the accounting unit.

### Changed

- **iris**: `iris_wayland_create_activation_token` is deleted.
  `iris_window_create_activation_token` is the only public activation-token
  entry point; the tree keeps no platform-prefixed forwarding alias.
- **iris**: The legacy `iris_paint_fn` live-canvas callback and the
  `iris_app_opts.paint` field are deleted. `iris_record_fn` is the only host
  canvas path on every backend: the UI thread records an immutable
  `flux_display_list`, the presentation worker consumes it, and the fallback
  used when `prepare` needs the main thread submits the same list instead of
  invoking a second synchronous drawing path. `iris_paint_mark_static` is
  renamed to `iris_record_mark_static`.
- **prism**: `prism_backdrop_frost` and its initializer aliases are deleted.
  `prism_backdrop_layer_desc.frost`/`frost_count` are renamed to
  `base_materials`/`base_material_count`; the layer descriptor already carried
  `prism_base_material`, so the alias was only a second name for one type.
- **public headers**: the unused `*_DEPRECATED` attribute macros are removed.
  This tree does not keep deprecated forwarding symbols: a replacement lands
  by migrating every caller in the same change.
- **glyph**: the single-page atlas compatibility view is deleted. The current
  page is `atlas_pages[atlas_page]`; the mirrored cursor and dirty-box fields
  had no readers and could disagree with the per-page state they duplicated.

## [0.0.76] - 2026-11-10

### Added

- **flux & prism**: Complete, clean-break migration of the entire shader infrastructure
  from legacy GLSL 460 (`glslangValidator`) to Slang (`slangc`)
  ([ADR-0156](docs/adr/0156-slang-first-shader-architecture.md)). All shader modules
  across Canvas (solid, gradient, image, glyph, SDF, output blit, tile raster, vector
  evaluation), Scene (unlit, phong, skinning, 3D vector), Effect (blur, backdrop, shadow,
  16F storage variants), and Prism materials (Liquid Glass, Frosted Glass, Acrylic, Mica,
  Layered Backdrop, Storage Clear, Backdrop Statistics) are now authored in native
  Slang (`.slang`). Shaders compile directly to Vulkan 1.3 SPIR-V 1.6 via the Vulkan
  SDK `slangc` compiler. Legacy `.glsl`, `.vert`, `.frag`, and `.comp` sources are
  completely eliminated with zero backward-compatibility shims.
- **flux**: Area damage is now a native frame input and output
  ([ADR-0155](docs/adr/0155-frame-damage-is-a-native-epoch-ledger.md)).
  `flux_frame_begin_desc` carries the current delta, `flux_frame_repaint_scope`
  returns the exact pixels the acquired image must paint, and
  `flux_surface_scanout_damage` returns the changes since the last successful
  present for KMS/scanout hints. A surface epoch history now covers offscreen
  and windowed images alike, so callers no longer maintain a parallel
  per-image damage ledger. `flux_surface_invalidate_damage` resets the ledger
  after VT/backend takeover.

### Changed

- **flux**: Submission commits a frame's delta and image epoch; presentation
  publishes the epoch and abandonment leaves it un-presented. An empty commit
  with `full=false` is a real no-change epoch, so windowed content sync no
  longer copies the whole swapchain image on every frame. A `Busy` retry no
  longer needs a full repaint.
- **packaging**: Pre-1.0 SONAMEs now carry the full version
  (`libflux.so.0.0.76`, not `libflux.so.0.0`). Releases in this line have
  appended descriptor fields and changed pass behavior on patch bumps; a
  shared SONAME let a binary built against one release load another and read a
  struct whose layout it did not share. The new boundary fails fast at load
  time. Post-1.0 keeps `major.minor`.
- **flux**: A Canvas pass copies its damage scope during `flux_canvas_begin`
  (ADR-0154 §5). The caller's `flux_damage` array no longer has to outlive the
  call; retaining it was a use-after-free that made `end_pass` resolve
  `count == 0` or a garbage scissor and skip the output encode.
- **flux, lens**: Pairwise-disjoint damage decomposition, single-pass output
  blits, and the bounded UNORM8 output dither (ADR-0154).

## [0.0.75] - 2026-11-08

### Added

- **flux**: Damage-scoped frames reach the screen (ADR-0149). A windowed surface
  now renders into one persistent content image and copies only the rectangles
  written since each swapchain image was last presented, so the localisation
  ADR-0143 measures — a one-cell edit is a 26×20 rect — survives all the way to
  the acquired image instead of being widened to the full extent. The
  reconciliation is a write-epoch history (`flux_damage_history`, 8 frames deep,
  no allocation) rather than a per-image initialisation flag, which ADR-0144
  measured to be insufficient in steady state: an image that sat out longer than
  the window, or that missed an intervening full-extent frame, takes a full copy
  rather than a partial union that would silently drop the oldest region.
- **flux**: `flux_canvas_pass_desc.damage` accepts a *set* of write rectangles
  (`flux_damage`, up to `FLUX_DAMAGE_CAPACITY`), and `clear_extent` separates
  "the whole destination is new" from "the damage set is empty". Both backends
  honour the set per rectangle: the LOAD seed, the output-transform encode, the
  per-draw scissor and layer composites all iterate it, and a draw that touches
  none of it is dropped. Writing the set's bounding box instead — the obvious
  simplification — overwrites the widgets between two distant bands with unseeded
  intermediate pixels.
- **flux**: `tests/flux/unit/test_damage_history.c` proves the window arithmetic
  without a GPU, which is where the failure modes live: "never synchronised" and
  "already current" must resolve differently, a full-extent frame poisons every
  older entry, and both the depth bound and the caller's capacity degrade to a
  full copy rather than a truncated list.
- **lens**: Damage reports the pixels that change, including the ones outside the
  node box: borders straddle their path by half their width, image outlines
  expand by `outline_width`, icon masks carry a stroke/AA halo, connected tabs
  reach below and beside their box, and tab indicators are re-anchored to the
  box's bottom edge. All of them come from one shared predictor
  (`lensi_cmd_paint_extent`) that replay and the damage walk both use, replacing
  two partial copies that handled only text.
- **lens**: A scrolling viewport that changes, and a placed node that changes
  band or position within one, now report damage. Both alter pixels no
  descendant's own state describes, so they are tracked as `clip_changed` /
  `restacked` and compared against what the *presented* snapshot imposed —
  a frame that was built and then superseded never reached the screen, so it is
  not the baseline.
- **iris**: Each host passes the damage set through to the pass and damages the
  compositor per rectangle (`wl_surface_damage_buffer` per rect on Wayland)
  instead of collapsing to a bounding box, so the compositor's own damage
  tracking is not defeated by an over-wide region.
- **svg**: New sibling library `libsvg` — the SVG static-art compiler
  (ADR-0150). `svg_parse` turns a document into an immutable, refcounted
  `svg_document`; `svg_draw` paints it onto a canvas at any size;
  `svg_rasterize` renders it with the headless CPU canvas. It owns the format
  and nothing else: no file IO, no text, no scripting, no CSS cascade beyond
  presentation attributes and `style=""`. It links `flux` and is device-less
  (ADR-0136), so a consumer that does not read SVG never links it.
  `bindings/svg-rs` carries the corresponding `svg-sys`/`svg` crates.
- **svg**: `tests/svg/fuzz/fuzz_svg_parse` fuzzes the compiler as the
  untrusted-input parser it is (ADR-0150's premise), replaying a committed seed
  corpus for the ceilings, container markers, truncation boundaries and hostile
  numbers, on the same libFuzzer lane as the flux parsers. It found two genuine
  out-of-bounds reads before the library shipped.
- **lens**: `lens_caret_visible`, `lens_caret_flip_pending`,
  `lens_caret_clock_live` and `lens_set_caret_blink` make the caret blink a
  *phase* rather than a level (ADR-0151). `lens_frame_needs_repaint` now
  reports the phase flipping against the phase that was actually presented,
  so an idle focused text field stops repainting twice a second — the case
  that held a compositor at ~50% GPU on an idle window.
- **flux**: `flux_set_diagnostic` lets a consumer library record the failure it
  detected in flux's thread-local error slot, so `flux_get_last_error` stays the
  single place a caller looks for "what went wrong".
- **flux-rs**, **lens-rs**: A binding error now carries the library's
  diagnostic, not just the result code (ADR-0153). `Error` exposes the
  `flux_get_last_error` entry point, detail and backend code that used to be
  discarded at the FFI boundary, where the previous message was
  `Render(FLUX_ERROR_INVALID_ARGUMENT)` and nothing else.
- **lens-rs**: `Snapshot::retain` takes a second owner of a snapshot, so a host
  that caches a last-good scene and also hands it to `activate`/`submit` no
  longer has to copy the display list or give up the reference.

### Changed

- **flux**: `flux_canvas_pass_desc` replaces `render_offset_x`, `render_offset_y`,
  `render_width` and `render_height` with `damage` and `clear_extent`. The
  single-rectangle form cannot express a damage set — the bounding box of two
  edge bands is the whole output — so it is deleted rather than kept as a way to
  express a lossy scope. Source-breaking for every caller, including `flux-rs`,
  whose `CanvasPassOptions::render_area: Option<CanvasRenderArea>` becomes
  `damage: Vec<CanvasRenderArea>`.
- **flux**: A pass whose damage set names no pixel of its destination is rejected
  with `FLUX_ERROR_INVALID_ARGUMENT` rather than silently painting nothing.
- **lens**: The tooltip's painted box is measured once at `lensi_tooltip` time and
  shared by replay and the damage walk, instead of each deriving it. The damage
  walk is a `const lens *` pass and must not re-shape text, so measuring there
  was not an option.
- **lens**: Fade ghosts report their commands' painted extent, not their
  container box.
- **svg**: `svg_parse_opts.length` no longer has a zero-means-`strlen` shorthand;
  measuring is the explicit `SVG_LENGTH_MEASURE`. A binding that forwards a
  caller's byte count now passes `0` for an empty input and gets a diagnosis
  instead of an out-of-bounds read, so the `svg-rs` empty-slice guard is no
  longer load-bearing.

### Fixed

- **lens**: A tooltip no longer leaves the band it vacated unchanged on dismissal,
  and no longer under-reports while appearing: damage now covers the painted box
  (below the anchor, with padding) rather than the anchor alone.
- **lens**: An icon or outlined image whose stroke fringe extended past its
  command rect no longer leaves that fringe frozen when only the widget changes.
- **flux**: A windowed surface whose persistent content image could not be
  created (OOM, or an unsupported format at swapchain creation) now widens every
  canvas pass to the full extent. Such a surface renders directly into the
  acquired swapchain image, which is a rotation, so honouring a damage scope
  there is the ADR-0144 divergence — the same partial patch advancing one image
  while the compositor alternates between them. The fallback was documented as
  correct and no longer was once ADR-0149 removed the ADR-0144 guard.
- **lens**: An exponential ease now terminates (ADR-0152). A settled value snaps
  to its target instead of approaching it forever, and the wake-up poll is
  capped independently of what is allowed to wake it — a static window with the
  pointer untouched had been polling ~70 times/second and holding 1–2% of a core
  after ADR-0151 removed the caret's own wakeups.
- **svg**: A `<g>` inside an opaque container (`<defs>`, `<symbol>`,
  `<clipPath>`, `<mask>`, `<pattern>`, `<marker>`, `<filter>`, `<text>`,
  `<image>`, `<use>`, `<title>`, `<desc>`, `<metadata>`, `<style>`, `<script>`)
  no longer consumes the enclosing style frame. Nothing inside such a container
  pushes a frame — the geometry is inert — so the matching `</g>` used to pop an
  *ancestor* frame, discarding the document's inherited fill and recolouring
  every shape after the block. `<defs><g>` is how icon sets group a symbol's
  paths, so whole themes rendered black.
- **svg**: A style frame that owns a heap gradient reference is disposed when it
  is popped; `<g fill="url(#g)">` leaked the cloned id once per group.
- **svg**: An unmatched `</g>`/`</svg>` fails the parse instead of silently
  popping the root seed frame. Broken nesting cannot be rendered faithfully, and
  "never a partial document" is the contract.
- **svg**: An unterminated `<!--`, `<?`…`?>` or `<![CDATA[` no longer reads past
  the end of the caller's span. Those three container markers were located with
  `strstr()`, which scans for a NUL that a `(ptr, len)` input need not have, and
  the "close marker past `end`" check ran only after the scan had already walked
  off the buffer (ASan: heap-buffer-overflow, found by the new `fuzz_svg_parse`
  harness within 828 executions). They now use a bounded search.
- **svg**: `svg_parse_opts.length` is a real byte count in every case. Zero used
  to mean "measure `text` with `strlen`", which read past the allocation for the
  occupied case of an empty `(ptr, len)` pair — the common case for a binding
  forwarding a caller's length. Measuring is now explicit via the new
  `SVG_LENGTH_MEASURE` sentinel, so empty input is refused as the empty document
  it is. `svg-rs` empty-slice parsing no longer depends on a local guard.

## [0.0.74] - 2026-11-04

### Added

- **flux**: Effects are deferred (ADR-0147). `flux_blur_filter_apply` and
  `flux_shadow_filter_apply` now *register* a pass instead of recording its
  dispatches: the output handle is returned immediately, the body is built the
  first time something requires the pixels, and a pass nothing samples is pruned
  at submit without touching the GPU. Callers no longer need to guard an effect
  call by hand — an unconditional apply costs nothing when unused.
- **flux**: `flux_frame_materialize_image(frame, image)` is the documented seam
  for a consumer that composes a deferred output into its own compute. It
  requires the producer and flushes it at the caller's pass boundary, and is a
  no-op for images that are not deferred.
- **flux**: `flux_frame_plan_stats` reports registered / executed / pruned pass
  counts per frame, so pruning is observable rather than assumed.
- **prism**: Liquid Glass, Frosted, Acrylic, Mica, and the layered backdrop
  materialize their blurred input before recording, so a deferred blur always
  precedes the material that samples it.
- **flux**: A distance field owns its analytic derivative (ADR-0148).
  `flux_sdf_squircle_gradient` and `flux_sdf_squircle_sample` return the field
  together with a unit normal from one shared evaluation, so a consumer no
  longer differences four field taps to invent one. The squircle's L4 corner is
  now multiplication and `sqrt` instead of six `pow()` calls, which takes the
  per-rim-pixel cost from 6 field evaluations and 36 `pow()` to 2 and 0.
  `test_prism_golden` moves by at most 2/255.
- **flux**: `tests/flux/integration/test_sdf_parity.c` dispatches the real
  `flux_sdf.glsl` on the GPU and compares distance and normal against
  `<flux/sdf.h>` for both entry points over 6 shapes × 4096 samples. This is the
  differential pin `[INV-SDF-02]` claimed but did not have: the previous check
  compared the host against a hand-transcribed copy of the expression, which
  could not detect shader drift.
- **docs**: `<flux/sdf.h>` is registered in `tools/guardrails/symbols.py`, so
  `./tools/optics fix` now lists the seven exported `flux_sdf_*` symbols in
  `docs/reference/symbols.md`. They were already exported and undocumented.

### Changed

- **flux**: Reusable effects and all five Prism materials defer their dispatches
  (ADR-0147). `flux_blur_filter_apply`, `flux_shadow_filter_apply`,
  `prism_liquid_glass_filter_apply`, `prism_frosted_filter_apply`,
  `prism_acrylic_filter_apply`, `prism_mica_filter_apply` and
  `prism_backdrop_layer_filter_apply` now *register* a pass: the output handle is
  returned immediately, the dispatch body is built the first time something
  requires the pixels, and a pass nothing samples is pruned at submit without
  touching the GPU.
- **flux**: New public `flux_frame_register_pass` / `flux_frame_require_pass` in
  `<flux/vulkan.h>` is the seam for a library that owns compute work
  (`VkCommandBuffer` in the callback, so it cannot live in `core.h`). Flux copies
  the caller's parameter block into its own arena, so `<flux/core.h>` callers
  never see the scheduler and `flux_frame` stays opaque.
- **flux**: The liquid-glass rim normal is the derivative of the distance that
  was drawn, not a central difference of it (ADR-0148). The shipped render moves
  by at most 2/255 against the committed golden — dither-level, not
  bit-identical, because the normal is now a different expression.
- **flux**: Sampling a still-deferred effect output from inside a canvas pass is
  a contract violation and is rejected with `FLUX_ERROR_INVALID_STATE` naming the
  required sequence, because Vulkan forbids inserting compute inside a render
  pass. Hosts that composed a blurred image with `flux_canvas_draw_image` must
  call `flux_frame_materialize_image` before `flux_canvas_begin`.

## [0.0.73] - 2026-11-04

### Fixed

- **iris**: A host that paints its own canvas content no longer flickers. The UI subsurface was created desynchronized and each layer was presented inside its own block, so one loop iteration produced two commits — one for the base surface, one for the subsurface. A desynchronized subsurface applies its commit immediately, so the compositor composed twice per iteration and the chrome layer advanced at twice the base layer's rate against a base that had not changed. With static content both compositions are identical and nothing is visible; with an animated canvas backdrop under animated chrome it reads as an extremely rapid full-window flicker. Only the material showcases showed it, because a lens-only host has no second surface. The subsurface is now synchronized (`wl_subsurface_set_sync`) and both layers are recorded first, then presented together with the base first, so they advance exactly once per frame (ADR-0146).
- **lens**: A node that left the tree no longer freezes its pixels on screen. `lensi_store_reap` detaches a departed node from its parent's child list on the frame it stops being built but keeps it, with its last-painted geometry, for the leave grace window — so `damage_walk`, which only follows `first_child`/`next_sibling`, could never reach it and never reported the band it vacated. A **trailing** child is the worst case: no sibling moves into its place, so nothing else in the frame covers those pixels and the region stayed stale until an unrelated full repaint crossed it. Damage now also sweeps the store's live list for `LENS_NODE_LEAVING` nodes, reporting their last-painted bounds and their children's (a departed container paints nothing itself). Regression-tested in `tests/lens/test_repaint.c`, including an invariance test that no other widget's presence may change the reported region.
- **lens**: Departure damage is read from snapshot-persisted geometry, not from the departed node's command list. `cmds` is per-frame arena memory that `lens_begin` rewinds and recycles immediately, and a node that stops being built is never reset — so its stale pointer aliased live allocations, and the reported region followed whatever this frame happened to allocate there (measured: one unrelated label appearing elsewhere moved a departed row's damage from `{0,65 36x20}` to `{0,73 291x20}`). `snapshot_node` now captures `paint_bounds` while the command list is alive and activation copies it into the node's `render_paint_rect`; `lensi_node_paint_bounds` is shared by capture and the live walk so the two cannot disagree.
- **flux**: A damage-rect pass no longer renders into a swapchain image. A partial pass sets `renderArea` to the dirty region with `FLUX_LOAD_LOAD`, which is correct for one persistent buffer but wrong for a swapchain: it is a *rotation* of several images, and a partial pass advances only the one it acquired, so each image accumulates a different patch set and the compositor — cycling through them — shows a different UI state every frame. Measured on the material gallery: one damage rect reached the five on-screen images **31, 34, 35, 18 and 18** times. An earlier attempt tracked per-image completeness and widened only on an image that had never had a full frame; instrumenting the real application showed that is insufficient, because the flag is silent from the second frame onward and the images diverge in steady state. `canvas_begin_pass_impl` now discards a requested sub-rect whenever the destination is a surface, so every image is identical by construction. Caller-owned `flux_image` targets still take partial passes, so the localisation is unchanged wherever a host renders through targets. Secondary effect: the previously reported "a region flickers between two frames" and "a clicked widget's hover state lags or jumps" have the same cause and both clear. Invariant, the rejected alternatives and the measurement are recorded in ADR-0144.
- **iris**: The Wayland backend no longer aborts on the first presented frame. `feedback_listener` left `wp_presentation_feedback.sync_output` NULL, and libwayland's `wl_closure_invoke` responds to an unimplemented event by calling `wl_abort` (`listener function for opcode 0 of wp_presentation_feedback is NULL`) — an `abort()` from inside `wl_display_dispatch` that no consumer can catch. The event is not optional: compositors send `sync_output` before every `presented`, so every Wayland session died as soon as presentation-time was bound and a frame reached the display.
- **iris**: `data_source_listener` gained the `wl_data_source` v3 events (`dnd_drop_performed`, `dnd_finished`, `action`). A selection source never receives them, but `wl_data_device_manager` is bound at v3, which makes them dispatchable — leaving the slots NULL was one loose compositor away from the same abort.
- **iris**: `text_input_listener` gained the `zwp_text_input_v3` v2 events (`action`, `language`, `preedit_hint`). Inert while the manager is bound at v1; filled so raising that bind version later cannot turn working IME into a crash.

### Added

- **lens**: `tests/lens/test_repaint.c` covers removed-subtree damage: a trailing row removed from a column, a whole removed container whose children own the pixels, and the invariance of the reported region to unrelated content in the same frame. All three fail if their fix is disabled.
- **flux**: `tests/flux/integration/test_partial_paint.c` covers sub-rect passes across a rotating image set (ADR-0144) on a real device: after a sub-rect pass on a surface, pixels *outside* the requested rectangle must carry the pass's clear colour, because the pass is widened. It fails 8 checks without the rule and passes with it. Run on every slot in the rotation so a per-image discrepancy cannot hide behind the first acquire.
- **build**: `./tools/optics check listeners` (part of `check` and CI) verifies that every event of every Wayland interface a listener table declares has a slot, and that no slot names an event the pinned contract does not list. The expected event set lives in `tools/config/wayland-listeners.toml` (ADR-0145), so the verdict is a pure function of the repository: no `wayland-protocols` install, no network, no build directory, and identical results on macOS, Windows, and minimal CI images. `./tools/optics fix listeners` regenerates the contract from the local corpus and records the version it read, which turns a dependency bump into a reviewed one-line diff instead of red CI. Coverage means *every* event, not every event below the bound version: the latter passes today and crashes the moment a bind version rises. Shapes the scanner cannot prove — a non-`const` table, a table left uninitialized, an array of tables, a backend with zero tables found — are reported as violations rather than passed over.

## [0.0.72] - 2026-11-03

### Added

- **lens**: `lens_damage_rects` reports the frame's damaged area as a bounded rectangle list (ADR-0143). A host that repaints regionally no longer loses localization to a bounding box.
- **lens-rs**: `Ui::damage_rects` exposes the regional damage list.
- **iris**: `iris_frame_packet_damage_rect` and `iris_frame_lens_damage_rect` reduce the damage set to the single device-pixel rectangle that a one-rectangle backend (Win32, some Vulkan paths) requires. The collapse lives at the API boundary that forces it, so every consumer able to take the set does.
- **flux**: `flux_rect_union` is the single, documented lossy projection of a damage set — for the one-rectangle case only.

### Changed

- **lens**: Frame damage is measured over a node's *paint* bounds — the union of its resolved draw commands, with text resolved through `lensi_text_bounds` — instead of its arranged `final_rect`. A stretched leaf no longer reports its column, a one-cell text edit reports the cell, and a centred label reports its glyph run rather than the box corner it does not paint.
- **lens**: FLOW nodes contribute only their own paint delta to damage; `subtree_changed` and `visual_revision` are consulted only inside an owned ABS subtree.
- **lens**: A text command carries `text_advance`, the shaped width its widget measured, and both replay and damage tracking position the run from it through one helper (`lensi_text_bounds`). Neither re-shapes: `glyph_measure` outside a frame mutates cache state the next submit depends on, which made a re-measuring damage walk corrupt the following frame.
- **iris**: `iris_frame_packet` carries `flux_rect damage[LENS_DAMAGE_RECTS_CAPACITY]` and a count instead of one `damage_rect`, so the damage set travels with the snapshot it describes and the presentation thread never re-queries lens.

### Fixed

- **lens**: Disjoint placed bands no longer union into a single nearly-full-output damage rectangle (ADR-0143).
- **lens**: `lens_damage_rect` is deleted, breaking and with no shim. There is no single-rect producer path; a consumer that needs one collapses the set itself via `flux_rect_union`.
- **lens**: Centred and vertically-centred text runs are no longer under-reported. Both are encoded as negative sentinels in a draw command's `rel`, which the damage walk previously treated as a plain rectangle: a centred label in a 380 px box reported `{0,0,10,20}` while its glyphs painted at x ≈ 191, leaving stale pixels behind every such edit.
- **lens**: A damage set that exceeds the 64-rect contract degrades to the full viewport instead of a truncated list or the bounding box of the recorded subset. Both alternatives under-cover, and under-covering strands pixels.
- **lens**: The damage accumulator no longer reads uninitialized stack memory when a frame produces more regions than the fixed buffer holds. It previously counted rectangles it could not store and handed that larger count to the normalizer; only written entries are read now.

## [0.0.71] - 2026-11-03

### Fixed

- **lens**: Localize damage rect for placed bands and ghosts, and mark all placed bands dirty on layout invalidation.

## [0.0.70] - 2026-11-03

### Added

- **prism**: Material compute pipeline pre-warming entry points across Acrylic, Frosted, Mica, Backdrop, and Liquid Glass (`prism_*_warmup`, ADR-0141).
- **prism-rs**: Safe descriptors modernized with material warmup options and caller-declared revision caching (ADR-0142).
- **optics**: Headless performance SLA verification guardrail (`tools/guardrails/bench_sla.py`, ADR-0141).

## [0.0.69] - 2026-11-03

### Added

- **flux**: Unified observation plane (`flux/observe.h`, `flux/observe_sites.h`) and resource ledger (`flux_observe_ledger`) to track host allocations, image/buffer leaks, and bindless slot occupancy bitmaps (ADR-0129, ADR-0131).
- **flux**: Pass labels on the frame pass seam (`flux_frame_pass_label_begin`/`flux_frame_pass_label_end`) with safe no-op semantics on CPU canvases (ADR-0133).
- **flux**: Zero-overhead C23 Tracy profiler telemetry facade (`flux/profile.h`, ADR-0138).
- **prism**: Footprint-sized material slabs and batch body dispatch for Frosted Glass, Acrylic, and Mica (`prism_material_output`, ADR-0139, ADR-0140).
- **prism**: Caller-declared backdrop layer revisions to optimize cached output reuse (ADR-0137).
- **optics**: Mechanical leak coverage gate and verification tooling (`tools/guardrails/leaks.py`, ADR-0130).

### Changed

- **flux**: Host allocation contract requires explicit caller attribution with owner and resource kind (`flux_device_alloc`, ADR-0135).

## [0.0.68] - 2026-11-02

### Added

- **lens-rs**: `Ui::damage_rect` exposes the frame's dirty region, so an input-driven host can scissor-clip to it instead of repainting the full output.

### Changed

- **flux**: Transient effect pools are bounded by total resident bytes (`EFFECT_POOL_BUDGET_BYTES`, 256 MiB per pool) instead of a fixed 16-entry count, which admitted 1.4 GiB at 3072x1920 RGBA16F. A four-entry progress floor keeps a single 4K shadow or blur admissible on an otherwise empty pool. Refusal now reports the budget, resident size, and requested key rather than returning a bare error.

### Fixed

- **flux**: `flux_error_info.message` stayed readable only until the producer returned when the diagnostic was composed with `snprintf` into local storage, contradicting the documented "valid until the next non-OK return" contract. Formatted diagnostics now render into the error slot's own thread-local buffer (`FLUX_FAILF`); the internal `flux_set_last_errorf` is hidden-visibility, so there is no ABI change.

## [0.0.67] - 2026-11-01

### Added

- **flux**: `FLUX_GPU_PREFERENCE=integrated|low-power` biases generic device selection toward the integrated GPU; ignored when a DRM node is pinned (ADR-0049 keeps pinned identity the binding contract).

### Changed

- **prism**: Liquid Glass shader skips SDF gradient taps, chromatic refraction, and rim/contact-AO shading in the flat interior where those terms are provably zero — faster on all backends, visually identical.

## [0.0.66] - 2026-10-31

### Added

- **lens**: Added DataGrid, Menu/Menubar, and TreeView compound patterns (`lens_datagrid`, `lens_menu`, `lens_tree_view`, `lens_menubar`).
- **lens**: Added undo/redo history ring buffer with action coalescing and caret tracking to `lens_textedit`.
- **lens**: Added `submitted` (on Enter in single-line edit) and `tabbed` flags to `lens_response`.
- **lens**: Added `pointer_cursor` option to `lens_selectable_opts` and `lens_set_cursor_hint`.
- **bindings**: Exposed new patterns, `textedit_ex`, `textfield_ex`, and cursor hint helpers in `lens-rs`.

## [0.0.65] - 2026-10-31

### Changed

- **iris**: Replaced synchronous swapchain canvas drawing with decoupled host canvas recording (`iris_record_fn` accepting `flux_encoder *`), eliminating Vulkan commands on the UI thread (ADR-0127).
- **iris**: Dual-thread UI and presentation architecture (ADR-0124) landed across Win32 and Cocoa with presentation worker threads and lockless `iris_frame_mailbox`.
- **iris**: Presentation pacing locked to hardware DWM VBlank (`DwmFlush`) on Win32, and ProMotion 120Hz dynamic refresh rate query on Cocoa (ADR-0127).

### Added

- **flux**: `Encoder::borrow_raw` in Rust bindings to support wrapping unowned `flux_encoder` handles.

## [0.0.64] - 2026-10-31

### Added

- **flux**: `flux_frame_begin_desc.non_blocking` for non-blocking swapchain/fence acquisition (`begin_frame_nonblocking` in Rust bindings).
- **flux**: Queue priority negotiation fallback when `VK_ERROR_NOT_PERMITTED_EXT` is returned on unprivileged hosts.
- **iris**: Wayland presentation worker thread priority elevation (`SCHED_RR`/nice) and adaptive timeout calculation.

## [0.0.63] - 2026-10-31

## [0.0.62] - 2026-10-26

### Changed

- **iris**: Presentation is paced by the display instead of by a client-side timer across all platforms (ADR-0122). The frame loop no longer sleeps out a hardcoded ~60 Hz period and re-derives its next wake-up from the last *paint*; it subscribes to the compositor's `wl_surface.frame` grant on Wayland and dynamic display refresh queries across Windows (`EnumDisplaySettings`) and macOS (`CGDisplayModeGetRefreshRate`). On a 3072×1920 @ 120 Hz panel this is the difference between 60 fps and the panel's actual 120 fps.
- **iris**: Incremental damage presentation (ADR-0123). Evaluates `lens_damage_rect(ui)` and constrains the Vulkan dynamic rendering `renderArea` (`render_offset_x/y`, `render_width/height`) strictly to dirty bounding boxes. Attached to Wayland via `wl_surface_damage_buffer` and wired into Win32 and Cocoa, eliminating full-screen clear-and-draw overhead on localized UI updates.
- **iris**: `iris_request_frame_skip_render()` no longer turns a zero-render skip into a busy-spin. The schedule can only move *forward*, and is never recomputed from a render timestamp, so the past-deadline `poll(0)` loop that consumed a full CPU core is structurally unreachable across Wayland, Win32, and Cocoa. A media host declaring one paint in four now runs at the display rate for ~3.5 % of one core.
- **iris**: Animations are evaluated against the compositor's frame timestamp rather than the wall clock at build time, so an eased value lands on the frame the display actually shows.

### Added

- **lens**: `lens_damage_rect(ui)` — computes the tight bounding box of visual damage across dirty base/placed subtrees, carets, and tooltips in logical UI units, clipped to the layout viewport (ADR-0123).
- **iris**: `libs/iris/src/display_pacer.{h,c}` — the platform-neutral frame-cadence state machine (ADR-0122). Pure: no clock, no platform headers, no allocation. Each backend feeds it its own VSync source and it answers paint / skip / quiesce plus the poll budget, with a hard `>= 1 ns` budget postcondition while non-quiescent.
- **iris**: Hardware dual-plane subsurface composition on Wayland (`wl_subcompositor` + `wl_subsurface` with premultiplied alpha), physically isolating dynamic Host Canvas (`cfg->paint`) from static Lens UI chrome, delegating blending directly to display controller hardware planes (ADR-0123).
- **iris**: `libs/iris/src/frame_mailbox.{h,c}` — lockless triple-buffered snapshot handoff channel (`iris_frame_mailbox`) decoupling the UI event loop from the compositor presentation engine (ADR-0124).
- **iris**: Dedicated presentation worker thread dispatch on Wayland (`wp_presenter_thread_main`), asynchronously consuming immutable scene snapshots and presenting to Vulkan swapchains without stalling the UI main event pump (`[INV-THREAD-01]`, `[INV-THREAD-03]`).
- **prism**: Persistent Material Backdrop Boundary caching in `prism_backdrop_layer_filter` (`[INV-COMP-04]`). Skips compute passes (clear, statistics, frost, and glass dispatches) when input textures and material parameters remain unchanged across frames, directly reusing the persistent slot output.
- **tests**: `test_frame_mailbox` asserts wait-free atomic exchange, monotonic sequence ordering, and concurrent multithreaded producer-consumer integrity.
- **tests**: `test_display_pacer` pins the cadence contract headlessly (16.5k checks) — display-driven lockstep at 60/120/144 Hz, the skip-render no-spin regression, caret idle alignment, quiescence, and forced-paint precedence.
- **tests**: `test_repaint` now asserts `lens_damage_rect` cleanliness during quiescent steady state and bounds containment under leaf mutations.
- **examples**: `frame_skip_demo` is the live acceptance for the skip-render regression: it prints its tick rate and paint/skip counters so a cadence collapse or a busy-spin is visible at a glance.

### Fixed

- **examples**: `paint_static_demo` never printed its counters — it compared elapsed seconds against an absolute start timestamp, so the report condition was never true. It also called `lens_begin`/`lens_end` *inside* its build callback, though iris already brackets the build, which reset the frame mid-build and wiped the input iris had just filled in.

## [0.0.61] - 2026-10-25

### Added

- **lens**: Orthogonal `icon_size` style atom (`LENS_STYLE_ICON_SIZE`), `lens_style.icon_size`, `lens_style_resolved.icon_size`, `lens_theme.icon_size`, and `lens_selectable_opts.icon_size` for decoupled icon and typography scaling (ADR-0111).
- **lens-rs**: `Theme::with_icon_size`, `Style::with_icon_size`, and `Frame::selectable_icon_sized`.
- **lens**: Device-resolution icon coverage masks (ADR-0112). Icons are baked once per (icon, device size, stroke, outline, paint run) into a device-free canvas at 8×8 supersampling and blitted 1:1 through the batched glyph-run pipeline, so small-icon edges carry tens of coverage levels instead of the draw-time 4× MSAA budget's three. The cache is bounded (96 entries, LRU) and falls back to the live vector path if a bake fails.
- **flux**: `flux_canvas_supersample_desc` (pNext on `flux_canvas_desc`) and `flux_canvas_create_cpu_ss` set the software rasteriser's supersampling factor per axis (1..`FLUX_CANVAS_SUPERSAMPLE_MAX`); N samples resolve N+1 coverage levels. Out-of-range fails with `FLUX_ERROR_OUT_OF_RANGE` rather than clamping.
- **flux**: `flux_canvas_cpu_coverage` returns a single-channel alpha-coverage plane (one byte per pixel) — the mask readback coverage caches are baked from. New optional `read_coverage` backend vtable slot; the Vulkan backend leaves it NULL.
- **flux**: `flux_glyph_run_desc` may now carry both an `atlas` and a `host_coverage`; the canvas backend selects the source it can sample instead of rejecting the dual payload. This makes one compiled display list replayable into either backend.
- **flux**: `<flux/sdf.h>` — signed distance fields for the analytic geometry classes (ADR-0118). `flux_sdf_circle`, `flux_sdf_round_rect`, `flux_sdf_ring` and `flux_sdf_coverage` place closed-form distance fields as a peer of the curve kernel: a shape with an exact boundary distance gets exact, resolution-independent coverage instead of being flattened and sampled. The software backend's SDF host port now evaluates the shared primitive, so host and device coverage agree by construction rather than by tolerance; `test_sdf` pins the primitive against the shader's expression. Pure leaf module — no device, no allocation.
- **flux**: The analytic coverage fill reuses a canvas-owned plane instead of allocating one per draw — the per-fill buffer was 8 MB at 1080p and 33 MB at 4K. Measured cost against the tessellation path it replaces, one fill on a 512² CPU canvas: **0.17–0.28× the time on typical UI geometry** (circle, 64- and 256-vertex shapes) and **0.82–0.90× on pathological 512/1024-vertex ones**, i.e. never slower. Both paths are quadratic-ish in vertex count (an active-edge rescan per scanline band vs ear clipping), which is a pre-existing property of the software backend; ADR-0119 records the active-edge-table fix as the follow-up rather than claiming it here.
- **flux**: Gradient path fills also rasterize through analytic coverage. Coverage answers *where* a pixel is painted, so the seam op takes the draw's brush rather than a flat colour, and the CPU backend evaluates a gradient per pixel with the same `frag_gradient` the triangle path uses (a backend that cannot evaluate a brush declines and the draw falls back per draw). Measured on one oblique edge: **117 levels for a solid fill, 88 for a gradient, against 10 for the device's 4× MSAA**. What still tessellates on the CPU is now images, glyph runs, strokes and non-SRC_OVER blends — which is exactly the scope `test_canvas_tess_cache` exercises the cache through.
- **flux**: Solid path fills now rasterize through analytic coverage instead of triangles (ADR-0119 S2). `canvas_fill_path_internal` routes a solid SRC_OVER fill to the backend's optional `submit_cover` op when it has one, so the CPU backend gets continuous per-pixel coverage — 17–65 distinct levels on curved and oblique geometry where a 4× sample count yields five — with no ear clipping, no tessellation-cache traffic and **no stencil attachment**. That last point is a capability gain: an even-odd fill in a no-stencil pass used to be diagnosed and dropped, and now paints correctly, because winding is accumulated from sorted crossings rather than an algebraic area sum. Gradients, images, glyphs and strokes keep the triangle path and the supersample buffer, so nothing is removed in this step. `canvas_consistency` (GPU↔CPU) and the render goldens pass unmodified with the flip active.
- **flux (internal)**: Sub-band exact coverage rasterizer (ADR-0119 S1) — `canvas_coverage_rasterize` computes the exact per-pixel area of the region a fill rule selects, from flattened contours, so coverage is continuous rather than quantised by a sample count. It splits the scanline axis at every edge endpoint and row boundary, sorts crossings at each band's midpoint, accumulates winding, and integrates each span's overlap with each pixel column in closed form. Non-zero and even-odd both work because winding comes from sorted crossings rather than an algebraic area sum, so a self-intersecting contour is painted rather than cancelled. Verified against the independent S0 harness by `test_coverage_raster` (4186 assertions): exact to float precision (≤5e-7) on squares at four grid origins, a 64-gon circle, a half disc and the production flattener's own output, carrying 17–65 distinct coverage levels where a 4× sample count carries five. The seam is landed: an optional `submit_cover` backend op plus a CPU implementation that composites coverage per supersample, with routing gated behind `FLUX_COVERAGE_FILL_ENABLED` (off). Enabling it is stage S2, whose three impacts are measured and listed in ADR-0119.
- **tests**: Coverage acceptance harness (ADR-0119 stage S0) — the independent ground truth every coverage backend will be measured against, deliberately outside libflux so a backend cannot validate itself against its own algorithm. `cov_harness_area` computes exact per-pixel planar area by clipping flattened contours to each pixel and summing signed areas; `cov_harness_supersample` provides the winding-sampled reference; `cov_harness_compare` produces one conformance report. Verified by `test_cover_reference` (60 assertions): the coverage sum equals the geometry's signed area exactly at integer and fractional offsets and with a wound hole; the area and sampled routes converge (mean 0.02 → 0.005); an oblique edge carries **31 coverage levels** where a 4× sample count carries 4; and a self-intersecting contour is **refused** rather than silently mis-reported.
- **flux**: `flux_curve_cover_coverage` evaluates coverage of a tile from the winding of curve strips (supersampled, and named so — it is a reference evaluator, not the analytic area of ADR-0116). It is validated against the closed-form distance field on the same shape: the two routes share no code, and they agree to 0.08 at 16×16 samples and 0.04 at 32×32, monotonically improving. A curved strip yields more than eight distinct coverage levels, beyond the five a 4× sample count can express.
- **flux**: Rotated rounded rectangles, circles and squircles now render through the analytic SDF pipeline instead of falling back to tessellation. The field is evaluated in the shape's own space through the inverse of the transform's linear part, which is exact for any similarity (rotation × uniform scale preserves distance), and the one-pixel coverage ramp is expressed in shape units so it stays exactly one screen pixel at any scale. Shear and anisotropic scale are deliberately excluded — they distort distance — and keep tessellating rather than being drawn with an approximated field. Verified against the tessellated path under rotation and rotation×scale with zero wrong-side pixels.
- **flux**: `FLUX_GEOM_SQUIRCLE` now renders through the analytic SDF pipeline instead of flattening and tessellating, so a continuous-curvature corner gets exact, resolution-independent coverage for the cost of one quad (ADR-0118 INV-SDF-03). Curvature rides the previously-unused `image_src[2]` push slot, so there is no ABI change and no extra pipeline variant. `draw_sdf_rrect` became `draw_sdf_shape` and both the device shader and the software backend evaluate the shared `flux_sdf_squircle`, so host and device agree by construction.
- **flux**: `flux_path_add_squircle` now draws the same corner shape as `flux_sdf_squircle`, closing the schism where the canvas and the Prism materials rendered different squircles for the same `curvature` (ADR-0118 INV-SDF-06). Each corner is two cubics fitted to the field's zero set; the fit is validated by recovering the classically known two-cubic circle constant at curvature 0 (0.2652022 vs 0.265216) and stays within 0.3 % of the corner radius across the family. **Shape change:** the corner radius is now `radius` at every curvature (the arc reshapes in place) rather than growing to `radius·(1 + 0.52c)`.
- **flux**: `flux_sdf_squircle` completes the field set: a rounded rectangle whose corner arc blends a circular arc (`curvature == 0`, which reproduces `flux_sdf_round_rect` bit-for-bit) with an L4 superellipse (`curvature == 1`). The Prism materials now consume this single definition instead of restating it, so the squircle field — like the rounded-rectangle field — has one owner (ADR-0118 INV-SDF-02). Rendered Prism output is unchanged.
- **flux**: The analytic distance field is now defined **once** for GLSL consumers too: `include/flux/shaders/flux_sdf.glsl` is included by the canvas SDF shader and the five Prism materials, replacing eight copies of the same rounded-rectangle expression (ADR-0118). The snippet is declared as a build dependency, so changing it rebuilds the SPIR-V instead of leaving stale copies, and every material's output is numerically identical.
- **flux**: `<flux/curve.h>` — the `flux_curve` analytic curve kernel (ADR-0115). It reduces a cubic to line/quadratic segments with an exact deviation bound (`|E|·1/(6·2√3)`), locates inflections and cusps in closed form, counts segments by Wang's formula, offsets a reduced segment analytically (`flux_curve_seg_offset`) together with the closed-form **retrograde interval** where that offset self-intersects (`flux_curve_seg_offset_retrograde` — a quadratic's curvature numerator is constant, so "the offset exceeds the local radius of curvature" is a quadratic in the parameter), and exposes the coverage primitives (bounds, ray crossings, signed winding, fill rules). Backend-agnostic leaf module — no device, no raster API, no allocation on the hot path; every failure is explicit and writes nothing.

- **tests**: `test_canvas_coverage_ceiling` measures the coverage gap S3 exists to close, rather than leaving it as prose: the same oblique edge renders as **117 distinct coverage levels through the CPU analytic path and 10 through the GPU's 4× MSAA**. The assertion is the INV-COV-02 contract threshold (>16) which the device path cannot meet by construction, so the test fails loudly the day the device gains coverage — S3's completion condition is moving that expectation, not remembering to.

- **docs**: ADR-0120 plans GPU analytic coverage for arbitrary paths (tile binning, prefix-sum winding, per-pixel area integration) and makes two things explicit that were previously implicit: the acceptance instrument is the CPU reference rasterizer plus the independent exact-area harness built in ADR-0119, and a **real-driver CI lane is a prerequisite**, because every failure mode of the plan is device-specific. It also records why the cheaper routes were rejected: per-primitive analytic fragments cannot express holes, self-intersection or arbitrary winding; uploading a CPU-rasterized coverage texture is a bake (ADR-0112's failure mode); and raising MSAA moves the ceiling only linearly (10 measured levels at 4×).

### Fixed

- **flux**: Translucent strokes no longer double-blend where the band overlaps itself. The stroker now clamps the inner-side offset to the local radius of curvature, so a stroke whose half-width exceeds the curve's radius of curvature tiles its region exactly once instead of emitting a self-overlapping band (an r=6 circle at width 20: 204 double-blended pixels → 4, each about one supersample). Opaque strokes are unchanged — the clamp fires only past the curvature limit — and the whole suite, including the icon pixel tests, is unmodified. Covered by the new `test_canvas_stroke_region`, an analytic coverage oracle that renders a translucent stroke against a single-coverage fill reference.
- **lens**: Runtime SVG registration preserves per-shape paint runs when theme-colored shapes combine fill and stroke (`currentColor`), preventing premature whole-icon fill collapse (ADR-0111).
- **lens**: Pixel-snap geometry positions in selectable row and button skins to prevent half-pixel stroke smearing.
- **lens**: Icon origins and stroke widths are resolved in device space (ADR-0112). Command replay snapped the origin to the device grid and the icon branch then re-rounded it in *logical* space, moving the glyph off the grid at fractional scales (1.25/1.5); icons also drew at a sub-1.5 px stroke that never reached full opacity. Both are fixed and covered by centroid tests at scale 1.0/1.25/1.5/2.0.
- **lens**: An icon's vector fallback again honours its paint runs. While masks were being introduced, the fallback collapsed the whole command stream into a single paint, discarding every per-shape colour a runtime SVG declares (the regression ADR-0111 had fixed). Run resolution and geometry emission are now single-sourced (`lensi_icon_run_spans` / `lensi_emit_run_path`), consumed by both the mask bake and the fallback, so the two cannot drift again.
- **lens**: Icons no longer vanish when a device-backed context renders into a device-less canvas (headless snapshot, offscreen export). Mask representation is selected by the consuming canvas rather than by `lens_desc.device`, and every mask keeps its host coverage bytes alongside its R8 image.
- **lens**: An icon with an outline no longer loses its outline colour — body and outline are separate mask layers, blitted outline-first.
- **lens**: Icons no longer allocate path scratch from the per-frame arena, removing the dominant per-frame allocation for icon-heavy UIs.

### Performance

- **flux**: Convex path fills now take an O(n) winding-robust fan
  fast-path in the ear-clip tessellator (`ear_clip_contour`,
  ADR-0113). A strictly-convex CCW contour is fan-triangulated linearly
  instead of paying the O(n²) blocking-vertex scan; measured ~340× /
  ~100× / ~54× on 2048- / 1024- / 512-vertex regular polygons
  (7.05 ms → ~20 µs, 1.06 ms → ~10 µs, 279 µs → ~5 µs per fill). The
  convexity gate sums total exterior turning to separate winding-one
  convex polygons from K-wound self-intersecting stars, so the
  self-intersecting stencil fallback (ADR-0014) is never bypassed.
- **flux**: The ear-clip tessellator's remaining O(n²) full-ring scan is
  gone (ADR-0114). `ear_clip_contour` now scans only an incremental
  non-convex **candidate set** (reflex or collinear vertices — FIST /
  FitzHugh), updated in O(1) per clip, so concave fills with few reflex
  vertices track near-linearly (gear shapes: 3.3–3.8× faster; a
  320-vertex gear 193 µs → 51 µs). The `cross <= 0` candidate test keeps
  the emitted triangle stream byte-identical to the deleted legacy scan
  (verified by a differential harness over convex/combs/stars, plus the
  GPU↔CPU pixel oracle), and contours that exceed the inline scratch
  allocate matching heap scratch rather than falling back to O(n²). No
  ABI, cache-key, or render-plan change.
- **flux**: Path flattening no longer recurses (ADR-0115). The deleted
  `geometry_flatten.c` is replaced by `curve_flatten.c`: each curve is sampled
  at the segment count the `flux_curve` kernel's Wang's formula returns — a
  closed form with a provable deviation bound, no depth cap and no flatness
  search. Screen-space tolerance is preserved (0.25 px) and rendered output is
  unchanged (the GPU↔CPU pixel oracle and the render golden tests pass
  unmodified). Measured against the deleted implementation on the same corpus
  it is faster and emits ~45% fewer points for the same guarantee (a 50px
  circle at 1:1: 65 → 37 points). No public API change;
  `flatten_path_to_contours` keeps its contract.

## [0.0.60] - 2026-10-17

### Fixed

- **flux**: The deferred dma-buf `FOREIGN → graphics-family` acquire transition now recycles its command pool into the graphics-family transient cache (and frees the command buffer) instead of destroying and recreating it on every import. The pool is tagged with its real queue family rather than an unknown one, so the removed `flux_vk_upload_pending_park` entry point no longer forces a per-import `vkDestroyCommandPool` + `vkCreateCommandPool`.

## [0.0.59] - 2026-10-16

### Added

- **flux**: `flux_frame_abandon` — release a submitted frame-slot borrow without presenting or advancing the offscreen ring slot, so a deferred or rejected external KMS flip reuses the same free backbuffer on retry (ADR-0110).
- **flux-rs**: `SubmittedFrame::abandon` and a `Drop` implementation that releases an unpresented frame deterministically.

### Fixed

- **flux**: Offscreen export semaphores are recreated on the next `begin_frame` after an abandoned external flip, so `vkQueueSubmit2` never starts from an already-signalled binary semaphore (ADR-0110).
- **flux**: The backdrop effect clamps every sampling tap to the captured region extent, eliminating the bright seam where a sub-region glass capture wrapped neighbouring output content into its edge (ADR-0110).
- **tests**: `test_helpers_make_validation_dmabuf_device` provides a validation-enabled device with the dma-buf external-memory features, the only configuration in which a silently-tolerated dma-buf ownership defect is observable.

## [0.0.58] - 2026-10-15

### Added

- **lens, flux, glyph**: Command-level premultiplied opacity modulation, scissor-bounded Vulkan offscreen layer passes, and batched GPU glyph runs (ADR-0109).
- **lens-rs**: Exposed `NodeBuilder::opacity` API for node-level opacity control.

## [0.0.57] - 2026-10-14

## [0.0.56] - 2026-10-14

### Added

- **transit**: `transit_spring_advance_substep` bounded sub-stepping integration for harmonic springs (ADR-0108), ensuring continuous physical trajectory and velocity integration under irregular frame delivery.
- **transit-rs**: `Spring::advance_substep` binding and test coverage.
- **flux**: `flux_bucket_extent` 128-pixel extent bucketing in `<flux/math.h>` to prevent dynamic size sweeps from thrashing render-target allocations.
- **flux-rs**: `flux::bucket_extent` helper.

## [0.0.55] - 2026-10-09

### Added

- **iris**: `iris_event` and the pre-fold `iris_app_opts.on_event` interception seam (ADR-0107) — hosts can observe, drop, or rewrite native input before it folds into `lens_input`. Wired across the Wayland, Win32, and Cocoa backends (pointer, scroll, keyboard, modifiers, text/IME, touch, pen, drag-and-drop, and lifecycle events).
- **tooling**: `actionlint` gate (`ci.yml` `workflow-lint` job) so a malformed workflow file fails the pull request instead of silently disabling every job it contains.

### Fixed

- **tooling**: Repaired `.github/workflows/ci-cross.yml` — a malformed `runs-on`/`env` line made the file invalid YAML, so GitHub rejected the entire cross-platform workflow and silently disabled every cross-platform gate (native Windows, macOS/Cocoa, and the `zig-win32-check` compile job).

## [0.0.54] - 2026-10-02

### Added

- **transit**: `transit_smoothstep` cubic Hermite interpolation easing function.
- **transit-rs**: `smoothstep` wrapper and smoke tests.

### Fixed

- **iris**: Wayland repeat timer cancellation on redundant compositor modifier snapshots; explicit default repeat rate and delay initialization.

## [0.0.53] - 2026-09-28

### Changed

- **transit** (breaking, pre-1.0): every advance entry point now takes an
  explicit `reduced_motion` flag — `transit_approach`, `transit_decay`,
  `transit_hysteresis_step`, and `transit_smoother_step`. When set, the
  primitive resolves to its end state in a single step (mirroring the
  existing `transit_spring_snap_to`), so a caller never hand-rolls the
  reduced-motion rule per primitive.
- **transit-rs**: mirrors the flag on `approach`, `decay`, and the
  `Smoother`/`Hysteresis` `step` methods; adds `Default` for `Spring`,
  `Smoother`, and `Hysteresis`, `SpringParams::new`, and `dt_clamp`.

### Fixed

- **build**: `glyph` and `vista` `.pc` files now require
  `flux >= 0.0.53` instead of an unversioned `flux`, so a partially
  upgraded install fails at `pkg-config` time rather than linking against a
  newer `libflux` than the headers were built for.

## [0.0.51] - 2026-09-27

### Added
- **lens**: Flow wrap and in-tree stack layout subsystems and semantic surface tokens (ADR-0105).
  - Added multi-line flow wrapping container: `lens_wrap_begin` / `lens_wrap_end` and `lens_layout_opts.wrap` with configurable `row_gap`.
  - Added in-tree stack layering container: `lens_stack_begin` / `lens_stack_end` for composite cards, badges, and overlays.
  - Added orthogonal `align` (horizontal) and `cross` (vertical) alignment hints to base `lens_box`.
  - Established first-class semantic surface design tokens: `color_surface`, `color_surface_sunken`, `color_surface_elevated` in `lens_theme` with automatic normalization.
  - Added `lens_theme_classic(bool dark)` preset for 1px wireframe desktop style fallback.
- **lens-rs**: Added `f.wrap()` and `f.stack()` fluent container builders, `StackBuilder`, `LayoutOpts.wrap`/`row_gap`, `Theme::surface()`, `Theme::surface_sunken()`, `Theme::surface_elevated()`, and `Theme::classic(dark)`.

### Changed
- **lens**: Established minimalist borderless baseline by default (`border_width = 0.0f` across default light/dark themes).
- **lens**: Replaced legacy wireframe hacks in `TextEdit`, `Checkbox`, `Segmented`, and `Slider` tracks with direct bindings to `color_surface_sunken`.
- **lens**: Fixed replay engine bug where `border_width <= 0.0f` fell back to `1.0f`.

## [0.0.50] - 2026-09-27

### Added
- **lens**: Unified orthogonal 2D grid and 1D flex layout subsystem (ADR-0104).
  - Added multi-column and multi-row spans (`col_span`, `row_span`) and explicit grid coordinates (`grid_col`, `grid_row`) to the base `lens_box` model.
  - Added immediate-mode procedural layout modifiers: `lens_col_span`, `lens_row_span`, and `lens_grid_at`.
  - Upgraded `lens_grid_opts` with uniform `row_height` specification, horizontal (`align`) and vertical (`cross`) cell alignment, and panel container styling (`bg`, `radius`, `border`, `border_width`).
  - Implemented 2D grid placement algorithm in `grid.c` supporting dense automatic packing (Bento Grids), explicit cell placement, and multi-span deficit distribution with zero dynamic heap allocations.
  - Extracted 1D flexbox layout engine into dedicated symmetric `flex.c`, decoupling `solve.c` into a pure two-pass coordinator.
  - Added full composability and arbitrary depth nesting between 1D Flex (Row/Column) and 2D Grid containers.
- **lens-rs**: Added `GridBuilder` and `f.grid(columns)` with `.col_span()`, `.row_span()`, `.grid_at()`, `.align()`, `.cross()`, and complete fluent container chaining.

## [0.0.49] - 2026-09-27

### Changed
- **iris**: Platform-agnostic accessibility bridge, asynchronous transport, and lazy activation (ADR-0103).
  - Eliminated synchronous blocking D-Bus calls on window startup, avoiding main-thread freezes.
  - Gated accessibility connection on desktop session state (`ScreenReaderEnabled` / `IsEnabled`) with inert zero-cost degradation when inactive.
  - Replaced subshell `popen` in `a11y_prefs_linux.c` with direct in-memory Portal Settings D-Bus queries.
  - Removed duplicate per-frame `iris_a11y_update` across Wayland, Win32, and Cocoa backends.
  - Purged platform-specific AT-SPI/D-Bus details from public `<iris/a11y.h>` contract.

## [0.0.48] - 2026-09-23

### Added

- **prism**: Uncompromised dielectric optics and sub-pixel Contact Ambient Occlusion (CAO) (ADR-0102). Liquid glass is modeled as pure dielectric optical medium ($\text{IOR} \approx 1.52$), replacing monolithic smoke plate darkening with volumetric absorption along optical thickness. Added `contact_ao` (sub-pixel contact boundary crease) and `ambient_fresnel` (360-degree isotropic environmental Fresnel sheen).
- **prism**: Theme-adaptive contact rims in `acrylic.comp` and `mica.comp` that transition smoothly between specular white highlights in Dark mode and dark slate contact strokes (`0x181F2E`) in Light mode.
- **lens**: Added `contact_ao` and `ambient_fresnel` to `lens_material_recipe`. `lens_theme_for_material` now equips Light theme surfaces with subtle dark slate contact borders.

### Removed

- **prism**: Completely eliminated `plate_polarity` and `backdrop_energy` from `prism_liquid_glass_group` and `prism_liquid_glass_desc`. Liquid Glass does not pretend to have an opaque plate.
- **prism-rs**: Removed `plate_polarity` and `backdrop_energy` from Rust bindings `LiquidGlassGroup` and `LiquidGlassParams`.

## [0.0.47] - 2026-09-23

### Fixed

- **flux-scene-graph**: `sg_update_worlds` propagated world matrices by iterating the whole node array `node_count` times to converge a glTF node tree that is not topologically sorted — O(n²) matrix multiplies on every animated frame (skin-palette and camera updates included). A skinned VRM avatar (117 nodes) cost ~0.11 ms per pose and grew quadratically with rig size (600 nodes: ~5.4 ms). Nodes are now walked in one parents-before-children order, computed once from the immutable parent links (roots derived from the links, so the animation retargeter's root-less scratch scene works too) and reused every frame; the pathological all-reversed order folds in one pass. A missing/out-of-range/self parent folds as a root and an allocation failure falls back to the previous convergence loop, so malformed input stays correct and in-bounds. 117-node pose update ≈20× faster; the gain scales with node count (≈65× at 600 nodes).

## [0.0.46] - 2026-09-19

### Added

- **lens**: Tab strip drag-to-reorder (ADR-0086 parity): 14px drag threshold, hover-predicted insertion slot, and `LENS_TAB_ACTION_MOVE` emitted in post-removal coordinates; `pressed_on_tab` flag lets CSD hosts suppress window dragging on tab press. Headless `test_tab_strip` C test (42 checks).

## [0.0.45] - 2026-09-19

### Added

- **flux / prism**: Formalized physical sampling governor and bounded material dispatch architecture (ADR-0101). Codified physical Shannon-Nyquist bandwidth governor, sampling tap budgets, and bounded footprints.
- **lens**: Added `lens_theme_for_material` to synthesize material-adapted, translucent vibrant themes for UI components resting on top of physical materials (Liquid Glass, Acrylic, Mica, Frosted Glass) (ADR-0101).

### Fixed

- **prism(shaders)**: 3D Meniscus dual-rim lighting and G2 metric gradient normalization for Liquid Glass (ADR-0100). Restored unbroken specular highlights across all 4 corners and closed capsule arcs ($1.30:1$ sweet-spot ratio); eliminated ghost focus field artifacts on hero glass plates.
- **prism(shaders)**: Fixed hollow-shell shadow discontinuity across Mica, Acrylic, and Frosted compute shaders, curing misaligned ghost card outlines.
- **showcase**: Optimized `material_gallery` with circular theme toggle, left control sidebar, material-styled tab buttons, 4-up grid symmetry with unified monolithic Mica tile, and dynamic background switcher.

## [0.0.44] - 2026-09-18

### Added

- **iris / lens**: Desktop platform integration — extended function keys (F1–F24), programmatic focus activation (`iris_window_request_focus`), and MIME-typed clipboard interop across Cocoa, Wayland, and Win32 platforms (ADR-0099).
- **docs**: Added Value-Semantic Rendering (VSR) architectural explanation and data-flow model (`docs/explanation/rendering-model.md`).

## [0.0.43] - 2026-09-16

### Added

- **prism**: Added Mica foundation material (`prism_mica_pipeline`, compute shader) for wallpaper-anchored translucent surfaces (ADR-0096).
- **tooling**: Added unified verification gate `tools/check-all.sh` combining formatting, material boundaries, version lockstep, purity, symbol freshness, and documentation governance (ADR-0098).
- **governance**: Upgraded documentation governance standard to Protocol v5.1.0 (Clean-Break Architecture with 4D Semantic Tensor Core and pluggable vertical domain profiles). Integrated `tools/verify.sh` and `tools/check-docs-governance.sh` into CI validation.
- **examples**: Added canonical examples: `hello_window` (Iris), `material_gallery` (Showcase), and `motion_spring` (Anim) (ADR-0097).

### Changed

- **flux**: Converged public C contracts and safe Rust bindings with strict parameter lifetime semantics and error handling (ADR-0095).
- **lens / iris**: Publish owned scene snapshots and activate the exact snapshot after successful presentation. Input, scrollbar hit geometry, accessibility and repaint baselines follow the activated snapshot. Failed recording or submission does not publish a partial frame.
- **flux**: Retain immutable child lists with isolated state and bounded nesting and expanded execution. Crop captured host glyph coverage to the sampled region. Track referenced samplers and display lists in frame retirement queues so in-flight execution holds ownership through fence retirement.
- **flux-text**: Replace `flux_text_draw_to_encoder` with fallible `flux_text_record`; failures poison the recorder.

### Removed

- **lens**: Remove `lens_render`, `lens_draw_list`, `lens_compile_draw_list`, `lens_draw_list_submit` and `lens_notify_presented`. Use snapshot creation, submission and activation.
- **flux**: Remove native-memory DisplayList serialization and `flux_encoder_append_display_list`. Use `flux_encoder_draw_display_list` for shared child composition.
- **examples / crates**: Pruned legacy demos (`filament_plume`, `julia_morph`, `liquid_glass_study`, `particles_terrain`, `ripple_field`, `hello_triangle`, `iris/forms`, `iris/hello_app`, `iris/minimal`) and retired independent crate workspaces (ADR-0097).

### Corrected

- The 0.0.42 architecture completion claims were corrected with active tracking in [implementation status](docs/dev/architecture-implementation-status.md).

## [0.0.42] - 2026-09-14

### Added

- **flux**: Implemented clean-break DisplayList architecture with relocatable command capture, private command storage, and independent refcounted lifecycle (`flux_encoder_create`, `flux_encoder_finish`, `flux_display_list_retain`, `flux_display_list_release`) (ADR-0089 / ADR-0090).
- **flux**: Implemented orthogonal `flux_geometry` $\times$ `flux_brush` drawing model with G2-continuous squircle curvature, independent rounded image clips, and brush opacity modulation (`flux_canvas_draw_geometry`) (ADR-0091).
- **flux**: Added native Vulkan backend `save_layer` and `restore_layer` with isolated dynamic rendering passes, intermediate linear pooling, and opacity composite blitting without double-blend artifacts (ADR-0091 / ADR-0092).
- **flux**: Added production-grade binary serialization protocol for DisplayList (`flux_display_list_serialize`, `flux_display_list_deserialize`) with versioning, Adler-32 checksums, and fuzzing-grade float/bounds validation (ADR-0090).
- **flux**: Added DisplayList slice splicing (`flux_encoder_append_display_list`) with automatic GPU resource retention.
- **flux**: Added RenderPlan execution diagnostics (`flux_canvas_get_plan_stats`) tracking pass counts, peak layer depth, and transient aliasing memory savings (ADR-0089 / ADR-0092).
- **lens**: Added decoupled scene snapshots and presentation generations (`lens_snapshot_create`, `lens_snapshot_generation`, `lens_snapshot_submit`, `lens_generation`, `lens_notify_presented`, `lens_last_presented_generation`) (ADR-0094).
- **lens**: Added node-level DisplayList slice caching and incremental diffing for clean subtrees in `lens_compile_draw_list` (ADR-0094).
- **iris**: Integrated presentation handshake (`lens_notify_presented`) across Wayland, Win32, and Cocoa loops upon successful frame presentation (ADR-0084 / ADR-0094).
- **flux-rs**: Added `DisplayList` and `Encoder` safe bindings with consuming `finish(self)` and sealed `AsTarget` trait (ADR-0093).

### Changed

- **flux**: Enforced runtime exclusive target lease in `flux_canvas_begin` (`FLUX_ERROR_INVALID_STATE` on overlapping canvas bindings) and prevented concurrent CPU readback while recording (ADR-0093).
- **flux**: Rewrote `<flux/canvas_helpers.h>` convenience functions to exclusively construct `flux_geometry` $\times$ `flux_brush` and route to `flux_canvas_draw_geometry`.
- **flux-rs**: Removed `Canvas::begin` and `Canvas::begin_target` bypasses, enforcing `CanvasSession` with exclusive `&mut Target` borrow and `Frame::target(&mut self)`.

### Removed

- **flux**: Physically removed legacy `flux_shape`, `flux_shape_kind`, `flux_shape_*` helpers, and `flux_canvas_draw`.
- **workspace**: Retired and removed independent Rust planner `crates/flux-composition-graph` per ADR-0089.

## [0.0.41] - 2026-09-12

### Added

- **lens**: Added grid layout support (`lens_grid_begin`, `lens_grid_end`), `lens_space_between`, and `lens_fit`.
- **flux**: Added shape error validation, transform checks, and unified image draw support in `flux_canvas_draw`.
- **flux**: Added `flux_material_release_deferred` for retire-queued material pipeline destruction.
- **flux-text**: Added `FLUX_TEXT_VERSION_NUMBER`, `flux_text_version`, `flux_text_version_number`, and `flux_text_version_check` accessors for stack-wide version lockstep.

### Changed

- **lens**: Implemented O(1) store live-list unlink and backward-shift erasure on slot deletion.
- **flux-rs**: Enforced path arena lifetime via `'arena` parameter, made `read_pixels` return an owned `Vec<u8>`, and updated `Material::drop` to use deferred release.
- **lens-rs**: Scoped `Frame<'frame>` to prevent cross-frame handle leakage and added drop guard for `lens_end`.

### Fixed

- **flux-text**: Fixed CJK full-width bracket compression pen width calculation so trailing extents correctly reflect the compacted line.
- **iris-rs**: Fixed lifetime parameters on `Frame<'_>` closures and avoided interactive dialog hangs during test runs.
- **lens**: Hardened `test_tooltip` with CPU canvas rasterization and pixel assertions.

## [0.0.40] - 2026-09-12

### Changed

- **lens**: Increased drag threshold from 4px to 14px to prevent accidental drag initiation during clicks.
- **iris**: Synchronized accumulator cursor position on Wayland drag enter/motion events, and cleanly reset pointer state on drag cleanup.

### Added — Rust bindings

- **lens-rs**: Added `Ui::deliver_drop`, `Frame::dnd_source`, and `Frame::dnd_drop_target` bindings with `DndDropInfo`.
- **iris-rs**: Re-exported `DndDropInfo` from `lens`.

## [0.0.39] - 2026-09-12

### Added

- **lens**: `lens_consume_key` API to mark input keys as consumed, preventing bubbling and tab navigation for handled keys.
- **lens**: `lens_textedit_get_caret` and `lens_textedit_get_selection` APIs to inspect textedit caret position and selection range.

### Changed

- **lens**: Enhanced textedit navigation and selection with word boundary jumping, multi-line navigation, and UTF-8 boundary handling.

## [0.0.38] - 2026-09-12

### Added

- **prism**: Squircle `curvature` blend factor parameter on `prism_liquid_glass_group`, `prism_liquid_glass_desc`, and `prism_backdrop_layer_desc` (along with safe Rust bindings).

### Changed

- **prism**: Scale deep interior frost for high frost strengths (`frost_strength > 1.0`) in liquid glass compute shader.

## [0.0.37] - 2026-09-10

### Added

- **flux-scene-graph**: Device-free GLB parse seam (`flux_sg_parse_glb`, `flux_sg_scene_data_build`, `_free`, `_primitive_count`, `_bounds`); `flux_sg_load_glb` is now their parse+build composition.
- **api**: Every library exposes the unified `*_version` / `*_version_number` / `*_version_check` / `*_version_string` accessors, all derived from the header macros.
- **prism**: `prism_liquid_glass_max_shapes()` reports the caller-owned shape-array capacity.
- **lens**: Borrowed-string registry (ADR-0084) aborts with a diagnostic when a stack-temporary string is passed to a widget.

### Changed

- **prism** (breaking, pre-1.0): `prism_liquid_glass_group.shapes` is now a caller-owned borrowed array (`const prism_liquid_glass_shape *`) instead of the inline `shapes[2]`; the shader slot ceiling is one validated `LIQUID_GLASS_MAX_SHAPES` constant.

### Fixed

- **flux-text**: Leading combining marks no longer produce negative measured width or inverted selection rects.
- **flux-scene-graph**: Clamp chunk-header walking in `sg_glb_parse` to avoid an out-of-bounds read on a zero-length container.
- **iris**: Unpublish `g_active_pl` and `tablet_host_bridge.user` on the `app_wayland` early-return path; fix a text-atlas use-after-free under ASan.

## [0.0.36] - 2026-09-05

### Fixed

- **prism**: Decouple backdrop layer glass sampling with a dedicated scratch buffer to eliminate in-place read/write race hazards, and skip the frost pass when frost count is zero.

## [0.0.35] - 2026-09-05

### Fixed

- **prism**: Clamp liquid glass rim width on small bodies to maintain flat centers, and suppress excessive dark backdrop tinting under smoke plates.

## [0.0.34] - 2026-09-05

### Added

- **lens**: Added `Frame::textfield_password` safe Rust binding for masked password entry.

## [0.0.33] - 2026-09-05

### Added

- **lens**: Introduce patterns layer, declarative view tree, and fine-grained reactivity (`SplitOpts`, `TabStrip`, `SegmentedControl`, `virtual_grid_calc`).
- **iris**: Introduce `iris_window_start_move` for interactive CSD window dragging over Wayland/CSD.
- **iris/lens**: Cross-platform drag and drop subsystem with native OLE/COM and Cocoa backends (ADR-0086), exposing safe DnD API and `Capability::DragSource`.

### Fixed

- **lens**: Optical baseline centering, full caret span, concentric pill padding, text-input-v3 IME preedit, and SVG arc tangent derivative signs.

## [0.0.32] - 2026-08-30

### Fixed

- **lens**: Ensure box model orthogonality and layout constraints consistency across Rust bindings.

## [0.0.31] - 2026-08-29

### Changed — Box Model Orthogonality, Legacy Layout Elimination, and Native C23 SVG Engine

- **lens**:
  - **ADR-0085**: Streamlined `lens_layout_opts` by completely eliminating redundant top-level `min_width`, `max_width`, `min_height`, and `max_height` fields; all geometry, constraints, identity, and per-call styles are exclusively sourced from `opts.box`.
  - **C23 Compile-Time Contracts**: Enforced static assertions (`static_assert(offsetof(..., box) == 0)`) across all 14 component and container descriptor structs to guarantee structural subtyping in memory.
  - **Native C23 SVG Icon Engine**: Completely removed third-party vendored dependencies (`nanosvg`) from `libs/lens/src/vendor/`. Implemented a focused, lightweight native C23 SVG parser (`icon_svg.c` / `icon_svg.h`) supporting W3C path commands, curves, elliptical arcs, shapes, style inheritance, native `currentColor` mapping, and automatic color run merging.
  - **C23 Standard Attributes**: Annotated query and life-cycle APIs with `LENS_NODISCARD` (`[[nodiscard]]`).

- **bindings**:
  - `lens-rs`: Aligned `LayoutOpts` raw FFI translation with the unified `lens_box` geometry model.


### Changed — Minimal Orthogonal Component Architecture & Full C23 Standard Baseline

A comprehensive, zero-baggage architectural overhaul across `flux`, `lens`, and `iris` implementing minimal orthogonal primitives, the Single Opts Descriptor paradigm, and full C23 modern language standards (ADR-0082, ADR-0083, ADR-0084).

- **lens**:
  - `lens_widget_kind` pruned from 22 kinds to 9 strictly orthogonal primitives: `LABEL`, `ICON`, `IMAGE`, `SEPARATOR`, `BUTTON`, `CHECKBOX`, `SELECTABLE`, `SLIDER`, `TEXTEDIT`.
  - Merged `textfield` and `textarea` into a single, unified `lens_textedit` widget with multiline support.
  - Merged `switch` and `radio` into `lens_checkbox` with `.appearance` styling (`BOX`, `SWITCH`, `RADIO`).
  - Merged `primary`, `subtle`, `link`, `icon_button`, `image_button` into `lens_button` with `.variant` styling.
  - Eliminated dual-tier APIs (`_ex`) and parameter-derived suffixes (`_wrapped`, `_vertical`, etc.) across all components; every component now exports a single canonical `const lens_<widget>_opts *opts` entry point returning `lens_response`.
  - Removed compound widgets (`table`, `tabs`, `menu`, `menubar`, `dropdown`, `collapsing`, `tree`, `split`, `modal`) from the core micro-kernel into composable userland patterns.
  - Established a strict 4-layer physical separation: Overlay (`Place`), Viewport (`Scroll`), Layout (`Row`/`Column`/`Grid`), and Data Atoms.

- **flux**:
  - Unified 15+ specialized draw functions into a single orthogonal `flux_canvas_draw(canvas, const flux_shape *shape, const flux_paint *paint)` drawing primitive.
  - Introduced `flux_shape` covering `RECT`, `RRECT`, `CIRCLE`, `LINE`, `PATH`, `IMAGE`, and `GLYPHS`.

- **iris**:
  - Implemented the tripartite architecture: Physical Window/Lifecycle $\perp$ Pure Event Pump $\perp$ Modular Host Service Bridges.
  - Unified application launch into `[[nodiscard]] IRIS_API int iris_app_run(const iris_app_opts *opts)`.

- **governance**:
  - Upgraded meta-governance protocol in `docs-governance` to support top-level `docs/governance/`.
  - Established `docs/governance/index.md`, `docs/governance/api-design-guidelines.md`, and domain-specific governance specifications.
  - Published `ADR-0082`, `ADR-0083`, `ADR-0084`.

- **rust bindings**:
  - Synchronized `bindings/lens-rs` with the new orthogonal C23 single-descriptor API and removed obsolete wrapper glue.

### Changed — public API surface cleanup (all libraries)

Dead and superseded public symbols were removed outright (pre-1.0, no
remaining callers):

- **flux**: removed `flux_canvas_begin` / `flux_canvas_end` /
  `flux_canvas_end_checked` (GPU-spelled compatibility wrappers; use the
  backend-agnostic `flux_canvas_begin_frame` / `flux_canvas_end_frame` /
  `flux_canvas_end_frame_checked`) and the unused
  `flux_canvas_draw_image_coverage` / `flux_canvas_draw_image_coverage_sub`
  (the glyph-run atlas path is the supported R8-coverage route).
- **lens**: `lens_label_compact_ex` gained the `weight` parameter (it
  subsumes the zero-caller `lens_label_compact_ex2`); the zero-caller
  `lens_label_wrapped_ex` was removed (`lens_label_wrapped` with the
  cascade-resolved size remains). `lens_icon_table` left the installed
  headers (it is internal; `lens_icon_info()` is the public read access).
  `lens_version_string()` now derives from the `LENS_VERSION_*` macros
  instead of a hardcoded literal.
- **iris**: removed the zero-caller `iris_a11y_unique_name()`.
- **prism**: gained `PRISM_VERSION_*` macros and `prism_version_string()`
  (macro-derived), closing the versioning gap against lens/iris/flux.
- **deprecation machinery**: `FLUX_DEPRECATED` moved from canvas.h to
  core.h (single definition); `LENS_DEPRECATED`, `IRIS_DEPRECATED`,
  `PRISM_DEPRECATED` added to their export headers. Docs
  (`docs/reference/api.md`) now state the removal policy.

### Changed — Rust bindings

- The `-sys` crates no longer duplicate foreign types: `lens-sys`,
  `iris-sys`, `flux-text-sys`, and `flux-scene-graph-sys` blocklist the
  seam types they borrow and re-export them from `flux-sys`/`lens-sys`
  (the pattern prism-sys already used), so one Rust definition of each
  handle exists per process.
- `flux::Canvas` now wraps `end_frame` / `end_frame_checked` (the
  deprecated `begin`/`end`/`end_checked` wrappers are gone) and gains
  `new_cpu_aa`. `flux::Format` is an idiomatic enum instead of a raw
  bindgen re-export. `flux_text::Error` / `flux_scene_graph::Error` are
  re-exports of `flux::Error` (one error type for one `flux_result`).
- `iris::PaintHost` / `StartHost` expose typed `flux::Canvas` /
  `flux::Device` / `Ui` borrows instead of `*mut c_void`. `lens::Ui`
  gains `borrow_raw`. `prism::version()` added.
- Every `-sys` build.rs now enforces `atleast_version("0.0.29")`, and the
  stale `>= 0.1.0` / `>= 0.0.13` constraint comments were corrected.
- `flux-composition-graph` and `flux-text-layout` moved from
  `bindings/flux-rs/crates/` to the top-level `crates/` workspace: they
  are pure-Rust layers above the bindings, not bindings themselves.

### Added — Rust bindings (completeness round)

- `flux::version()` / `version_number()` / `version_check()` — flux was
  the only library whose Rust wrapper lacked the version trio lens/iris/
  prism already had.
- prism crate rustdoc coverage completed (19 pub fns, was 2 documented);
  flux/iris gap items documented; all `cargo doc` warnings across the
  four workspaces are now zero (fixed stale links left over from the
  begin/end removal).

### Changed — documentation maintenance

- `docs/reference/symbols.md` is now **generated** from the installed
  headers by `tools/gen_symbols.py`; a `symbols.md freshness` CI step
  fails on drift. It had rotted as hand-maintained lists do (removed
  symbols lingered, new symbols missing). The maintenance contract is
  documented in `docs/dev/documentation/common-docs.md`: regenerate in
  the same commit that changes a public signature; an empty Description
  cell means the header lacks a doc comment — fix the header, not the
  table.

### Added — iris (all backends)

- **`iris_request_frame_skip_render()` — zero-render skip that keeps the
  active cadence.** Hosts streaming content at a media cadence (a 30 fps
  visualizer on a 60/144 Hz display) had no way to express "skip rendering
  this frame but keep scheduling at the active rate":
  `iris_paint_mark_static()` decays the pacing toward the ~4 Hz idle tick,
  and omitting `iris_request_animation_frame` tears the stream apart. The
  new per-frame declaration suppresses only this frame's begin → clear →
  paint → present; an accompanying animation request re-arms the active
  deadline. Implemented identically across the Wayland, Win32, and Cocoa
  backends: input, resize/scale changes, lens chrome damage, and
  not-yet-presented surfaces always force a real paint regardless of the
  declaration. Rust binding: `iris::request_frame_skip_render()`.

### Fixed — flux resource lifetime and release validation

- Sampled images are retained until the recording frame slot is recycled,
  preventing glyph-atlas replacement from releasing an image still referenced
  by submitted GPU work.
- The deferred-resource hard limit now performs a true idle drain even when
  retire records are deliberately tagged one serial beyond the last submitted
  batch, keeping the retire queue bounded without relying on incidental upload
  submissions.
- The symbol-table generator once again parses adjacent trailing comments, and
  the repository format gate is clean across the C headers, sources, tests, and
  Rust bindings.
- GPU lifetime tests now isolate frame-slot retains and serial-watermark
  behaviour, while the backdrop probe tolerates the expected Gaussian-tail
  variance between Lavapipe and hardware drivers.

## [0.0.28] - 2026-08-25

### Added — prism (material library, ADR-0079)

- **`prism_backdrop_layer`** and shader **`backdrop_frost.comp`**: layered
  backdrop compositor that writes a frosted sheet and evaluates analytic
  liquid-glass bodies against the frosted layer in a single compute dispatch.
  The glass refracts the frost underneath rather than bypassing it into the
  sharp background.
- **`prism_frosted`** and **`prism_acrylic`**: standard standalone material
  implementations with uniform structures and dedicated shaders
  (`frosted.comp`, `acrylic.comp`).
- Rust bindings for backdrop layer, frosted, and acrylic materials in `prism`.

### Fixed — lens (widgets)

- **Table row click coordinate when scrolled.** `lens_table` row hit testing
  now correctly computes the body-relative cursor position before applying
  scroll offset, ensuring rows can be accurately clicked after scrolling.

## [0.0.27] - 2026-08-24

### Fixed — flux-text (glyph atlas)

- **`atlas_clear` no longer leaks page 0's image.** The retire loop
  guarded its release with `p > 0`, but page 0's image is recreated
  immediately after the loop — its old image is exactly as retired as
  the auxiliary pages'. Every clear leaked one 16 MiB dedicated
  `VkDeviceMemory` that never reached the retire queue, so long sessions
  with recurring glyph churn (browsers, CJK input) grew RSS without
  bound. Integration test `text_atlas_leak` forces repeated clears with
  distinct glyph working sets on a real GPU canvas and asserts live
  allocations return to baseline once the retire queue drains.

### Added — anim (new sibling library, ADR-0077)

- **`libanim`** (`-Danim=true`, on by default): the shared motion vocabulary
  as pure math on caller-owned state — closed-form analytic spring
  (non-divergent by construction for any accepted `dt`), exponential
  approach/decay, the standard easing curves, a dead-band + dwell
  **hysteresis latch** for binary decisions fed by noisy measurements, and a
  **motion-adaptive smoother** for temporally lagged continuous signals. No
  clock, no timeline, no allocation; `dt` is a parameter clamped once at the
  boundary to `[0, 1/30]` s, and `reduced_motion` resolves every primitive in
  one step. Property tests pin boundedness under adversarial `dt`, energy
  monotonicity, and endpoint/clamp behaviour (`tests/anim/test_anim.c`).
  Consumers stop copying integrators out of the showcase recipes.

### Added — lens (ghost replay, ADR-0078)

- **`lens_set_ghost(ui, subtree_root, alpha)`**: the leave-animation render
  surface ADR-0038 deferred. Pinning a live subtree arms capture; at its last
  live `lens_end` the subtree's draw commands and geometry are deep-copied
  out of the per-frame arena, and each subsequent `lens_set_ghost` call
  repaints the frozen snapshot at `alpha` through the same command emitter
  and ADR-0068 colour bake the live tree uses (byte-identical to fading the
  same subtree with `lens_set_opacity` — pinned by test). Hosts delete their
  keep-building-dead-content scaffolding: an exit animation is now
  `lens_set_ghost(ui, id, ease(1 - t))`. Snapshots are bounded (16
  concurrent, 64-frame unrefreshed lifetime), never hit-test/focus/a11y,
  and never create canvas display-list records.
- **`LENS_SKIN_SCRATCH_FLOATS`**: the inline scratch size is now a named
  public constant; the header documents the graduation path
  (`lens_skin_scratch` → `lens_node_state`) instead of leaving "more than
  one spring" callers to invent an external hashtable.

### Docs

- `docs/reference/prism.md`: the backdrop-stats caller example now shows the
  correct de-jitter consumers for the 3-frame-stale read — a hysteresis
  latch (dead band + dwell) for the binary `plate_polarity` and a
  motion-adaptive smoother for `backdrop_energy` — replacing the bare
  threshold that oscillated at every bright/dark boundary crossing.


### Added — flux (image upload)

- **`flux_image_update_region_strided`**: the update-region upload for
  source buffers whose rows are wider than the uploaded region — row `i`
  starts at `i * row_bytes`. The same validation contract as the packed
  entry point, with the minimum size derived from the stride
  (`(height - 1) * row_bytes + width * bpp`; larger buffers accepted).
  Rows are repacked internally into the tightly packed staging copy, so
  callers no longer upload row-by-row just to express a stride.
- **`flux_image_update_region_premultiply`**: takes straight
  (non-premultiplied) RGBA8 and premultiplies during the upload using the
  exact integer math of `flux_color_rgba_premul` — `(c * a + 127) / 255`
  with the `a == 255` / `a == 0` fast paths — so uploaded texels are
  bit-identical to that function's output. Also accepts a row stride.
  This closes the seam where every canvas-fed client had to replicate the
  premultiply convention client-side (and pin it with parity tests):
  straight-alpha sources now name their semantics at the upload call.
  Integration test `image_update_strided` verifies both: stride repack
  offsets and premultiply parity against `flux_color_rgba_premul` over
  all alpha buckets, read back through an offscreen NEAREST blit.

### Added — lens (icons)

- **`lens_icon_run` / `lens_icon_desc.runs`** (ADR-0076): per-shape paint
  runs for runtime-registered SVG icons. `lens_icon_register_svg` now
  records one run per source shape with its explicit fill/stroke colour
  (straight 0xRRGGBBAA; gradients degrade to the first stop) and mode,
  and replay paints one flux paint per run — runtime icons can finally
  be multicoloured or solid-filled instead of theme-stroke-only.
  Shapes painted `currentColor` (or with no explicit colour) record
  `color == 0`, "follow the theme"; an icon whose every shape is
  theme-coloured collapses to `runs == NULL` and replays byte-identically
  to a built-in. Built-in icons are unchanged (`runs == NULL` everywhere).
  Test: `tests/lens/test_icon_runtime_runs.c`.

### Added — iris (input)

- **`iris_scroll_accum`** (platform_input.h): the shared, sign-pinned
  scroll accumulator both channels flow through. Documents and tests the
  direction contract — platform events arrive positive = physical
  wheel-down/finger-down, lens consumes the opposite on BOTH channels —
  and performs that single inversion at the platform boundary. The
  Wayland backend now routes through it (one implementation instead of a
  private copy), and `test_platform_input.c` pins the signs for
  vertical/horizontal × step/pixel × up/down.

### Fixed — bindings (all `-rs` workspaces)

- **rpath metadata is now published unconditionally and filtered**: every
  `-sys` build script (flux, flux-text, flux-scene-graph, lens, iris,
  prism) publishes its link dirs as `cargo:rpaths` in installed mode too
  — a `meson install` into a custom prefix needs an rpath exactly like a
  build tree — and system libdirs (`/usr/lib*`, `/lib*`) are filtered out
  so they no longer add DT_RPATH noise. Previously flux-sys/lens-sys
  published an empty list outside dev mode and lens-sys published nothing
  at all, so downstream test binaries silently bound the *installed*
  (stale) libraries.
- **`flux` and `lens` re-publish their rpaths through their own `links`
  metadata** (`flux_rs` / `lens_rs`), mirroring what `iris` already did:
  a downstream that depends on `flux` alone now gets the full transitive
  rpath list via `DEP_FLUX_RS_RPATHS` (same for `DEP_LENS_RS_RPATHS`)
  and can delete its hand-rolled relay build scripts.
- **`OPTICS_BUILD_DIR` / `OPTICS_SOURCE_DIR`**: one variable pair points
  every `-sys` crate at the monorepo for out-of-tree consumers (git
  dependencies, registry builds) whose upward auto-discovery cannot find
  a checkout they are not inside of. The per-library `FLUX_/LENS_/IRIS_`
  variables keep working and still win.

### Added — iris-rs / flux-rs (Rust bindings)

- **`flux::Canvas::draw_image_sampled` / `draw_image_sampled_with_paint`**:
  the NEAREST-sampler blit path finally has a safe wrapper (previously
  C-only — pixel-art clients had to drop to `flux-sys` and hand-build
  `flux_rect`s). `Image::update_region_strided` and
  `Image::update_region_premultiply` wrap the new C entry points.
- **`iris::PaintHost::flux_canvas` / `flux_device`**: typed, borrowed
  `flux::Canvas` / `flux::Device` handles straight from the paint
  callback — no more `*mut c_void` casting at every call site (the C
  callback was always typed; only the Rust seam erased it).
- **`iris::FileDialog`** builder with `FileFilter` (name + glob), title,
  initial folder and multi-select — exposing `iris_file_dialog_opts`
  filters that all three C backends implement but no safe API reached.
  `PickError::InvalidUtf8` now distinguishes backend UTF-8 defects from
  "unavailable" instead of folding them together.

### Changed — docs

- The keyboard contract (`platform_internal.h`, `lens.h`) now states the
  printable-ASCII key-event guarantee explicitly: every printable ASCII
  codepoint (0x20–0x7E, unshifted) arrives as a key event on all three
  backends; non-ASCII printable input is text-only. Downstream shortcut
  documentation had drifted into believing NO printable key produced key
  events.

### Added — lens (accessibility)

- **`lens_set_text_scale` / `lens_text_scale` / `lens_desc.text_scale`**
  (ADR-0075): the OS "make text bigger" preference as a pure multiplier
  on every font-size token. Applied at the single font-size funnel
  (`lensi_style_font_size`) so measurement, intrinsic widget heights,
  caret metrics, and paint scale together — text grows, boxes follow,
  nothing clips. Orthogonal to the DPI scale (raster density untouched);
  explicit point sizes scale too; pure-px geometry (padding, strokes)
  deliberately does not. Non-finite and non-positive factors are ignored.
  Rust binding: `Ui::set_text_scale` / `Ui::text_scale`.

### Added — iris (accessibility)

- **`<iris/a11y_prefs.h>`** (ADR-0075): `iris_a11y_prefs_query()` and
  `iris_a11y_prefs_watch()` — the OS accessibility preference set
  (reduced motion, high contrast, text scale) on all three backends.
  Linux reads gsettings/kreadconfig at startup and rides the shared
  portal `SettingChanged` pump for live changes; Windows reads
  `SPI_GETCLIENTAREAANIMATION` / `SPI_GETHIGHCONTRAST` /
  `SPI_GETNONCLIENTMETRICS` with `WM_SETTINGCHANGE` delivery; macOS reads
  `NSWorkspace` accessibility display options with the corresponding
  notification. Never fails — unreadable fields report the library
  defaults.
- **All backends now apply the preferences to lens unconditionally at
  startup and on every change** (backend watcher slot; the host's public
  slot is untouched): `lens_set_reduced_motion`, `lens_set_text_scale`,
  and a raised-contrast theme mutation for high contrast. This wires the
  previously dead `lens_set_reduced_motion` switch to the OS preference
  that was meant to drive it.

### Changed — iris (a11y bridge)

- AT-SPI semantic-tree cap raised 256 → 1024 nodes; the walk now records
  solved bounds and emits `BoundsChanged` events on geometry changes, so
  magnifier tracking survives scrolling and relayout.

## [0.0.26] - 2026-08-23

### Added — flux (effect module)

- **`flux_shadow_filter`: the realtime frame-slot shadow path** (ADR-0074
  follow-through). The exact `flux_effect_shadow` leases intermediates
  from the per-device transient pool per call — a compositor driving it
  every frame would hold one lease per dispatch until
  `flux_effect_reset`. The filter instead owns its ping/pong/output
  images per frame-in-flight slot (the `flux_blur_filter` ownership
  model): no pool growth, no lease accumulation, no device-wide wait,
  and blur/offset/tint/alpha vary per call without pipeline churn.
  Accepts the same descriptor (`next` must be NULL); requires a
  recording frame at a pass boundary; the output is borrowed from the
  filter's slot. Parameter validation now happens before the frame is
  dereferenced, so validation calls against a not-yet-started frame
  return `FLUX_ERROR_INVALID_ARGUMENT` instead of undefined behaviour.
  Rust binding: `ShadowFilter` + `ShadowedImage` (with `draw`) in
  `flux-rs`, and `EffectImage` gained the missing `draw()`. GPU
  coverage: five-slot cycling in `test_canvas_target.c` plus validation
  cases in `test_effect_shadow.c` (43 checks total).

- **`flux_effect_shadow`: drop shadows as a first-class image operator**
  (ADR-0074's first intake). A shape mask in (the input's alpha channel),
  a premultiplied tinted shadow out: two separable Gaussian passes over
  the mask (the same kernel as `flux_effect_blur`, `blur` clamped to
  `[0, FLUX_EFFECT_SHADOW_BLUR_MAX]`), then a combine pass sampling the
  blurred mask at `p - offset`, applying tint, opacity, and
  premultiplication in one shader (`mode` 0/1/2). Geometry-neutral per
  ADR-0047: shape geometry arrives only through the mask; the canvas
  already draws rounded rects and prism owns its own SDF path.
  Animation-safe per ADR-0074: fixed dispatch shape per extent — blur,
  offset, tint, and alpha vary per frame without pipeline churn, leasing
  intermediates through the existing transient pool with reset epochs.
  `FLUX_TYPE_EFFECT_SHADOW_DESC = 40` appended after the reserved paint
  block (35–39) with a new ABI drift guard. Rust binding:
  `ShadowParams` + `effect_shadow` + `EffectImage` (with `promote`) in
  `flux-rs`. GPU coverage in `tests/flux/integration/test_effect_shadow.c`
  (35 checks: validation, identity copy, exact 6 px offset, analytic
  σ=4 Gaussian centre, alpha 0, lease reuse).

### Fixed — flux (canvas hot path)

- **Per-submit canvas pipeline lookups no longer take the device-wide
  lock.** `vk_bind_program` runs for every single canvas submit; routing
  each one through `get_canvas_pipeline_id` took the device-wide
  canvas-state mutex twice (canvas_state_get_or_init) plus an 8-slot
  linear probe, even on a cache hit. Point-field style workloads issue
  thousands of submits per frame (a 48x32 dot field is 1536), and that
  lock traffic was measurable as the top CPU cost of a frame. The
  canvas now memoises the last (program, blend) → (layout, pipeline)
  resolution for the current pass — reset at pass begin and at the
  output blit, since the pass-fixed key parts (linear colour format,
  sample count, stencil availability) are captured by the memo's scope.
  The same pass now resolves repeats without touching the pipeline
  cache lock.
- **`flux_device_default_sampler_handle` is now a lock-free read.** The
  handle is immutable once published (the single writer never changes it
  afterwards — teardown destroys the device), so it is stored as an
  atomic: readers load-acquire and skip the bindless lock entirely once
  populated; the single writer stores-release inside the lock. Every
  glyph run and image draw lands here, so the uncontended atomic load
  replaces the bindless lock round-trip that used to dominate
  text-heavy frames. The handle slot is now explicitly initialised to
  the `FLUX_BINDLESS_INVALID` sentinel at device creation (the previous
  calloc zero was, in principle, a valid handle value).
- GPU coverage: `test_canvas_render.c` gains the point-field batching
  case — 256 small dots in one draw (the wavora visual-stage workload)
  — pinning that a 1536-dot field collapses to a single `vkCmdDraw`.

### Fixed — iris (Wayland)

- **Continuous (touchpad) scroll now reaches `lens_input.scroll_pixels_*` on
  Wayland.** The backend folded *all* `wl_pointer.axis` / `axis_value120`
  deltas — notched wheels *and* two-finger touchpad scrolls — into the
  wheel-step channel (`scroll_x/y`) and left the continuous pixel channel
  (`scroll_pixels_x/y`, ADR-0036) permanently zero. Widgets that read both
  channels (scroll views, sliders) still worked, but any host gesture keyed
  to the pixel channel alone (e.g. aphrodite's cursor-anchored wheel zoom)
  was dead code on the only platform it targeted. `axis_source` is now
  recorded per frame group (it precedes its axis events) and
  FINGER/CONTINUOUS sources accumulate — inverted, like the wheel channel —
  into `scroll_pixels_*`; `drain_input` forwards and clears them. The
  routing policy lives in `platform_input.h`
  (`iris_scroll_source_is_continuous`) so every backend decides it the same
  way, with a headless pin in `tests/iris/test_platform_input.c`.

## [0.0.25] - 2026-08-22

### Changed — compatibility machinery (policy now enforced)

- **Soname now encodes the compatibility boundary, not the release
  identity.** All six libraries previously carried the full `X.Y.Z` in the
  SONAME (`libflux.so.0.0.24`), so every patch release changed the link
  name — contradicting the policy table's "patch → binary compatible".
  SONAMEs are now `major.minor` (`libflux.so.0.0`) with the full `X.Y.Z`
  kept as the real-file suffix. Patch releases no longer require relinking.
- **`[[deprecated]]` is now applied, not just documented.**
  `flux_canvas_begin` / `flux_canvas_end` / `flux_canvas_end_checked`
  (kept for source compatibility only, superseded by
  `flux_canvas_begin_frame` / `flux_canvas_end_frame_checked`) now carry
  deprecation attributes with replacement guidance, per the two-step
  deprecation policy in `docs/reference/api.md`. A new
  `FLUX_DEPRECATED(msg)` macro handles C23/C++/GNU attribute spellings.
- **`FLUX_NODISCARD` coverage completed.** Every fallible entry point
  returning `flux_result` is now marked, honouring the contract stated at
  the top of `<flux/core.h>`. Previously unmarked:
  `flux_surface_resize`, `flux_frame_collect_timestamps`,
  `flux_canvas_cpu_begin`, `flux_result_string`, and the entire
  `<flux-scene-graph/scene-graph.h>` fallible surface
  (`flux_sg_load_glb`, `flux_sg_scene_set_materials`,
  `flux_sg_load_animation_glb`, `flux_sg_scene_apply_animation`).

### Fixed — Windows / portability

- **`<flux-text/text.h>` exports through its own `FLUX_TEXT_API` macro.**
  It previously reused `FLUX_API` while being built with
  `-DFLUX_TEXT_BUILDING` (not libflux's `FLUX_BUILDING`), so on `_WIN32`
  every exported `flux_text_*` symbol was *defined* under
  `__declspec(dllimport)` — an MSVC error — and
  `flux_text_version_string` would have been imported from `libflux`
  rather than `libflux_text`.
- **`<iris/cursor.h>` is self-contained.** It used `IRIS_API` while
  including only `<stdint.h>`; including it alone did not compile. It now
  includes `<iris/app.h>` like every sibling header.
- **`lens_icon_table` is exported.** The built-in icon table lacked
  `LENS_API`, so it would not link across a Windows DLL boundary.
- **`<lens/export.h>` is the single source of truth for `LENS_API`.**
  `lens.h` and `icon.h` each carried their own copy of the macro; two
  spellings of one export macro drift. Both now include `export.h`,
  which is installed alongside them.
- **`<lens/lens.h>` is self-contained** — it now includes
  `<stdbool.h>`/`<stddef.h>`/`<stdint.h>` directly instead of relying on
  flux headers to provide them transitively.

### Fixed — documentation drift

- `effect.h` no longer says the promote-to-owned helper "may land later";
  `flux_effect_promote` has existed below that comment since it was written.
- `vulkan.h` no longer claims `R32_SFLOAT` is "not currently in enum".
- `docs/reference/api.md` no longer claims `<flux/dmabuf.h>` is gated
  behind the canvas module (untrue since ADR-0052).
- `iris.h` no longer describes theme watching and file dialogs in
  Linux-only terms; both have per-platform implementations (ADR-0056).
- `lens.h` no longer claims text measurement is a monospace stub; the
  text seam calls `flux_text_measure` (ADR-0033).
- Stale "to be added" / "not implemented" comments in
  `platform_internal.h`, `theme_linux.c`, and `libs/iris/meson.build`
  updated to reflect shipped backends.
- ADR-0036's paste-buffer figure (1024) aligned with the implementation
  (`LENSI_PASTE_MAX` = 1 MiB).

### Added — capability & extension surface

- **`flux_paint` now carries the sType/pNext extension chain** (`next`
  field + reserved `FLUX_TYPE_PAINT_EXT_BASE` tag block). Adding a paint
  kind no longer requires restructuring the hottest descriptor in the
  library — previously an ABI break by the project's own compatibility
  table. All existing constructors produce `next = NULL`.
- **`flux_device_get_limits()`** — device limits query (max image
  dimensions, framebuffer bounds, alignment requirements, timestamp
  period/validity, applied frames-in-flight cap). Feature discovery by
  query instead of by failure.
- **`flux_device_supports_image_usage()`** — format/usage support query
  that mirrors `flux_image_create_compute_writable`'s acceptance policy
  exactly (pinned by an integration test that asserts query/create
  agreement).
- **`flux_oneshot_begin` / `flux_oneshot_submit_and_end` /
  `flux_oneshot_run`** — the public one-shot submission surface. The
  effect runtime's header required callers to "supply a one-shot command
  buffer" and to have completed a `vkQueueWaitIdle` first, while flux
  owned the only queues and exposed no way to do either; the machinery
  existed internally and is now published.
- **`flux_pipeline_release_deferred()` /
  `flux_graphics_pipeline_release_deferred()`** — safe-at-any-time
  release for pipelines via the retire queue. The plain `*_release`
  remains destroy-inline (documented more loudly); the identical call
  shape no longer hides opposite semantics — callers who learned
  "release is always safe" from images now have the same guarantee
  available for pipelines.
- **`iris_supports()` / `iris_backend_name()`** (`iris/capability.h`) —
  build-level feature discovery with one documented degradation contract
  per capability. Cross-platform divergence is now observable by
  construction instead of silent.
- **Uniform file-dialog result codes** (`IRIS_PICK_CANCELLED` /
  `IRIS_PICK_UNAVAILABLE` / `IRIS_PICK_TRUNCATED`). The three backends
  previously had three contradictory overflow behaviours (portal:
  indistinguishable from cancel; Win32: silent prefix; Cocoa: outright
  failure) and two `out_bytes_used` accountings. Now: truncation is
  always a visible `IRIS_PICK_TRUNCATED` carrying the full required size
  for retry, accounting excludes the trailing terminator everywhere, and
  `iris_pick_file` ignores `multiple_selection` on every backend.
- **`lens_desc` size guard** + `LENS_DESC_INIT`, and **`lens_theme`
  copies are now actually clamped** to min(caller, library) as ADR-0032
  always claimed (previously a raw full-struct copy — an over-read on
  input and over-write on output for mismatched layouts). Pinned by
  `tests/lens/test_abi_guards.c`.
- **Compile-time ABI drift guards** in `<flux/core.h>`: the
  `flux_struct_type` enum values (including the retired-tag boundary and
  the new paint-extension base) are `static_assert`ed, so a renumbering
  fails the build instead of silently mis-routing chained descriptors.

### Added — Rust bindings (`bindings/iris-rs`)

- **Safe wrappers for the previously unbound 18 of 30 C functions**:
  all window controls (`window_close` … `window_get_geometry`,
  `window_maximize`/`window_unmaximize`), the sole thread-safe entry
  point `post_to_main_thread` (closure-boxing trampoline, `false` on the
  documented no-loop path), `pick_save_path`, and `pick_files` (with
  automatic buffer growth driven by the truncation contract). A Rust
  application can finally close its own window and wake the loop from a
  worker thread.
- **Capability bindings**: `supports(Capability)` + `backend_name()`,
  with tests pinning the per-backend capability table.
- **`PickError`** distinguishes cancelled / unavailable / truncated
  instead of collapsing all three into `None` (the old `pick_file` kept
  its `Option` shape for compatibility; the new dialogs return
  `Result`).
- **`window.h` and `capability.h` added to bindgen's rerun-if-changed
  list** — editing `window.h` previously produced stale generated
  bindings.
- The misleadingly-named `run_with_null_config_returns_error_not_crash`
  smoke test (which tested neither) renamed to what it actually checks.
