# Setup

Use this guide to prepare a checkout for changes across the Optics monorepo.
The [root README](../../../README.md) contains the shorter build-only path.

## Prerequisites

| Tool | Requirement | Why |
|------|-------------|-----|
| Meson | `>= 1.8.0` | Required by the root `meson.build`. |
| Ninja | Any Meson-supported version | Default build backend. |
| C compiler | GCC `>= 15` or Clang `>= 19` | Shaders are baked into the libraries with C23 `#embed`; configure fails with a clear message on a compiler without it. MSVC `cl` cannot build the tree. |
| `pkg-config` | Any current version | Finds system libraries. |
| Python | 3.9+ for the shader recipes, 3.11+ for the test suite | Runs on the build machine. |
| `slangc` | Slang 2026.17+ (CI pins 2026.21; recent Vulkan SDKs bundle it) | Compiles bundled shaders to SPIR-V, DXIL, and Metal MSL ([ADR-0156](../../adr/0156-slang-first-shader-architecture.md), [ADR-0212](../../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)). |
| DXIL support in Slang | Required for Windows shader checks or explicit DXIL checks | The Linux shader check uses SPIR-V and `spirv-val`. Installing `dxc` does not change test selection. |

**Linux**: the default feature set requires Vulkan headers and loader plus FreeType,
HarfBuzz, Fontconfig, and FriBidi. `slangc` is provided by recent LunarG Vulkan
SDKs or the standalone Slang release. The `window` Wayland backend additionally
requires `wayland-client`, `wayland-cursor`, XKB Common and Wayland protocol
definitions. If any of the first three libraries is missing, Meson builds a
linkable window library with no native event loop. Install `wayland-server`
for the in-process cursor, input method and toplevel tests. The Linux
conformance suite also needs Sway and Lavapipe.

Install `libsystemd` for portal file dialogs, live theme and accessibility
preferences, and AT-SPI. With `dbus-run-session`, the integration suite
checks file selection on a private bus without opening a desktop dialog.

**Windows** requires Direct3D 12 with enhanced barriers, Shader Model 6.6,
DXGI, standalone Slang with DXIL support and modern MinGW-w64 headers.
Use MinGW-w64 GCC 15+ (CI uses MSYS2 UCRT64) or Clang 19+. FreeType/HarfBuzz/FriBidi resolve automatically through the
bundled `subprojects/*.wrap` fallbacks; font discovery uses DirectWrite, so
fontconfig is not needed. When forcing the fallbacks, disable two optional
dependency cycles: `-Dfreetype2:harfbuzz=disabled -Dharfbuzz:cairo=disabled`.
The window backend is Win32 (`win32/run.c`).

**macOS** requires macOS 26+, a Metal 4 GPU, Xcode with the macOS 26 SDK,
standalone Slang and the same three text libraries. Use Homebrew LLVM for
both C and Objective-C (`export CC="$(brew --prefix llvm)/bin/clang"` followed
by `export OBJC="$CC"`) before Meson setup. Font discovery uses CoreText.
The window backend is Cocoa (`cocoa/run.m`); Objective-C is enabled
automatically by the root `meson.build`. See
[Cross-platform](../cross-platform.md) for the full matrix and invariants.

On Debian or Ubuntu, install the development packages with:

```bash
sudo apt-get install -y --no-install-recommends \
  build-essential meson ninja-build pkg-config vulkan-tools \
  libvulkan-dev vulkan-validationlayers mesa-vulkan-drivers \
  libfreetype-dev libharfbuzz-dev libfontconfig1-dev libfribidi-dev \
  libwayland-dev wayland-protocols libxkbcommon-dev \
  libsystemd-dev dbus-daemon spirv-tools sway
```

If the distribution compiler is older than the requirement above, install a
newer GCC or Clang separately and select it with `CC` on the first
`meson setup` invocation.

Runtime file dialogs use an xdg-desktop-portal implementation. It is not a
build dependency.

## Configure

From the repository root, create one build tree for all C libraries, tests,
and examples:

```bash
meson setup build -Dexamples=true -Dtests=true
```

The default root build links `gfx`, `window`, `ui`, and `app` directly; a reduced
feature build may omit the UI stack. Do not install one library before building
the next, and do not configure nested Meson subprojects.

Useful feature options are defined in `meson_options.txt`:

