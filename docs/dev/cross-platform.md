# Cross-platform support (Windows / macOS)

Optics targets three desktop platforms from one source tree:

| Layer | Linux | Windows | macOS |
|---|---|---|---|
| gfx rendering | Vulkan 1.3 | Vulkan 1.3 | Vulkan 1.3 via **MoltenVK ≥ 1.3** |
| gfx text fonts | fontconfig | DirectWrite | CoreText |
| window backend | Wayland (`app_wayland.c`) | Win32 (`app_win32.c`) | Cocoa (`app_cocoa.m`) |
| ui | platform-neutral, unchanged everywhere | | |

Backend selection is compile-time (ADR-0044); `optics_window_run` is the only
entry point and never exposes the backend. Non-Linux builds without a
backend still link via `OPTICS_WINDOW_BUILD_NO_BACKEND`.

## Support tiers

A platform's tier is the strongest gate CI runs on it, nothing more
([ADR-0202](../adr/0202-platform-support-tiers-and-thin-backends.md)). Docs and
release notes use these names; a platform moves up only when its gate is green.

| Tier | Gate (CI) | Linux | Windows | macOS |
|---|---|---|---|---|
| **Builds** | native compile; `unit`, `e2e`, `lint` suites | ✅ `ci.yml` | ✅ `ci-cross.yml` `windows` | ✅ `ci-cross.yml` `macos` |
| **Renders** | + `integration` suite (GPU canvas vs CPU oracle) on that OS, `OPTICS_TEST_REQUIRE_GPU=1` | ✅ lavapipe | ✅ lavapipe (`windows`) | — needs a job with a Metal device MoltenVK can drive |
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
`<winuser.h>` — checked on Linux by the zig gate — and `app_cocoa.m` against
HIToolbox). A wrong number fails the build of the backend it would break.

## Platform requirements

- **All platforms**: a Vulkan 1.3 implementation with `dynamicRendering`,
  `synchronization2`, `shaderDemoteToHelperInvocation`, `timelineSemaphore`,
  `bufferDeviceAddress`, `hostQueryReset`, `shaderDrawParameters`, and the
  required bindless descriptor indexing features. The device checks runtime
  descriptor arrays, partially bound and variable descriptor counts, update after
  bind, and non-uniform indexing of sampled images, storage images and storage
  buffers before creating a logical device.
- **Windows**: clang-cl ≥ 19, MinGW GCC ≥ 15, or any compiler with C23
  `#embed`. There is no fallback: `#embed` is the only way shader bytecode
  enters a binary (ADR-0173), and `meson.build` rejects a toolchain without it
  with a message. MSVC `cl` is *not* supported (no `#embed`, no C23 atomics).
  The Vulkan SDK provides headers, the loader, `slangc` and `spirv-val`.
- **macOS**: 10.15 or later on `x86_64`, 11.0 or later on Apple Silicon (`aarch64`),
  enforced as the deployment target
  (`-mmacosx-version-min`, `optics_macos_min` in `meson.build`; an unguarded
  newer API is a compile error). A binary only runs that far back if its
  dependencies (MoltenVK, HarfBuzz, FreeType) were also built for it; Homebrew
  bottles target the host macOS. MoltenVK ≥ 1.3 (older releases only advertise
  Vulkan 1.2 and are rejected at device selection). gfx auto-enables
  `VK_KHR_portability_enumeration` and `VK_KHR_portability_subset` when the
  driver advertises them. Homebrew LLVM or Xcode 16+ clang. Cocoa backend
  requires Objective-C (`add_languages('objc')` is handled in the root
  `meson.build`).
- **Linux**: unchanged (gcc ≥ 15 or clang ≥ 19, wayland-client, xkbcommon).
- **Building from source, all platforms**: a shader toolchain for the *build*
  machine — `slangc` and `spirv-val`. `optics-sc` (installed to `${bindir}`)
  invokes both and is the only place their flags live (ADR-0197). Building
  *against* an installed tree needs neither: the libraries carry baked SPIR-V.

The dma-buf subsystem (`gfx/dmabuf.h`, zero-copy import/export) is
Linux-only. On Windows/macOS the same entry points exist but return
`OPTICS_GFX_ERROR_UNSUPPORTED`; the code is compiled from a stub translation
unit selected at configure time.

## Verifying changes without Windows/macOS hardware

`tools/ci/zig-win32-check.sh` compile-checks any C translation unit against
MinGW-w64 headers using `zig cc -target x86_64-windows-gnu` (C23, including
`#embed`). It isolates the platform-neutral Vulkan headers so host glibc
headers never leak into the check:

```bash
tools/ci/zig-win32-check.sh -Ilibs/gfx/include -Ilibs/text/include \
    -Ilibs/window/include -Ilibs/window/src -DOPTICS_WINDOW_BUILDING=1 \
    libs/window/src/app_win32.c
```

Compile with the same flags CI uses, or you are verifying something else:
`-Werror` is on (a warning is the first sign of the COM-signature and
interface-pointer-arithmetic bugs this code is prone to — an incompatible
pointer argument there is undefined behaviour, not a style nit), and
`-DOPTICS_WINDOW_BUILDING=1` is set so the export macro spells `dllexport`
instead of `dllimport` for the definitions being compiled. The script also
deliberately omits `-Ilibs/ui/include`: `window` depends on `gfx` only, and the
gate fails if a Windows translation unit reaches for the UI layer.

Every `*_win32.c` / `*_directwrite.c` file is checked this way in CI
(`.github/workflows/ci-cross.yml`, job `windows-zig-compile-check`); the
file list is discovered with `git ls-files`, so new platform files join the gate
automatically once they are tracked.

macOS Objective-C sources cannot be compile-checked on Linux (no Apple
SDK); they are gated by the native `macos` CI job instead, which means an ObjC
mistake in `a11y_cocoa.m` is caught there and not locally.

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
