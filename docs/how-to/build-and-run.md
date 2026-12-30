# Build and Run from Source

Follow [Getting started](../tutorials/01-getting-started.md) to install a
C23 compiler, graphics SDK and shader compiler. From the repository root:

```sh
meson setup build -Dtests=true -Dexamples=true
meson compile -C build
meson test -C build --print-errorlogs
```

The default desktop build includes graphics and text. Pass `-Dtext=false`
to omit text. On Linux the [custom effect](write-a-custom-effect.md)
example writes an image without opening a window. For software rendering
see [CPU Canvas](render-on-cpu.md). Choose the [WASI build](render-in-browser.md)
for a browser host.

## Install

```sh
meson setup --reconfigure build --prefix="$PWD/build/sdk" --libdir=lib
meson install -C build
PKG_CONFIG_PATH="$PWD/build/sdk/lib/pkgconfig" pkg-config --cflags --libs optics
```

Graphics clients can depend on `optics-gfx` alone. Use a new prefix after
the Portico split to exclude old headers and package metadata.