| Option | Default | Effect |
|--------|---------|--------|
| `shader_mode` | `auto` | Use verified archive shaders if present, otherwise compile. Force `source` for development or `precompiled` to require the bundle. |
| `bundle_shaders` | `false` | Generate all backends during [release assembly](release.md#create-the-source-artifact). |
| `text` | `true` | Build the `text` (`liboptics_text`) shaping library. |
| `examples` | `false` | Build all available C examples. |
| `tests` | `false` | Build C tests and benchmarks. |
| `fuzz` | `false` | Build fuzz harnesses (libFuzzer when available). |
| `devtools` | `auto` | Compile in-process runtime DevTools (`auto` = debug builds only). |
| `observe_attribution` | `false` | Compile object-name and creation-site attribution into the observation ledger. |
| `tracy` | `false` | Compile Tracy profiler instrumentation into the libraries. |

Shader origin affects only library built-ins. Archive shaders use release
flags even in debug builds. Select `-Dshader_mode=source` for Vulkan
shader debug information or after editing shader inputs. A corrupt or
incomplete bundle stops configuration in auto and precompiled modes.
The WASI CPU profile skips shader selection entirely.

`gfx` itself has no module switches: every `liboptics_gfx` carries the canvas,
compute and effect modules, so its ABI is identified by its version alone. The
shader options preserve this ABI. The `ui`/`app`
stack is built only when `text` is enabled, so a `gfx`+`window`-only build is
`-Dtext=false`.

The header-only motion vocabulary is `<optics/ui/motion.h>`, part of `ui`; it has
no build option of its own (ADR-0177).

After changing options or installing a missing dependency, reconfigure:

```bash
meson setup --reconfigure build -Dexamples=true -Dtests=true
```

## Build

```bash
meson compile -C build
meson test -C build
```

Run representative binaries from their module directories:

```bash
./build/examples/showcase/widget_gallery
./build/examples/getting_started/custom_effect /tmp/out.ppm
```

The interactive examples need a Wayland session; the headless starter needs no
display. Most `gfx` integration tests can use either a physical Vulkan device or
Lavapipe. For a complete catalog of visual effect demos and UI examples,
see [Run and Explore the Examples](../../how-to/run-and-explore-examples.md); for
per-binary run instructions see [Build and Run from Source](../../how-to/build-and-run.md),
and for the daily edit/debug loop see [Local Development](local-dev.md).

## Build Directory Conventions & Hygiene

Meson enforces out-of-tree builds. Adhere to these conventions to keep the repository root orderly:

- `build/`: The **canonical local development directory** (Debug + tests + examples). Rust crates under `crates/` probe this directory automatically via `optics-build`; the Cargo workspace manifest is at the repository root.
- **Ephemeral matrix builds (`build-fuzz*`, `build-release*`, `build-api*`, etc.)**: Temporary directories created when reproducing CI matrices locally. Treat them as disposable and clean them up after testing:
  ```bash
  rm -rf build-*
  ```

## Editor Setup

Meson writes `build/compile_commands.json`. Point `clangd` at the build tree,
or link the database into the repository root if that path is unused:

```bash
ln -s build/compile_commands.json compile_commands.json
```

The root `.clang-format` defines the C formatting style, enforced by
`./tools/format.sh --check` (CI runs it on every push) and
`./tools/format.sh` reformats the tree in place. Formatting output differs
between clang-format major versions, so the version is pinned: `format.sh`
refuses anything but 22.x (CI runs exactly 22.1.8). Install it with
`pipx install clang-format==22.1.8`, or set `CLANG_FORMAT` to a matching binary.

## Troubleshooting

| Symptom | First check |
|---------|-------------|
| Compiler rejects `#embed` | C23 `#embed` is mandatory; upgrade to GCC >= 15 or Clang >= 19 and select it with `CC=` on the initial `meson setup`. |
| `slangc` not found | Install Vulkan SDK 1.4+ or the pinned Slang release from the official tarball, then ensure `slangc` is in PATH. |
| FreeType, HarfBuzz, Fontconfig, or FriBidi missing | Install the text development packages for a UI build. A deliberately gfx-only build passes `-Dtext=false`, which also disables `ui` and `app`; `window` needs only `gfx`. |
| `window` reports that its backend was skipped | Install Wayland, XKB Common, and Vulkan development files, then reconfigure. |
| Vulkan integration tests skip | Confirm `vulkaninfo --summary` finds a Vulkan 1.3 device or install Lavapipe. |

## See Also

- [Testing](testing.md)
- [Project layout](../project-layout.md)
- [Getting started](../../tutorials/01-getting-started.md)
