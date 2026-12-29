# Build and Run from Source

This guide takes a source checkout to a running program: configure a build tree,
run each windowed and headless example, read the startup handshake, and tell a
healthy launch from a broken one. It covers the programs this repository ships,
not application code of your own.

Complete [Getting Started](../tutorials/01-getting-started.md) first if the
toolchain is not installed. For what each example teaches, see
[Run and Explore the Examples](run-and-explore-examples.md).

---

## 1. Configure and Build

From the repository root, one build tree covers every C library plus the
examples and tests:

```bash
meson setup build -Dexamples=true -Dtests=true
meson compile -C build
```

`-Dexamples=true` builds the starters under `examples/getting_started/` and the
showcase under `examples/showcase/`. Without it, only the libraries (and, with
`-Dtests=true`, the test binaries) exist. After changing an option or installing
a missing dependency, reconfigure:

```bash
meson setup --reconfigure build -Dexamples=true -Dtests=true
```

Run the commands below from the repository root with the build tree in `build/`.

---

## 2. What the Build Produces

| Binary | Links | Display required |
| :--- | :--- | :--- |
| `build/examples/getting_started/hello_app` | `app`, `ui`, `window` | yes |
| `build/examples/getting_started/canvas_window` | `window`, `gfx` | yes |
| `build/examples/getting_started/shader_window` | `window`, `gfx` | yes |
| `build/examples/getting_started/custom_effect` | `gfx` | no |
| `build/examples/showcase/widget_gallery` | `app`, `ui`, `window` (`text` comes through `ui`) | yes |
| `build/examples/showcase/default_theme` | `app`, `ui`, `window` (`text` comes through `ui`) | yes |

The Vulkan starters `shader_window` and `custom_effect` build on Linux only.
With `-Dtext=false`, Meson omits `hello_app` and both showcases.

`custom_effect` is the supported headless program: it renders offscreen through
the GPU path and writes a PPM. For CPU-only rendering without a Vulkan device,
use the canvas API directly — see [Render on the CPU](render-on-cpu.md) and
[Render Offscreen](render-offscreen.md).

---

## 3. Run the Windowed Programs

The windowed binaries need a live session — Wayland on Linux, DWM on Windows,
Quartz on macOS. All of them run until the window is closed; `Esc` also exits
(`hello_app` and `canvas_window` handle it directly, `widget_gallery` through its
own key map).

A Linux launch with logging enabled can produce the following messages.

```text
[optics_gfx INFO] gfx:0: device created: <GPU> (gfx q=0, xfer q=0, validation=off, headless=no)
[optics_gfx INFO] text:0: <font file> (upem=1000, packed R8 atlas 4096x4096, glyph 'A' = 11x12, 7 fallback face(s))
first frame presented: 1120x760 logical, 2240x1520 device (scale=2.00)
```

The `text:` line appears only for a program that shapes text, so `canvas_window`
(linking `window` + `gfx` only) skips it. The `first frame presented` line proves
presentation reached the compositor: it reports the logical size, the device
extent, and the scale the backend resolved (`2.00` above is a HiDPI monitor). A
run that stalls after `device created` with no `first frame presented` line
failed in surface creation or the first frame, not in the widget code.

`xkbcommon: ERROR: ... No Compose file for locale ...` is environment noise from
a missing locale compose table, not a program failure: dead keys fall through as
ordinary keys in the Wayland backend.

```bash
./build/examples/getting_started/hello_app
```

A window titled "Hello, Optics" opens following the system theme, showing a
greeting, a `Clicked N times` label, and a **Click me** button that increments the
counter on each press.

```bash
./build/examples/getting_started/canvas_window
```

Twelve coloured circles orbit the centre of the window while the pointer drives a
rounded-rectangle proxy. Animating geometry proves the frame cadence is running;
pointer tracking without visible lag proves input folding reached the record
callback. Resizing the window must re-solve the geometry
(`optics_window_get_geometry` inside the record callback) rather than stretch a
cached frame.

```bash
./build/examples/getting_started/shader_window
```

A full-screen animated fragment shader — the shape to copy when you want to write
shader code and see it in a window. The pointer moves the field's centre, and the
frame's own clock drives the animation at the display cadence. Its pipeline is
built from `optics_gfx_frame_get_target_info`, so it draws correctly on an HDR or
RGB10A2 surface and at any device-pixel ratio without a hard-coded container
(ADR-0200). Edit
[`examples/getting_started/shaders/shader_window.frag.slang`](../../examples/getting_started/shaders/shader_window.frag.slang),
then `meson compile -C build` and rerun: that is the whole loop. The host push
struct `shader_window_push` in
[`examples/getting_started/shader_window.c`](../../examples/getting_started/shader_window.c)
checks its size against the shader block with `static_assert`.

```bash
./build/examples/showcase/widget_gallery
```

A resizable sidebar, dark/light polarity toggle, 90 %/100 %/115 % text scales, and
a reduced-motion toggle frame five pages:

