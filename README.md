# Optics

A pure C23 2D graphics and UI stack with compile-time native GPU backends.

Optics is a restrained, orthogonal set of five libraries for desktop applications and creative tools: a GPU and CPU 2D vector canvas, text shaping, an immediate-mode UI engine with closed-form analytic motion, native windowing, and an application shell. External asset/document format parsers (PNG/JPEG/SVG/glTF) and branded OS shader packs are deliberately out of scope (ADR-0174). It is pre-1.0: there is no API or ABI stability promise yet.

---

## Highlights

- **C23 throughout**: `-std=c23` with `nullptr`, `{}` zero-initialization, fixed-underlying-type enums, `[[nodiscard]]`, and `#embed` for shaders.
- **Compile-time native GPU backends**. Meson selects Vulkan 1.3+ on Linux and Android, Direct3D 12 on Windows or Metal 4 on macOS. The [platform matrix](docs/dev/cross-platform.md) lists hardware requirements and feature limits.
- **[WebAssembly Canvas](docs/how-to/render-in-browser.md)**. Build static `optics-gfx` and its Rust bindings for `wasm32-wasip1`. Choose CPU rendering or the WebGPU driver with browser presentation.
- **Indexed triangles** on Vulkan and WebGPU. The [indexed pass](docs/reference/api.md#indexed-pass) supports sRGB textures, atlas regions, per-draw fragment programs and depth testing. Color shaders can read an optional projected depth texture. Canvas can draw an overlay in the same frame.
- **CPU canvas backend**: a software rasterizer (`<optics/gfx/canvas_cpu.h>`) behind the same canvas API, for headless rendering, pixel tests, and CI. It is also the reference the GPU path is measured against.
- **Immediate-mode UI over a retained core**: Flex and Grid layout, overlay z-bands, damage tracking, per-context format-agnostic vector icons, zero steady-state frame allocations, an accessibility tree, and header-only closed-form analytic motion (`ui`, `<optics/ui/motion.h>`).
- **Native windowing**: Wayland, Win32, Cocoa and Android backends (`window`), strictly graphics-API-agnostic; see [Platforms](#platforms) for how each is verified.
- **Use what you need**: `window` + `gfx` is a window with a canvas and no UI toolkit; `ui` runs headless with no window system; `app` joins them.
- **Rust ecosystem**: orthogonal `optics-*` safe wrappers and `optics-*-sys` bindgen crates under `crates/`, symmetric 1:1 with `libs/` under a single repository-root Cargo workspace (ADR-0169, ADR-0176).

---

## Architecture

One foundation library, three orthogonal libraries that build on it, and one shell that joins the UI engine to the window. All libraries use canonical semantic names under the unified `optics` namespace (ADR-0170, ADR-0174, ADR-0177). Dependencies point one way:

| Library | Depends on | Role |
| :--- | :--- | :--- |
| **`gfx`** (`liboptics_gfx`) | Native GPU API | Rendering foundation: compile-time native GPU backend (Vulkan 1.3+ / D3D12 / Metal 4, ADR-0212), 2D canvas (GPU and CPU backends), Vulkan compute and image effects, analytic curve kernel, SDF, color management. One library, one ABI, no optional modules. |
| **`text`** (`liboptics_text`) | gfx | Text: HarfBuzz shaping, layout metrics, glyph atlas. |
| **`window`** (`liboptics_window`) | gfx | Platform shell: native window, event pump, frame cadence, clipboard, IME, dialogs, accessibility bridge. |
| **`ui`** (`liboptics_ui`) | gfx, text | UI engine: immediate-mode API, layout, widgets, per-context vector icons, header-only motion vocabulary (`<optics/ui/motion.h>`), snapshots, semantic tree. Headless. |
| **`app`** (`liboptics_app`) | window, ui | Application shell: runs an `optics_ui` context in an `optics_window`. |

```text
app ──┬──► window ───────────────► gfx
      └──► ui ────► text ────────► gfx
```

`window` never includes a UI header and `ui` never includes a windowing header. The UI layer plugs into the frame loop through one interface, [`<optics/window/host.h>`](libs/window/include/optics/window/host.h), which `app` implements for `ui`.

---

## Quick Start

We recommend Clang 19 or newer for development. GCC 15 or newer is also
supported. Meson checks the selected compiler for C23 and `#embed`.
See [toolchain setup](docs/dev/guides/setup.md#configure) to select a
compiler and linker before creating the build directory.

### Building the libraries without Slang

Download the maintainer's `optics-VERSION.tar.xz` release asset.
[Verify and unpack the archive](docs/how-to/use-release-archive.md), then
run these commands from its root.

```bash
meson setup build --buildtype=release -Dshader_mode=precompiled
meson compile -C build
```

The archive includes the Rust workspace for [path dependencies](docs/how-to/use-optics-from-rust.md).
Git checkouts and GitHub's automatic snapshots omit the generated shaders.
They require Slang for native builds. Tests and examples can also compile
their own shaders.

### Building from Source

Optics uses [Meson](https://mesonbuild.com/) and Ninja for fast, cross-platform builds:

```bash
# Configure the build with examples enabled
meson setup build -Dexamples=true

# Compile
meson compile -C build
```

### Running the Flagship Showcases (`examples/showcase/`)

- **Widget Gallery** (Typography, Controls, Layout & Data, Overlays & DnD, Motion):
  ```bash
  ./build/examples/showcase/widget_gallery
  ```
- **Default Theme Audit** (zero-override Dark/Light stock theme inspection):
  ```bash
  ./build/examples/showcase/default_theme
  ```

### Running Minimal Starters (`examples/getting_started/`)

- **Minimal GUI App** (`app` + `ui`): `./build/examples/getting_started/hello_app`
- **Canvas Window without UI** (`window` + `gfx`): `./build/examples/getting_started/canvas_window`
- **Fragment Shader Window** (Linux) (`window` + `gfx`): `./build/examples/getting_started/shader_window` — a full-screen fragment shader in a live window, with the target format read from the frame rather than hard-coded ([ADR-0200](docs/adr/0200-frame-target-info-and-caller-owned-pipeline-starter.md))
- **Custom Image Effect** (Linux) (`gfx`): `./build/examples/getting_started/custom_effect out.ppm` — capture → blur → your own compute pass on the published bindless contract ([how-to](docs/how-to/write-a-custom-effect.md))

---

## Platforms

Optics targets three desktop platforms plus an experimental Android profile
from one codebase. CI runs real-window conformance on Wayland and Win32.
macOS CI is disabled. Metal 4 rendering and presentation still require
verification on hardware. See the
[cross-platform verification matrix](docs/dev/cross-platform.md#support-tiers).

| Platform | Windowing Backend | Graphics Backend | Font Discovery |
| :--- | :--- | :--- | :--- |
| **[Android](docs/how-to/run-on-android.md)** (experimental) | NativeActivity, arm64-v8a, API 33+ | Vulkan 1.3+ | AFontMatcher |
| **Linux** | Wayland (native) | Vulkan 1.3+ / DRM | Fontconfig |
| **Windows** | Win32 | Direct3D 12 (SM 6.6, enhanced barriers) | DirectWrite |
| **macOS** | Cocoa (Objective-C) | Metal 4 (macOS 26+) | CoreText |

---

## Documentation

Comprehensive guides, references, and design specifications are located in [`docs/`](docs/index.md):

- **[Getting Started Tutorial](docs/tutorials/01-getting-started.md)**: Step-by-step introduction to building and running your first app.
- **[Interactive Examples Guide](docs/how-to/run-and-explore-examples.md)**: In-depth exploration of available showcase binaries and controls.
- **[Design Philosophy](docs/explanation/design-philosophy.md)**: Core architectural principles, orthogonality, and widget model.
- **[Application Architecture](docs/explanation/application-architecture.md)**: System layer boundaries, resource lifecycles, and event flow.
- **[API Reference](docs/reference/api.md)**: Symbol specifications, headers, and ABI contracts.

For contributions, see the [engineering documentation](docs/dev/index.md)
and [project governance](docs/governance.md).

---

## License

This project is licensed under the [MIT License](LICENSE).
