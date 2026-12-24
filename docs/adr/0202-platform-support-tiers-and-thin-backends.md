---
id: ADR-0202
title: "Platform support is a tier CI proves, and backends translate while shared code decides"
status: accepted
date: 2026-12-07
scope: [window, ui, app, ci, docs]
amends: [ADR-0056, ADR-0107, ADR-0195]
superseded_by: null
negative_knowledge: true
---

# ADR-0202: Platform support tiers and thin backends

- Status: Accepted
- Date: 2026-12-07
- Deciders: Optics Architecture Working Group
- Consulted: window backends (Wayland, Win32, Cocoa), ui text editing, app shell, CI
- Informed: Core Engineering
- Amends: [ADR-0056](0056-win32-cocoa-backends-and-moltenvk.md) (verification
  consequences), [ADR-0107](0107-iris-pre-lens-event-seam.md) (key vocabulary),
  [ADR-0195](0195-runtime-devtools-architecture-and-gating.md) (devtools hotkey
  follows the key convention)

---

## Context and Problem Statement

Optics ships three window backends from one tree ([ADR-0044](0044-iris-backend-selection.md), ADR-0056), and
`docs/dev/cross-platform.md` promises the same behaviour on all three. Two
things kept that promise from being checkable.

**Nothing says what "supported" means.** CI runs the full pyramid on Linux,
including the GPU `integration` suite on lavapipe, but on Windows and macOS it
runs only `unit`/`e2e`/`lint`. `canvas_consistency`, described in
`tests/gfx/integration/meson.build` as "the test that proves a Windows/macOS
port renders identically", has never run on either. The docs still described
the platforms as equally targeted, and drifted: `cross-platform.md` said
drag-and-drop was Wayland-only while `capability.c` and the code
had implemented it on Win32 and Cocoa ([ADR-0086](0086-cross-platform-drag-and-drop-subsystem.md)).

**Policy lived in the backends.** Each backend had its own switch from native
key codes to `OPTICS_WINDOW_KEY_*`, and only Wayland's was exercised by
anything. The three disagreed on the contract they all claimed to implement:

| Key | Wayland | Win32 | Cocoa |
|---|---|---|---|
| Numpad 1 (Num Lock on) | none | `'a'` (raw `VK_NUMPAD1` = 0x61) | `'1'` |
| Page Up | none | `'!'` (raw `VK_PRIOR` = 0x21) | none |
| Insert | none | `'-'` (raw `VK_INSERT` = 0x2D) | none |
| Shift+A | `'a'` | `'a'` | `'A'` (`charactersIgnoringModifiers` keeps Shift) |
| Keypad Enter | none | `RETURN` | `RETURN` |

Win32 returned the virtual-key code itself for any key it did not name, and
VK codes overlap ASCII, so they turned into wrong characters. The Cocoa
release edge could also disagree with its press (`'A'` down, `'a'` up when
Shift was released first), which breaks rule (a) of the keyboard contract in
`platform_internal.h`. None of this could be caught on Linux, because the code
that decided lived in files Linux never compiles.

---

## Decision Drivers

1. A claim of support must be something CI checks, or it should not be made.
2. Most of the stack is developed and verified on Linux. Every line of policy
   that only compiles on Windows or macOS is a line nobody tests.
3. Keep the mechanism as small as the gap: no new abstraction layer, no new
   public API.

---

## Architectural Decisions

### 1. Three support tiers, defined by CI gates

| Tier | Gate |
|---|---|
| **Builds** | native compile on the OS; `unit`, `e2e`, `lint` suites green |
| **Renders** | + the `integration` suite on the OS (GPU canvas vs the CPU oracle, [ADR-0019](0019-canvas-backend-seam-and-cpu-backend.md)) |
| **Conforms** | + backend conformance on the OS: a real window, native input injected, the resulting events and presented pixels checked |

