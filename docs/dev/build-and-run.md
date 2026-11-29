# Build and Run

This guide covers building a developer tree and running the in-tree binaries: which
ones need a compositor, which are headless, what each prints, and how to recognise a
healthy run. It complements [Setup](setup.md) (dependencies and toolchain) and
[Testing](testing.md) (the automated suites).

---

## 1. Configure and Build

From the repository root, one build tree covers every C library plus the examples,
developer probes, and tests:

```bash
meson setup build -Dexamples=true -Dtests=true
meson compile -C build
```

`-Dexamples=true` builds the two example tiers in `examples/` and the pacing probes
in `tools/probes/` (ADR-0171). Without it, only the libraries and (with
`-Dtests=true`) the test binaries exist. After changing an option or installing a
missing dependency:

```bash
meson setup --reconfigure build -Dexamples=true -Dtests=true
```

Binary paths below are relative to the build directory, `build/` unless you
configured another one. Keep it as the canonical development tree; the Rust crates
under `crates/` probe it through `optics-build`. Ephemeral matrix trees
(`build-release`, `build-asan`, …) are disposable — see
[Setup](setup.md#build-directory-conventions--hygiene).

---

## 2. What the Build Produces

| Binary | Links | Display required |
| :--- | :--- | :--- |
| `build/examples/getting_started/hello_app` | `app`, `ui`, `window` | yes |
| `build/examples/getting_started/canvas_window` | `window`, `gfx` | yes |
| `build/examples/getting_started/custom_effect` | `gfx` | no |
| `build/examples/showcase/widget_gallery` | `app`, `ui`, `window` (`text` comes through `ui`) | yes |
| `build/tools/probes/frame_skip_demo`, `paint_static_demo` | `app`, `ui`, `window`, `gfx` | yes |

The table answers one question only: does this binary need a live session. Concept
coverage and per-binary detail live in
[Run and explore the examples](../how-to/run-and-explore-examples.md); the inventory
itself is owned by the `meson.build` files under `examples/` and `tools/probes/`. Do
not restate it here (ADR-0183).

There is no headless "canvas to PPM" starter. The CPU canvas path ADR-0171 retired
(`headless_canvas`) is covered by the test layers instead — `tests/gfx/unit/` and
`tests/e2e/` rasterize through `<optics/gfx/canvas_cpu.h>` and compare pixels, which
is what a manual run of that binary used to attempt by eye. `custom_effect` is the
supported headless program: it renders offscreen through the GPU path and writes a
PPM.

---

## 3. Run the Windowed Programs

The windowed binaries need a live session — Wayland on Linux, DWM on Windows,
Quartz on macOS. All of them run until the window is closed; `Esc` also exits
(`hello_app` and `canvas_window` handle it directly, `widget_gallery` through its own
key map).

Every windowed host prints a startup handshake, and that handshake is the fastest way
to tell a healthy launch from a broken one:

```text
[optics_gfx INFO] gfx:0: device created: <GPU> (gfx q=0, xfer q=0, validation=off, headless=no)
[optics_gfx INFO] glyph:0: <font file> (upem=1000, packed R8 atlas 4096x4096, glyph 'A' = 11x12, 7 fallback face(s))
first frame presented: 1120x760 logical, 2240x1520 device (scale=2.00)
```

The `glyph:` line appears only for a program that shapes text, so `canvas_window`
(linking `window` + `gfx` only) skips it. The `first frame presented` line is the
one that proves presentation reached the compositor: it reports the logical size, the
device extent, and the scale the backend resolved (`2.00` above is a HiDPI monitor).
A run that stalls after `device created` with no `first frame presented` line failed
in surface creation or the first frame, not in the widget code.

`xkbcommon: ERROR: ... No Compose file for locale ...` is environment noise from a
missing locale compose table, not a program failure: dead keys fall through as
ordinary keys (`libs/window/src/app_wayland.c`).

```bash
./build/examples/getting_started/hello_app
```

A window titled "Hello, Optics" opens following the system theme, showing a greeting,
a `Clicked N times` label, and a **Click me** button that increments the counter on
each press.

```bash
./build/examples/getting_started/canvas_window
```

Twelve coloured circles orbit the centre of the window while the pointer drives a
rounded-rectangle proxy. Animating geometry proves the frame cadence is running;
pointer tracking without visible lag proves input folding reached the record
callback. Resizing the window must re-solve the geometry (`optics_window_get_geometry`
inside the record callback) rather than stretch a cached frame.

```bash
./build/examples/showcase/widget_gallery
```

A resizable sidebar, dark/light polarity toggle, 90 %/100 %/115 % text scales, and a
reduced-motion toggle frame five pages:

| Key | Page | First thing to look at |
| :--- | :--- | :--- |
| `1` | Typography | Shaped Latin, CJK, and BiDi lines; Sans/Serif/Mono switching re-shapes without clipping ascenders or descenders. |
| `2` | Controls | Button variants, checkboxes, segmented density, sliders; text field caret, selection, and clipboard round-trip. |
| `3` | Layout & Data | Closable tab strip, responsive 3-column grid, tree view, sortable/resizable data grid. |
| `4` | Overlays & DnD | Anchored popup menu near a window edge, modal backdrop that blocks the controls underneath, drag source dropped into the target below (see [Cross-platform](cross-platform.md) for per-backend drag-and-drop support). |
| `5` | Motion | Closed-form spring playground (`<optics/ui/motion.h>`); toggle reduced motion and confirm the response snaps. |

`Esc` exits.

### Developer Probes

The probes exist to be read against a profiler, not to be watched:

```bash
./build/tools/probes/frame_skip_demo     # one paint in four, display-locked cadence
./build/tools/probes/paint_static_demo   # animate 1s / static 1s duty cycle
```

Both print counters to `stderr` every couple of seconds. `frame_skip_demo` is the
runtime check for the pacing regression in ADR-0122: ticks must track the display
refresh rate (roughly 120/s on a 120 Hz panel, not hundreds of thousands per second)
while paints/skips hold the requested 1-in-4 duty cycle, and the loop must not
busy-spin a core while the window sits still. `paint_static_demo` proves
`optics_window_record_mark_static` works through the live composer: a static phase
must present far fewer frames than an animating one (ADR-0127). Measure CPU alongside
either probe with `/usr/bin/time -v` or `top -p $(pgrep frame_skip_demo)`.

---

## 4. Run the Headless Program

`custom_effect` needs no display and no compositor: it renders into an offscreen
surface and reads the pixels back to a PPM.

```bash
./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
```

A healthy run prints one line to `stdout` and exits 0:

```text
wrote /tmp/custom_effect.ppm (480x320) — capture -> blur -> custom tint pass -> composite
```

Open the PPM to judge the result. The six coloured tiles it draws must be visibly
blurred and warm-tinted, which proves capture → blur → caller-owned compute pass →
composite ran in that order. A black or sharp-edged image means the registered pass
was pruned before dispatch: nothing required its output. The full contract, including
that failure mode, is in [Write a custom image effect](../how-to/write-a-custom-effect.md)
and ADR-0182.

---

## 5. Validation Layers and GPU Selection

Validation is a **descriptor field**, not an environment variable.
`optics_gfx_device_desc.validation` takes `OPTICS_GFX_VALIDATION_AUTO` (the default in
every in-tree host), `_ON`, or `_OFF`. `AUTO` means "on iff the binary was built
without `NDEBUG`", so a `--buildtype=debug` or `debugoptimized` tree validates and a
`release` tree does not.

Enabling validation is not sufficient on its own: gfx creates
`VK_LAYER_KHRONOS_validation` only when the loader enumerates it, and installs a
debug-utils messenger only when the layer was enabled. Confirm the outcome from the
startup line, which always reports the effective state — with the layer installed, a
debug tree prints:

```bash
$ ./build/examples/getting_started/custom_effect /tmp/ce.ppm
[optics_gfx INFO] gfx:0: device created: <GPU> (gfx q=0, xfer q=0, validation=on, headless=yes)
```

`validation=off` in a debug build means the layer is missing — install the
`vulkan-validationlayers` package (or the Vulkan SDK component) rather than adding a
flag. `headless=yes` is informational: it reports the descriptor, not the absence of a
display.

| Variable | Consumer | Effect |
| :--- | :--- | :--- |
| `VK_ICD_FILENAMES` | Vulkan loader | Pins the driver, e.g. Lavapipe. Applies to every binary and test. |
| `OPTICS_GFX_GPU_PREFERENCE` | `gfx` device selection | `integrated` / `low-power` biases generic selection toward the iGPU. Ignored when a DRM node is pinned (ADR-0049). |
| `OPTICS_TEXT_FONT` | `text` | Overrides the default (sans-serif) family name before platform discovery. |
| `OPTICS_GFX_ALLOW_SOFTWARE_DEVICE` | `tests/gfx/integration/test_device_hardware.c` | Lets the hardware-gate test run on llvmpipe instead of failing by design. It does not affect examples. |
| `GTK_THEME` | `window` theme query | Legacy dark/light hint used when `gsettings` reports nothing. |
| `NO_AT_BRIDGE`, `OPTICS_WINDOW_A11Y_FORCE` | `window` accessibility bridge | Opt out of, or force, the AT-SPI bridge (ADR-0075). |

To exercise the software Vulkan ICD end to end:

```bash
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
  ./build/examples/getting_started/custom_effect /tmp/lvp.ppm
```

A windowed run on Lavapipe proves the canvas and pipeline path only; interactive input
latency and compositor synchronization are meaningless on a rasterizer.

---

## 6. Read the Output Channels

- **`stdout` belongs to the program.** Libraries never write to it (enforced by
  `library_purity`); examples use it for their one result line and IPC.
- **`stderr` carries diagnostics.** Pass `optics_gfx_console_logger` as
  `optics_gfx_device_desc.log` to get `[optics_gfx LEVEL] module: ...` lines, and call
  `optics_gfx_get_last_error` after a failure for the message attached to the failing
  call.
- A windowed run that fails early prints the platform failure to `stderr`
  (`optics_gfx_device_create failed`, `compositor missing wl_compositor /
  xdg_wm_base`, …). If `device created` and `first frame presented` both appear and the
  window is still blank, the compositor and GPU path are fine: the `record` / `build`
  callback drew nothing, or drew outside the damage set.

---

## 7. Pre-Release Smoke Run

From a clean checkout, before tagging:

```bash
# 1. Fresh release configuration (NDEBUG set, so validation=AUTO is off)
git clean -fdx
meson setup build-release --buildtype=release -Dexamples=true -Dtests=true
meson compile -C build-release

# 2. Automated baseline (see Testing for the layer-by-layer gates)
meson test -C build-release --no-suite bench --no-suite fuzz

# 3. Headless run
./build-release/examples/getting_started/custom_effect /tmp/custom_effect.ppm

# 4. Windowed runs
./build-release/examples/getting_started/hello_app            # ~10s: click, Esc
./build-release/examples/getting_started/canvas_window        # ~30s: resize, move the pointer, Esc
./build-release/examples/showcase/widget_gallery              # pages 1-5, drag-and-drop, Esc

# 5. Repeat 3-4 from a debugoptimized tree to run them under validation layers
meson setup build-vk --buildtype=debugoptimized -Dexamples=true
meson compile -C build-vk
./build-vk/examples/getting_started/custom_effect /tmp/ce.ppm   # expect validation=on
```

The release tree proves the shipped configuration; steps 1-4 alone would never
exercise the debug-utils messenger, because `--buildtype=release` sets `NDEBUG` and
`OPTICS_GFX_VALIDATION_AUTO` therefore resolves to off.

Acceptance checklist:

- [ ] Every binary starts within one second on a cold launch.
- [ ] `custom_effect` prints the `wrote ... (480x320)` line, exits 0, and produces a
      blurred, tinted PPM.
- [ ] No debug-utils message, GPU validation error, or leak report reaches `stderr`
      from the `build-vk` (`debugoptimized`) runs of the same binaries.
- [ ] Window resize produces no black frame flash or tearing.
- [ ] Keyboard navigation, pointer clicks, text input, and clipboard round-trip work.
- [ ] Each program exits cleanly on its close button and on `Esc`.

The release build itself, version lockstep, and packaging are covered by
[Release](release.md).

---

## 8. Report a Run Result

A visual or platform-specific failure is only reproducible if the report states the
environment. Use this header:

```text
[Optics run report]
Platform: Linux (Fedora 42) / Windows 11 23H2 / macOS 14.5
Compositor: GNOME 46 (Wayland) / KWin / Sway / DWM / Cocoa
GPU & driver: AMD RX 6800 XT (RADV 24.1.2) / NVIDIA RTX 4080 (555.58) / Lavapipe
Build: meson setup build --buildtype=debugoptimized -Dexamples=true -Dtests=true
Binary: ./build/examples/showcase/widget_gallery
Steps:
  1. Launch, confirm the startup line reports validation=on
  2. Open the page under test (e.g. 4 = Overlays & DnD)
  3. Drag the window across monitors with different scale factors
Observed: <visual artifact, input stall, or crash>
Expected: <correct presentation>
stderr: <log lines, including the device-created line>
```

Report the first failing layer rather than the symptom: a blank window after a
successful `device created` line is a record/build-callback problem, while a failure
before that line is a loader, driver, or compositor problem.

---

## See Also

- [Setup](setup.md) — dependencies, build options, and build-directory hygiene.
- [Testing](testing.md) — automated unit, integration, e2e, benchmark, and fuzz layers.
- [Cross-platform](cross-platform.md) — per-platform backends, invariants, and known feature gaps.
- [Release](release.md) — source release gates and packaging.
- [Run and explore the examples](../how-to/run-and-explore-examples.md) — the public example catalogue.
- [Write a custom image effect](../how-to/write-a-custom-effect.md) — the seam the headless example demonstrates.
