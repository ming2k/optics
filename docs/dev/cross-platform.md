# Platform support and backend boundaries

Optics targets three desktop platforms from one source tree:

| Layer | Linux | Windows | macOS |
|---|---|---|---|
| gfx rendering ([ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)) | Vulkan 1.3+ | Direct3D 12 (SM 6.6) | Metal 4 |
| gfx internal shaders | Slang → SPIR-V 1.6 | Slang → DXIL SM 6.6 | Slang → Metal MSL (MTL4ArgumentTable) |
| text font discovery | fontconfig | DirectWrite | CoreText |
| window backend | Wayland (`wayland/run.c`) | Win32 (`win32/run.c`) | Cocoa (`cocoa/run.m`) |
| ui | platform-neutral, unchanged everywhere | | |

Meson selects the window backend at compile time (ADR-0044). Linux builds
without `wayland-client`, `wayland-cursor` or `xkbcommon` retain the public
window API for headless use. In that configuration,
`optics_window_backend_name()` returns `"none"` and `optics_window_run`
returns a nonzero status. See [setup](guides/setup.md) for dependencies.

## Android

The experimental [Android profile](../how-to/run-on-android.md) targets
arm64-v8a, API 33+ and the same [Vulkan requirements](../explanation/vulkan-backend.md#device-selection)
as Linux. The NDK backend uses NativeActivity, AChoreographer, AFontMatcher,
JNI `a11y_prefs` (`fontScale`, `animator_duration_scale`,
`high_text_contrast_enabled`), and Rust `optics_window::android` bindings
([ADR-0225](../adr/0225-android-native-vulkan.md),
[ADR-0230](../adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)).
The Linux CI job cross-compiles the SDK and device tests with and without
text. It checks install plans, signed debug packages, unsigned release
packages, Java services, API 33 imports and 16 KiB alignment.
The hosted job runs no Android code. Android has no desktop support tier.
The [private device workflow](guides/android-qualification.md#provision-a-dedicated-runner)
requires a dedicated runner. It compares identical artifacts on Adreno
and Mali. Nightly runs additionally require the minimum and target APIs,
4 KiB and 16 KiB devices and reviewed performance budgets. Results apply
only to the tested hardware and revision.
[ADR-0225](../adr/0225-android-native-vulkan.md) describes the split.

## Indexed triangles

The [indexed pass](../reference/api.md#indexed-pass) supports full-damage
SDR surfaces, per-draw fragment programs and one optional projected depth
texture. Device limits still apply to the requested extent and depth size.

| Backend | Requirements |
|---|---|
| Vulkan on Linux and Android | Supply target-specific SPIR-V. Custom programs or projected depth require 160 bytes of push constants. The projection uses a sampleable D32 image. Android shares the Vulkan sources and needs device testing. |
| Browser WebGPU | Supply WGSL. The driver uses 16 vertex attributes across the mesh and instance buffers. The projection uses a `depth32float` texture. Raw buffers and general shader bindings remain private. |
| D3D12, Metal, CPU | The indexed pass is unavailable. |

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
| **Builds** | native compile and `unit`, `e2e`, `lint` suites | `ci.yml` | `ci-cross.yml` on CLANG64 and UCRT64 | [CI disabled](guides/testing.md#macos-verification-status) |
| **Renders** | Required GPU integration including CPU pixel comparison | Lavapipe | D3D12 WARP | No resources available |
| **Conforms** | + backend conformance in a real window on that OS | `ci.yml` uses Sway and native pointer input | `ci-cross.yml` uses a Win32 window and injects native window messages | No resources available |

The [macOS 26 run for c90ff63b](https://github.com/ming2k/optics/actions/runs/52071524110)
verified ARM64 compilation, Metal linkage and headless tests for that
revision only. [Metal 4 hardware coverage](guides/release.md#metal-4-status)
remains unavailable.

The Conforms jobs verify window lifecycle, input delivery, and presented
pixels. Hardware and driver qualification is a separate release check.

What each tier does *not* prove: lavapipe is not a hardware driver, so
**Renders** says nothing about NVIDIA/AMD/Intel/Apple driver behaviour, and
nothing below **Conforms** says anything about IME, DPI changes or the
accessibility bridge on that OS. Those stay on the per-backend verification
checklists in `win32/run.c` / `cocoa/run.m` until the conformance suite covers
them.

## Thin backends

The platform backends in `wayland/`, `win32/`, `cocoa/` and `android/` translate native
events and state into calls to shared code. Any decision every
backend must make identically lives in a platform-neutral translation unit
with headless tests that run on every platform (ADR-0202):

| Policy | Shared home | Test |
|---|---|---|
| Native key → key id | `src/input/platform_keymap.c` | `libs/window/tests/input/test_platform_keymap.c` |
| Input accumulation, pointer modality, buttons and scrolling | `src/input/platform_input.c` and `src/input/platform_input.h` | `libs/window/tests/input/test_platform_input.c` |
| UTF-8 clipping, text predicate | `src/input/platform_text.c` | `libs/window/tests/input/test_platform_text.c` |
| Cursor policy and image validation | `src/input/cursor.c` and `src/input/cursor_image.h` | `libs/window/tests/input/test_cursor.c`, `libs/window/tests/test_app_api.c` |
| File selection size and termination | `src/picker.h` | `libs/window/tests/test_uri.c`, `libs/window/tests/test_file_dialog_portal.c` |
| Frame cadence | `src/frame/display_pacer.c` | `libs/window/tests/frame/test_display_pacer.c` |
| Frame packet preparation and damage | `src/frame/frame_mailbox.c` | `libs/window/tests/frame/test_frame_mailbox.c` |

Text editing binds the identical events the platform's way: ui's
`optics_ui_key_convention` (`optics_ui_desc.key_convention`, zero = the
platform's own) selects PC bindings (Ctrl) or Mac bindings (Cmd, Option), and
`optics_ui_get_key_convention` tells an app which modifier its own shortcuts
should use. The table is in ADR-0202 §5.

A shared TU never includes a platform header, so native constants it needs are
written as numbers and **pinned** with `static_assert` in the backend that does
include the header (`wayland/seat.c` against xkbcommon, `win32/events.c` against
`<winuser.h>` — checked by the native `windows` job in `ci-cross.yml` — and `cocoa/view.m` against
HIToolbox). A wrong number fails the build of the backend it would break.

## Platform requirements

- Linux uses Vulkan 1.3+, Wayland and XKB Common. Tests use `spirv-val`.
- Windows requires D3D12 feature level 12.0, Shader Model 6.6 and enhanced
  barriers. DXGI prefers hardware. Only an explicit `OPTICS_GFX_D3D12_WARP=1`
  requests Microsoft's D3D12 software adapter for testing.
- macOS requires macOS 26+, the corresponding SDK, Objective-C with ARC
  and a device reporting `MTLGPUFamilyMetal4`.
- Native builds require C23 `#embed`. A checkout also requires Slang,
  while a release archive can supply the built-ins. See
  [setup](guides/setup.md). Windows embeds DXIL. macOS embeds MSL and compiles it
  through `MTL4Compiler` at device creation.

Windows and macOS share a tiled canvas command stream. The GPU composites
each tile into persistent BGRA8 content. Windowed frames copy that content
into a DXGI flip buffer or a CAMetalLayer drawable. Submission currently waits
for completion. There is one in-flight slot, and sampled image data is packed
into the frame stream. Budget for this upload and synchronization cost.

The Windows and macOS compositors support SDR sRGB surfaces. HDR, GPU image
attachments, caller-managed depth passes, GPU timestamps, custom compute and image effects
require the Vulkan backend and device support. Linux and Android install
`vulkan.h`, `compute.h` and `effect.h`. See the [header matrix](../reference/api.md#headers).
A successful shader build alone does not establish platform support. Require
the native integration suite and test window presentation on target hardware
before release.

The dma-buf subsystem (`gfx/dmabuf.h`, zero-copy import/export) is
Linux-only. Android, Windows and macOS link the stub implementation, which
reports `OPTICS_GFX_ERROR_UNSUPPORTED` for import and export.

See [cross-platform verification](guides/testing.md#cross-platform-verification)
for checks available without target hardware.

## Consistency invariants

These are the rules that keep behaviour identical across platforms; any
platform code must preserve them:

1. **Logical pixels everywhere.** Input coordinates, `optics_window_input`
   geometry, and layout use logical pixels; the host reports the
   device-pixel ratio via `optics_window_ui_start_info.scale` / `optics_window_ui_host.set_scale`
   (Wayland fractional-scale, Win32 per-monitor DPI, Cocoa
   `backingScaleFactor`, Android display density).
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
   platform (Wayland) so all backends behave alike. On Wayland the read runs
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
   NSTextInputClient, Android `InputConnection`) must reduce to exactly these fields. Strings clipped
   into the fixed-size input buffers (`text_utf8[256]`,
   `preedit_utf8[OPTICS_WINDOW_PREEDIT_MAX=256]`) go through the shared
   boundary-aware helpers (`src/input/platform_text.h`) — never a raw byte cap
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
   (`src/input/platform_keymap.c`), never from a backend's own table: named keys by
   native code, every other key by its unmodified character in the active
   layout, letters lowercased (`'a'`, never `'A'`), keypad keys as the key they
   act as. Shift travels in `optics_window_input.mods` only; `optics_window_key_event.repeat` marks synthesised
   auto-repeat presses (Wayland repeats client-side from the compositor's
   `repeat_info`, Win32 and Cocoa report OS auto-repeat) and ui treats a
   repeat exactly like a press. The authoritative statement lives in
   `src/platform_internal.h`.
9. **Event seam (ADR-0107).** Every backend reifies each native event into
   an `optics_window_event` (`<optics/window/event.h>`) and routes it through
   `optics_window__event_seam_emit` (`src/input/event_internal.h`) *before* folding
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
- **Live theme and accessibility preference watching** on Linux requires
  libsystemd. Without it the initial colour scheme query still works,
  while `optics_window_a11y_prefs_query` returns default settings.
- **Accessibility preference coverage** (ADR-0075): the macOS
  `text_scale` field reports 1.0 — macOS has no global text-size knob
  (Dynamic Type is per-app); "Large text" changes the display resolution,
  which arrives as a scale change instead. Native builds cover the Win32
  and Cocoa watchers. Both still need hardware tests.
- **File dialogs** on Linux require libsystemd and an XDG portal. They keep the app responsive while the modal
  picker is open (the wait loop pumps the Wayland display fd and the
  AT-SPI bus fd alongside the portal bus) and pass the window's
  xdg-foreign handle as `parent_window` when the compositor exports one.
  Without xdg-foreign-unstable-v2 the picker opens unparented.