A platform's tier is the highest gate its CI job runs green, and documentation
and release notes use only these names. A gate that needs a device must
**fail** without one: a lane that exercises the GPU sets
`OPTICS_TEST_REQUIRE_GPU=1`, and the shared test-device helper
(`tests/support/gfx_test.c`) then aborts with the gfx diagnostic instead of
letting the test skip. Green made of skips is not a gate.

At this decision:

- Linux: **Renders** (`ci.yml`, lavapipe), but only from the commit that added
  `OPTICS_TEST_REQUIRE_GPU`. Before it, the Linux lane pointed
  `VK_ICD_FILENAMES` at `lvp_icd.x86_64.json`, which Ubuntu 24.04's Mesa
  renamed to `lvp_icd.json`. Every GPU test skipped and the job stayed green.
- Windows: **Renders** (`ci-cross.yml` `windows`, `integration` on MSYS2's Mesa
  lavapipe, the same driver as the Linux lane). First green at commit
  `4b446403` (ci-cross run 47865156476): 60 of 61 GPU tests, `canvas_consistency`
  included. The one skip was `validation`, since the Khronos layer was not yet
  installed; the next commit installs it. Getting there took registering
  lavapipe in the registry, because the elevated runner's loader ignores
  `VK_ICD_FILENAMES`.
- macOS: **Builds**. The `macos` job has never run `integration`, and whether
  a hosted runner exposes a Metal device that MoltenVK can drive is unverified.
  macOS reaches **Renders** when a job proves it, on a hosted runner if one
  does, otherwise on a self-hosted or rented Mac.

The **Conforms** gate (`tests/window/integration/test_window_conformance.c`,
`--suite conformance`, gated by `OPTICS_TEST_REQUIRE_CONFORMS=1`) is now wired
for Linux (headless `sway` + a Wayland virtual pointer) and Windows
(interactive Win32 window + `PostMessageW` pointer/key injection), with
`frame_capture.c` wired into Wayland, Win32, and Cocoa. IME, DPI transitions
and the accessibility bridges on Windows and macOS remain verified by each
backend's own checklist until covered by dedicated conformance cases.

### 2. Backends translate; shared code decides

A backend translation unit reads native events and state and converts them to
Optics types. A decision that every backend must make identically lives in a
platform-neutral TU under `libs/window/src/` with a headless test that runs on
every platform. Existing examples are `platform_input.h` (pointer buttons,
scroll channel and sign), `platform_text.c` (UTF-8 clipping, the text
predicate) and `display_pacer.c` (frame cadence, ADR-0122). This ADR adds the
keymap and makes the rule binding for new backend code.

### 3. Native constants in shared code are pinned by the backend

A shared TU includes no platform header, so it writes the native constants it
needs as numbers, in named typed enums. The backend that does include the
platform header pins each one with `static_assert` against the platform's own
name: `app_wayland.c` against `<xkbcommon/xkbcommon-keysyms.h>`, `app_win32.c`
against `<winuser.h>`, and `app_cocoa.m` against `<HIToolbox/Events.h>` (via
`<Carbon/Carbon.h>`). A wrong number fails the build of exactly the backend it
would break. The Win32 pins are checked on Linux by the zig gate
(`windows-zig-compile-check`). Mutation-tested: changing `VK_ADD` or
`KP_Enter` in `platform_keymap.h` fails `app_win32.c` and `app_wayland.c`
respectively.

### 4. The key-id rule, and its one home

`libs/window/src/platform_keymap.c` is the only mapping from native keys to key
ids. The rule:

1. Named keys map from the native code to their `OPTICS_WINDOW_KEY_*` sentinel.
   Keypad keys report the key they act as: Enter is `RETURN`, digits and
   operators are their ASCII characters, and with Num Lock off the navigation
   keys are the navigation sentinels.
2. Every other key maps from the character it produces **with no modifiers in
   the active layout**. Printable ASCII is the id, with letters folded to
   lowercase. Anything else (a dead key, a non-ASCII character, no character)
   has no id and produces no key event; its text still arrives as committed
   text.

