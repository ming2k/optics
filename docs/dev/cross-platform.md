# Cross-platform support (Windows / macOS)

Optics targets three desktop platforms from one source tree:

| Layer | Linux | Windows | macOS |
|---|---|---|---|
| gfx rendering ([ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) | Vulkan 1.3+ | Direct3D 12 (SM 6.6) | Metal 4 |
| gfx internal shaders | Slang → SPIR-V 1.6 | Slang → DXIL SM 6.6 | Slang → Metal MSL (MTL4ArgumentTable) |
| gfx text fonts | fontconfig | DirectWrite | CoreText |
| window backend | Wayland (`app_wayland.c`) | Win32 (`app_win32.c`) | Cocoa (`app_cocoa.m`) |
| ui | platform-neutral, unchanged everywhere | | |

Backend selection is compile-time (ADR-0044); `optics_window_run` is the only
entry point and never exposes the backend. Non-Linux builds without a
backend still link via `OPTICS_WINDOW_BUILD_NO_BACKEND`.

## Browser rendering

The [WASI profile](../how-to/render-in-browser.md) builds only static gfx.
Its CPU target requires no GPU. The WebGPU target uses the native Slang
compositor compiled to WGSL. C and Rust consumers exercise the CPU path
in Node and the GPU path in Chromium using SwiftShader. The browser host
owns events and scheduling. The desktop support tiers below apply to the
full stack.

## Support tiers

A platform's tier is the strongest gate CI runs on it, nothing more
([ADR-0202](../adr/0202-platform-support-tiers-and-thin-backends.md)). Docs and
release notes use these names; a platform moves up only when its gate is green.

| Tier | Gate (CI) | Linux | Windows | macOS |
|---|---|---|---|---|
| **Builds** | native compile; `unit`, `e2e`, `lint` suites | `ci.yml` | `ci-cross.yml` `windows` | Manual `ci-cross.yml` `macos` |
| **Renders** | Required GPU integration including CPU pixel comparison | Lavapipe | D3D12 WARP | `ci-cross.yml` `metal4` on a Metal 4 GPU |
| **Conforms** | + backend conformance in a real window on that OS | `ci.yml` uses Sway and native pointer input | `ci-cross.yml` uses a Win32 window and injects native window messages | — interactive session with Metal pending |

The Conforms jobs verify window lifecycle, input delivery, and presented
pixels. Hardware and driver qualification is a separate release check.

What each tier does *not* prove: lavapipe is not a hardware driver, so
**Renders** says nothing about NVIDIA/AMD/Intel/Apple driver behaviour, and
nothing below **Conforms** says anything about IME, DPI changes or the
accessibility bridge on that OS. Those stay on the per-backend verification
checklists in `app_win32.c` / `app_cocoa.m` until the conformance suite covers
them.

## Thin backends

A backend file (`app_wayland.c`, `app_win32.c`, `app_cocoa.m`) *translates*:
it reads native events and state and calls shared code. Any decision every
backend must make identically lives in a platform-neutral translation unit
with headless tests that run on every platform (ADR-0202):

| Policy | Shared home | Test |
|---|---|---|
| Native key → key id | `src/platform_keymap.c` | `tests/window/test_platform_keymap.c` |
| Pointer buttons, scroll channel and sign | `src/platform_input.h` | `tests/window/test_platform_input.c` |
| UTF-8 clipping, text predicate | `src/platform_text.c` | `tests/window/test_platform_text.c` |
| Frame cadence | `src/display_pacer.c` | `tests/window/test_display_pacer.c` |

Text editing binds the identical events the platform's way: ui's
`optics_ui_key_convention` (`optics_ui_desc.key_convention`, zero = the
platform's own) selects PC bindings (Ctrl) or Mac bindings (Cmd, Option), and
`optics_ui_get_key_convention` tells an app which modifier its own shortcuts
should use. The table is in ADR-0202 §5.

A shared TU never includes a platform header, so native constants it needs are
written as numbers and **pinned** with `static_assert` in the backend that does
include the header (`app_wayland.c` against xkbcommon, `app_win32.c` against
`<winuser.h>` — checked by the native `windows` job in `ci-cross.yml` — and `app_cocoa.m` against
HIToolbox). A wrong number fails the build of the backend it would break.

## Platform requirements

- Linux uses Vulkan 1.3+, Wayland and XKB Common. Tests use `spirv-val`.
- Windows requires D3D12 feature level 12.0, Shader Model 6.6 and enhanced
  barriers. DXGI prefers hardware. Only an explicit `OPTICS_GFX_D3D12_WARP=1`
  requests Microsoft's D3D12 software adapter for testing.
- macOS requires macOS 26+, the corresponding SDK, Objective-C with ARC
  and a device reporting `MTLGPUFamilyMetal4`.
- Every source build needs a C23 compiler with `#embed` and Slang. See
  [setup](setup.md). Windows embeds DXIL. macOS embeds MSL and compiles it
  through `MTL4Compiler` at device creation.

Windows and macOS share a tiled canvas command stream. The GPU composites
each tile into persistent BGRA8 content. Windowed frames copy that content
into a DXGI flip buffer or a CAMetalLayer drawable. Submission currently waits
for completion. There is one in-flight slot, and sampled image data is packed
into the frame stream. Budget for this upload and synchronization cost.

The native compositor supports SDR sRGB surfaces. HDR, GPU image attachments,
depth passes, GPU timestamps, custom compute and image effects require the
Linux backend. Only Linux installs `vulkan.h`, `compute.h` and `effect.h`.
A successful shader build alone does not establish platform support. Require
the native integration suite and test window presentation on target hardware
before release.

The dma-buf subsystem (`gfx/dmabuf.h`, zero-copy import/export) is
Linux-only. On Windows/macOS the same entry points exist but return
`OPTICS_GFX_ERROR_UNSUPPORTED`; the code is compiled from a stub translation
unit selected at configure time.

## Verifying changes without Windows/macOS hardware

Platform-neutral policy, shader portability, and API boundaries are verified
directly on Linux via `meson test -C build`:

- **Native shaders (`lint - optics:shader_native`)** follow Meson's host system,
  including in cross builds. Linux validates SPIR-V 1.6, Windows compiles DXIL
  SM 6.6, and macOS checks Metal MSL argument buffer signatures.
  Run `python3 tools/check_shader_targets.py --target all` for all three or
  select a single target with `--target spirv`, `--target dxil`, or `--target metal`.
  The separate `spirv_val_*` tests validate the SPIR-V artifacts that the
  current Vulkan build embeds.
- **Window tests** follow the backend compiled into `liboptics_window`.
  A build without a window backend omits real-window conformance tests.
  Only Wayland builds register listener, pacing and frame failure checks.
- **Library boundary (`lint - optics:library_purity`)**: rejects any
  graphics-API header (`<vulkan/vulkan*.h>`, `<optics/gfx/vulkan.h>`,
  `<d3d12.h>`, `<Metal/Metal.h>`) in `libs/{text,ui,window,app}`.

### Manual macOS verification

Automatic macOS jobs are disabled in `ci-cross.yml`. Pushes and pull requests
still run Windows and Linux checks. The Linux release job translates shaders
to Metal Shading Language with Slang. Apple compilation, GPU execution and
presentation require separate verification.

GitHub-hosted macOS is a poor fit for blocking PR checks here. An
[ARM64 job](https://github.com/ming2k/optics/actions/runs/51600381522)
queued for about 15 minutes and failed to acquire a runner. The
[Intel VM](https://github.com/ming2k/optics/actions/runs/51600387610)
exposed a virtual GPU without Metal 4. Queue delays can hold up unrelated
changes before any build step starts.

Standard hosted runners are free for public repositories. For private or
internal repositories beyond included usage, the December 2026 standard
rates per minute are $0.062 for macOS, $0.006 for Linux x64 and $0.010 for
Windows x64. A macOS minute therefore costs about 10.3 times a Linux minute
or 6.2 times a Windows minute. Check [runner rates](https://docs.github.com/en/billing/reference/actions-runner-pricing)
and [included usage](https://docs.github.com/en/billing/concepts/product-billing/github-actions)
before budgeting.

Manually dispatch `ci-cross.yml` with `platform=macos` for a native build.
Select `macos-26-intel` for compile coverage or `macos-26` for ARM64.
The [Metal 4 release gate](release.md#metal-4-release-gate) additionally
requires `require_metal=true`. A build with skipped rendering cannot qualify.

## Consistency invariants

These are the rules that keep behaviour identical across platforms; any
platform code must preserve them:

1. **Logical pixels everywhere.** Input coordinates, `optics_window_input`
   geometry, and layout use logical pixels; the host reports the
   device-pixel ratio via `optics_window_ui_start_info.scale` / `optics_window_ui_host.set_scale`
   (Wayland fractional-scale, Win32 per-monitor DPI, Cocoa
   `backingScaleFactor`).
2. **CPU canvas as the rendering oracle.** `canvas_cpu` is a pixel-level
   reimplementation of the GPU canvas pipeline (ADR-0019) and runs
   identically on every OS. Rendering conformance tests compare GPU
   output against it rather than against per-platform goldens.
3. **Damage-driven frame pacing.** Hosts paint when
   `optics_window_ui_frame.damaged` / `optics_window_ui_frame.animating` say so, not on a
   fixed timer; the platform event loop (poll / MsgWait / CFRunLoop)
   supplies the deadline sleep.
4. **Async paste.** `optics_window_ui_services.clipboard_request_text` is always answered
   later via `optics_window_ui_host.paste` — never synchronously — matching the strictest
   platform (Wayland) so all three behave alike. On Wayland the read runs
   on a detached helper thread with a hard 5 s deadline (a stuck or
   malicious selection owner cannot hang the UI) and completion is
   delivered through `optics_window_post_to_main_thread`; the DND drop read and
   the middle-click primary-selection read use the same helper thread +
   deadline pattern (2 s for drops). Win32 posts
   `WM_WINDOW_PASTE_DELIVER`, Cocoa an ApplicationDefined event.
5. **IME contract.** Composition state travels in
   `optics_window_input.preedit_utf8` + cursor/clause fields; the candidate window
   is positioned from `optics_window_ui_frame.text.caret`; `ime_delete_before/after` covers
   `delete_surrounding_text`. Platform IMEs (text-input-v3, IMM/TSF,
   NSTextInputClient) must reduce to exactly these fields. Strings clipped
   into the fixed-size input buffers (`text_utf8[256]`,
   `preedit_utf8[OPTICS_WINDOW_PREEDIT_MAX=256]`) go through the shared
   boundary-aware helpers (`src/platform_text.h`) — never a raw byte cap
   that could split a multi-byte UTF-8 sequence.
6. **Accessibility-preference contract (ADR-0075).** Every backend
   queries the OS accessibility preference set at startup
   (`optics_window_a11y_prefs_query`) and applies it to ui unconditionally —
   `optics_window_ui_host.set_a11y_prefs`, and the
   high-contrast theme mutation — then watches for changes through its
   backend slot with main-thread delivery. A platform with no readable
   source for a field reports the library default (false / false / 1.0);
   it never invents a value and never fails.
7. **Thread-to-main delivery.** Platform watchers (theme changes, a11y
   pumps) never touch ui/gfx state directly; they post to the backend
   event loop through the wakeup seam and run on the main thread. Hosts
   get the same capability through the public
   `optics_window_post_to_main_thread(fn, user)` (`<optics/window/loop.h>`): thread-safe,
   callable from any thread, FIFO on the main thread, dropped when no loop
   is running.
8. **Keyboard contract.** Every backend reports both press and release
   edges for each mappable key, and the key id comes from the shared keymap
   (`src/platform_keymap.c`), never from a backend's own table: named keys by
   native code, every other key by its unmodified character in the active
   layout, letters lowercased (`'a'`, never `'A'`), keypad keys as the key they
   act as. Shift travels in `optics_window_input.mods` only; `optics_window_key_event.repeat` marks synthesised
   auto-repeat presses (Wayland repeats client-side from the compositor's
   `repeat_info`, Win32 and Cocoa report OS auto-repeat) and ui treats a
   repeat exactly like a press. The authoritative statement lives in
   `src/platform_internal.h`.
9. **Event seam (ADR-0107).** Every backend reifies each native event into
   an `optics_window_event` (`<optics/window/event.h>`) and routes it through
   `optics_window__event_seam_emit` (`src/event_internal.h`) *before* folding
   survivors into `optics_window_input`. No backend writes the input accumulator
   directly for ui-facing input. The host may observe, drop, or rewrite
   each event at the single pre-fold seam (`optics_window_opts.on_event`).
   Lifecycle events (CLOSE / RESIZE / SCALE / FOCUS) carry
   `OPTICS_WINDOW_EVENT_F_UNDROPPABLE` and are observe-only. Platform bookkeeping
   (input serials, cursor shape, IME session, pointer capture) stays
   outside the seam.

## Current platform feature gaps

Not defects — features that exist on one platform and are unscheduled
elsewhere:

- **Shortcuts on non-Latin layouts.** A key whose unmodified character is
  not ASCII (Cyrillic, Greek, Arabic layouts) has no key id on any backend, so
  `Ctrl+C` there matches nothing. The behaviour is identical everywhere; a
  Latin fallback layout for shortcuts is unscheduled.
- **Primary selection** (middle-click paste) is Wayland-only: copies are
  mirrored onto `zwp_primary_selection_unstable_v1` and a middle-button
  press pastes it (async, same channel as clipboard paste). Win32 and
  Cocoa have no native equivalent.
- **Live theme watching** on Linux requires libsystemd at build time
  (portal watcher thread); without it the startup query still works and
  `optics_window_color_scheme_watch` reports unavailable. The same applies to live
  accessibility-preference watching (`optics_window_a11y_prefs_watch`); the
  startup query itself shells gsettings/kreadconfig and needs no
  D-Bus client library.
- **Accessibility preference coverage** (ADR-0075): the macOS
  `text_scale` field reports 1.0 — macOS has no global text-size knob
  (Dynamic Type is per-app); "Large text" changes the display resolution,
  which arrives as a scale change instead. The Win32 and macOS a11y-pref
  watchers share their platform's verification ceiling
  (`theme_win32.c` / `theme_cocoa.m` caveats: compile-checked
  cross-platform, not yet exercised on real hardware).
- **File dialogs** on Linux keep the app responsive while the modal
  picker is open (the wait loop pumps the Wayland display fd and the
  AT-SPI bus fd alongside the portal bus) and pass the window's
  xdg-foreign handle as `parent_window` when the compositor exports one;
  without xdg-foreign-unstable-v2 the picker opens unparented.
