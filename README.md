# Optics

**Graphics infrastructure for interactive software.**

Optics provides a C23 rendering foundation and text engine with Rust bindings.
Use it for offscreen rendering, a game with its own window loop or an interactive
application. Scene traversal, asset decoding and application policy belong to
the caller. The sibling project [Portico](https://github.com/ming2k/portico)
provides native windows, widgets and an application host.

## Libraries

| Package | What it provides |
| --- | --- |
| [optics-gfx](libs/gfx/include/optics/gfx.h) | GPU devices and surfaces, 2D vector Canvas on CPU and GPU, indexed geometry, compute, image effects, geometry and color management |
| [optics-text](libs/text/include/optics/text.h) | Font discovery, HarfBuzz shaping, paragraph layout, caret geometry and glyph atlases |

The [indexed pass](docs/reference/api.md#indexed-pass) on Vulkan and WebGPU
accepts depth-tested geometry, textures and caller fragment programs.
Canvas can overlay that geometry before a single present. The host supplies
native handles and schedules frames. Optics owns GPU resources, swapchains
and submission.

## Quick start

From this checkout, with a [C23 toolchain and shader compiler](docs/dev/guides/setup.md):

```sh
meson setup build -Dtests=true -Dexamples=true
meson compile -C build
meson test -C build
OPTICS_BUILD_DIR="$PWD/build" cargo test --workspace --locked
```

Set `-Dtext=false` for gfx alone. Neither configuration builds Portico or
requires a Wayland client. To consume the installed SDK use
`pkg-config --cflags --libs optics` and `<optics/optics.h>`, or choose a
single component. The [Rust guide](docs/how-to/use-optics-from-rust.md)
covers direct crate dependencies. For a build without Slang use a
[verified source release](docs/how-to/use-release-archive.md).

## Migration

Windowing, UI, motion and application hosting have moved to the separate
Portico repository. Replace the old app, ui and window packages and imports
with `portico-app`, `portico-ui` and `portico-window`. Use
`<portico/portico.h>` for a native application. Graphics and text retain
their Optics names. Rebuild all generated bindings when changing versions.

## Platforms

Linux and Android use Vulkan, Windows uses Direct3D 12 and macOS targets
Metal 4. The [browser profile](docs/how-to/render-in-browser.md) supports
CPU Canvas or WebGPU. See [verification limits](docs/dev/cross-platform.md).
macOS CI remains disabled.

## Documentation

Start with the [guides](docs/index.md), [API reference](docs/reference/api.md)
or [engineering documentation](docs/dev/index.md). Changes follow
[project governance](docs/governance.md). The [MIT license](LICENSE) applies.