Each backend supplies only the inputs: Wayland the level-0 keysym and the
effective keysym (keypad keys follow the effective one, so Num Lock behaves as
on Win32), Win32 the VK code and `MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR)`, and
Cocoa `keyCode` and `charactersByApplyingModifiers:0`. None of these depends on
modifier state, so press and release always agree. The Cocoa input raises the
minimum macOS to 10.15. That minimum is the build's deployment target
(`optics_macos_min` in the root `meson.build`), and Objective-C compiles with
`-Werror=unguarded-availability-new`, so an API newer than 10.15 used without
an `@available` guard fails the macOS build; the pre-10.15 fallbacks this made
dead are deleted.

`tests/window/test_platform_keymap.c` pins the rule three ways:
- **Closed vocabulary.** A sweep of every keysym below 0x10000, every VK code
  and every Apple key code, crossed with hostile characters, always yields 0,
  printable non-uppercase ASCII or a sentinel.
- **Parity.** A table of physical keys, each written the way all three
  platforms report it, asserts the same id on all three.
- **Regressions.** The divergences in the table above.

### 5. Identical events, native bindings: one key convention

Consistency is not the same as nativeness. The events stay identical
everywhere, but text editing binds them the way the platform does. ui (not
window, which must stay unaware of editing) owns this, through one enum on
`optics_ui_desc`:

```c
typedef enum optics_ui_key_convention : uint32_t {
    OPTICS_UI_KEYS_NATIVE = 0, /* resolved at create: MAC on Apple, else PC */
    OPTICS_UI_KEYS_PC = 1,
    OPTICS_UI_KEYS_MAC = 2,
} optics_ui_key_convention;
optics_ui_key_convention optics_ui_get_key_convention(const optics_ui *ui);
```

| Action | PC | MAC |
|---|---|---|
| shortcuts (select all, copy, cut, paste, undo) | Ctrl+A/C/X/V/Z | Cmd+A/C/X/V/Z |
| redo | Ctrl+Shift+Z, Ctrl+Y | Cmd+Shift+Z |
| word left / right | Ctrl+Left / Ctrl+Right (next word start) | Option+Left / Option+Right (word end) |
| delete word | Ctrl+Backspace / Ctrl+Delete | Option+Backspace / Option+Delete |
| line start / end | Home / End | Cmd+Left / Cmd+Right (also Home / End) |
| document start / end | Ctrl+Home / Ctrl+End | Cmd+Up / Cmd+Down, Cmd+Home / Cmd+End |
| delete to line start / end | — | Cmd+Backspace / Cmd+Delete |

The getter is the single answer to "which modifier is the shortcut
modifier", and `optics_app_opts.key_convention` passes a forced convention
through to the context, so `app`'s own bindings are tested under both
conventions on every platform (`tests/app/test_host_binding.c`). `app`'s devtools hotkey (Ctrl+Shift+I / Cmd+Option+I, ADR-0195)
reads it instead of its own `#if __APPLE__`, so a host that forces a
convention moves every binding together. ui's one platform fact is a
preprocessor check in `native_key_convention`, not a windowing header, so
ui stays headless and both conventions run in the Linux suite
(`tests/ui/test_textedit.c`, `test_key_conventions`).

One gap is identical on every platform and is recorded in
`cross-platform.md` rather than fixed here: shortcuts on non-Latin layouts
have no key id.

---

## Consequences

### Positive

- Every key-mapping decision for all three platforms runs in the Linux unit
  suite. A fourth backend inherits the rule by calling three functions.
- Windows rendering is checked against the CPU oracle on every push, and a
  failure there means a Windows bug, not a driver difference.
- Support claims follow CI. A platform's tier can be read from one table and
  checked against one workflow file.

### Negative & Trade-offs

- **Behaviour change.** Win32 no longer emits key events for keys without an
  id (Page Up, Insert, the OEM keys whose unmodified character is not ASCII),
  and its letter ids now come from the layout character rather than the VK
  code. On a Cyrillic layout `Ctrl+C` previously matched `'c'` on Win32 only;
  it now matches nothing on any backend, as on Wayland and Cocoa (decision 5).
