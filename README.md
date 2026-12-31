# Optics

**Graphics infrastructure for interactive software.**

Optics renders geometry, images and text through C23 libraries with Rust
bindings. Draw to an offscreen image, present to a window you already own,
or combine a depth-tested scene with a Canvas overlay.

## Choosing an integration

| What you need | Start with |
| --- | --- |
| Render an image or shape text without opening a window | [CPU Canvas](docs/how-to/render-on-cpu.md), [offscreen rendering](docs/how-to/render-offscreen.md) or `optics-text` |
| Render in your own game engine or application host | [Optics frame and surface APIs](docs/explanation/application-architecture.md) |
| Open native windows, process input, play audio or read controllers | [Portico](https://github.com/formastack/portico), which can run independently of Optics |
| Build a native application with Optics drawing and widgets | Portico's optional render adapter, UI toolkit and application shell |

Optics and Portico are sibling projects. Optics builds independently.
The application owns its scene, assets, navigation and persistent data.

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

Graphics and text retain their Optics names. For code that previously
used Optics window, UI or app packages, follow the
[Portico migration guide](https://github.com/formastack/portico#migrate-an-existing-client).
Choose `portico-window` for a custom renderer, `portico-render` for an
Optics Canvas, or `portico-app` for the widget application shell. Rebuild
consumers and generated bindings against matching headers and libraries.

## Platforms

Linux and Android use Vulkan, Windows uses Direct3D 12 and macOS targets
Metal 4. The [browser profile](docs/how-to/render-in-browser.md) supports
CPU Canvas or WebGPU. See [verification limits](docs/dev/cross-platform.md).
macOS CI requires a manual run with explicit repository owner approval.

## Documentation

Start with the [guides](docs/index.md), [API reference](docs/reference/api.md)
or [engineering documentation](docs/dev/index.md). Changes follow
[project governance](docs/governance.md). The [MIT license](LICENSE) applies.