| Key | Page | First thing to look at |
| :--- | :--- | :--- |
| `1` | Typography | Shaped Latin, CJK, and BiDi lines; Sans/Serif/Mono switching re-shapes without clipping ascenders or descenders. |
| `2` | Controls | Button variants, checkboxes, segmented density, sliders; text field caret, selection, and clipboard round-trip. |
| `3` | Layout & Data | Closable tab strip, responsive 3-column grid, tree view, sortable/resizable data grid. |
| `4` | Overlays & DnD | Anchored popup menu near a window edge, modal backdrop that blocks the controls underneath, drag source dropped into the target below (per-backend support: [ADR-0086](../adr/0086-cross-platform-drag-and-drop-subsystem.md)). |
| `5` | Motion | Closed-form spring playground (`<optics/ui/motion.h>`); toggle reduced motion and confirm the response snaps. |

`Esc` exits.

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
composite ran in that order. A black or sharp-edged image means the registered
pass was pruned before dispatch: nothing required its output. The full contract,
including that failure mode, is in
[Write a Custom Image Effect](write-a-custom-effect.md) and ADR-0182.

---

## 5. Validation Layers and GPU Selection

Validation is a **descriptor field**, not an environment variable.
`optics_gfx_device_desc.validation` takes `OPTICS_GFX_VALIDATION_AUTO` (the
default in every in-tree host), `_ON`, or `_OFF`. `AUTO` means "on iff the binary
was built without `NDEBUG`", so a `--buildtype=debug` or `debugoptimized` tree
validates and a `release` tree does not.

Enabling validation is not sufficient on its own: gfx creates
`VK_LAYER_KHRONOS_validation` only when the loader enumerates it, and installs a
debug-utils messenger only when the layer was enabled. Confirm the outcome from
the startup line, which always reports the effective state — with the layer
installed, a debug tree prints:

```bash
$ ./build/examples/getting_started/custom_effect /tmp/ce.ppm
[optics_gfx INFO] gfx:0: device created: <GPU> (gfx q=0, xfer q=0, validation=on, headless=yes)
```

`validation=off` in a debug build means the layer is missing — install the
`vulkan-validationlayers` package (or the Vulkan SDK component) rather than
adding a flag. `headless=yes` is informational: it reports the descriptor, not
the absence of a display.

| Variable | Consumer | Effect |
| :--- | :--- | :--- |
| `VK_LOADER_DRIVERS_SELECT` | Vulkan loader | Selects matching driver manifest names, such as `lvp_icd.*` for Lavapipe. |
| `VK_DRIVER_FILES` | Vulkan loader | Uses the specified driver manifest paths. |
| `OPTICS_GFX_GPU_PREFERENCE` | `gfx` device selection | `integrated` / `low-power` biases generic selection toward the iGPU. Ignored when a DRM node is pinned (ADR-0049). |
| `OPTICS_TEXT_FONT` | `text` | Overrides the default (sans-serif) family name before platform discovery. |
| `NO_AT_BRIDGE` | Linux accessibility | Set to `1` to disable the bridge, including explicit bus addresses. |
| `AT_SPI_BUS_ADDRESS` | Linux accessibility | Connect directly to this accessibility bus and bypass session discovery. |
| `OPTICS_WINDOW_A11Y_FORCE`, `GTK_A11Y` | Linux accessibility | Set the first to `1` for immediate activation. When unset, the bridge checks `GTK_A11Y`. Empty, `0` and `none` leave activation to desktop settings (ADR-0103). |

On Linux builds with libsystemd, the startup theme query checks the XDG
Settings portal first. If unavailable, it tries GNOME’s `gsettings` and
falls back to dark if that fails. A successful query can report no
preference. Live updates require the portal and a running window loop.
Color scheme and accessibility preferences have separate callbacks.

To exercise the software Vulkan ICD end to end:

```bash
VK_LOADER_DRIVERS_SELECT='lvp_icd.*' OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1 \
  ./build/examples/getting_started/custom_effect /tmp/lvp.ppm
```

A windowed run on Lavapipe proves the canvas and pipeline path only; interactive
input latency and compositor synchronization are meaningless on a rasterizer.

---

## 6. Read the Output Channels

- **`stdout` belongs to the program.** Libraries never write to it; examples use
  it for their one result line and IPC.
- **`stderr` carries diagnostics.** Pass `optics_gfx_console_logger` as
  `optics_gfx_device_desc.log` to get `[optics_gfx LEVEL] module: ...` lines, and
  call `optics_gfx_get_last_error` after a failure for the message attached to
  the failing call.
- A windowed run that fails early prints the platform failure to `stderr`
  (`optics_gfx_device_create failed`, `compositor missing wl_compositor /
  xdg_wm_base`, …). If `device created` and `first frame presented` both appear
  and the window is still blank, the compositor and GPU path are fine: the
  `record` / `build` callback drew nothing, or drew outside the damage set.

---

## 7. Report a Run Result

A visual or platform-specific failure is only reproducible if the report states
the environment. Use this header:

```text
[Optics run report]
Platform: Linux (Fedora 42) / Windows 11 23H2 / macOS 26+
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
successful `device created` line is a record/build-callback problem, while a
failure before that line is a loader, driver, or compositor problem.

---

## See Also

- [Getting Started](../tutorials/01-getting-started.md) — dependencies, toolchain, and the first build.
- [Run and Explore the Examples](run-and-explore-examples.md) — what each example demonstrates.
- [Write a Custom Image Effect](write-a-custom-effect.md) — the seam the headless example demonstrates.
- [Render on the CPU](render-on-cpu.md) — the canvas path with no Vulkan device.
- [Render Offscreen](render-offscreen.md) — image targets and pixel readback.