- The Cocoa pins pull in `<Carbon/Carbon.h>` for its constants. Nothing is
  linked from Carbon.
- macOS remains at **Builds**. This ADR does not pretend otherwise.

---

## Rejected Alternatives & Negative Knowledge

### 1. Per-platform golden images for rendering
- **Why considered**: the conventional way to catch platform rendering drift.
- **Why rejected**: ADR-0019 already provides a better oracle. The CPU canvas
  is the same code on every OS, so comparing the GPU output against it needs no
  goldens to maintain, and a mismatch points at the GPU path.

### 2. Positional key ids (scan codes / USB HID usages)
- **Why considered**: layout-independent and trivially identical across
  platforms.
- **Why rejected**: the contract is character-based so that `Ctrl+Z` is the
  key labelled Z on AZERTY. Positional ids would move every shortcut on
  non-QWERTY layouts.

### 3. Keep the per-backend switches and add per-backend tests
- **Why considered**: a smaller diff.
- **Why rejected**: the Win32 and Cocoa switches can only run on their own OS,
  which is exactly the coverage that is missing. Three tables would also keep
  three chances to disagree.

### 4. Wine as the Windows gate
- **Why considered**: it runs Win32 windows on Linux.
- **Why rejected as a gate**: Wine is not Windows, so a green Wine run proves
  Wine's behaviour. It remains useful as a local debugging aid.

### 5. Map Cmd to Ctrl in the Cocoa backend
- **Why considered**: no ui change; `Ctrl+C` code would work on macOS as is.
- **Why rejected**: it destroys information (Ctrl and Cmd are distinct keys
  on a Mac, with distinct meanings), it puts editing policy in window, and it
  cannot express the bindings that differ in shape rather than modifier (word
  end versus next word start, Cmd+Up to the document start).

### 6. Compile-time convention only (`#if __APPLE__` in textedit)
- **Why considered**: no new field.
- **Why rejected**: the Mac bindings could then never run in the Linux suite,
  which is the coverage problem this ADR exists to remove.

### 7. A windowing middleware (GLFW/SDL)
- Rejected by [ADR-0056](0056-win32-cocoa-backends-and-moltenvk.md) and not
  reopened here.

### Negative knowledge
- The C standard leaves the order of equal elements under `qsort` unspecified,
  and it differs by platform: glibc's is a stable merge sort; MSVCRT's and
  Apple's are not. The coverage rasterizer passed a long-stroke test only with
  the stable sort, because an absolute epsilon below float resolution turned
  rounding noise into edge crossings. On Linux, `canvas_cpu_unstable_sort`
  interposes an unstable `qsort` so code that leans on stability fails at home
  too.
- A CI GPU lane that hard-codes an ICD path can go vacuous without failing:
  Mesa's lavapipe ICD is `lvp_icd.x86_64.json` on Fedora and MSYS2 but
  `lvp_icd.json` on Ubuntu 24.04. Lanes find it by glob and require the device.
- CI that fails at Configure hides everything after it. While `spirv-val` was
  missing from every runner, about a dozen real defects accumulated unseen:
  Cocoa code that had never compiled, POSIX-only test code, a line-breaking
  bug, three Vulkan validation errors, and Windows-only path bugs in the lint
  tools.
- `-[NSEvent charactersIgnoringModifiers]` ignores every modifier **except
  Shift**. It is not an unmodified-character source.
- A Win32 VK code is not a character. VK values overlap ASCII (`VK_NUMPAD1` is
  0x61, `'a'`), so passing one through as a key id produces wrong characters.

---

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md),
  [Invariants](../governance.md#evidence-and-invariants)
- Guide: [Cross-platform support](../dev/cross-platform.md)
- Code: `libs/window/src/platform_keymap.{h,c}`,
  `tests/window/test_platform_keymap.c`, `libs/ui/src/widgets/textedit.c`,
  `tests/ui/test_textedit.c`, `.github/workflows/ci-cross.yml`
- ADR Index: [ADR Index](index.md)
