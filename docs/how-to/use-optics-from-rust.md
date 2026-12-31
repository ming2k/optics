# Use Optics from a Rust Project

Use `optics-gfx` for rendering. Choose `optics-text` if you also need text
shaping and layout. It re-exports the same graphics API as `optics_text::gfx`.
Neither crate requires an application framework or window system.

## 1. Install the prerequisites

Start with the [native toolchain](../tutorials/01-getting-started.md).
Install Rust 1.85 or newer, pkg-config and libclang. Set `LIBCLANG_PATH` to
the directory containing libclang if bindgen cannot locate it.

Use a complete source checkout or a
[verified source release](use-release-archive.md). Only the release archive
includes compiled shaders. To build a Git dependency without Slang,
[prepare the matching release](use-release-archive.md#prepare-a-locked-rust-application)
before invoking Cargo.

## 2. Build the Optics C libraries

For local development, run these commands from the Optics checkout.

```sh
meson setup build
meson compile -C build
export OPTICS_BUILD_DIR="$PWD/build"
```

The default build provides shared libraries and static archives. If you
only depend on `optics-gfx`, you can configure with `-Dtext=false`.
You can also skip this step and let Cargo select an existing installation
or build into a cache as described in step 4.

## 3. Add the dependency

For an application directory beside the `optics/` directory, add this to
the application's `Cargo.toml`.

```toml
[dependencies]
optics-text = { path = "../optics/crates/optics-text", features = ["static"] }
```

The `static` feature embeds both Optics archives. System libraries still
use the platform linker. For a graphics-only application use
`optics-gfx = { path = "../optics/crates/optics-gfx", features = ["static"] }`.

A Git dependency can select the matching revision of the repository.
Pin the same revision for every Optics crate and the C build. The
[crate table](../explanation/rust-bindings.md#crate--subsystem-mapping)
lists the safe and raw interfaces. The crates have a
[publication gate](../explanation/rust-bindings.md#publication-gate).

To verify the text and graphics libraries together, save this as
`src/main.rs`.

```rust
fn main() {
    assert_eq!(optics_text::version(), optics_text::gfx::version());
    println!("Optics {}", optics_text::version());
}
```

## 4. Point the build at the libraries

Each `-sys` crate checks for the exact C package version via pkg-config.
Use matching sources even if two revisions carry the same version.
Choose one selection method and use absolute paths.

| Native libraries | Configuration |
| --- | --- |
| Meson build tree | `OPTICS_BUILD_DIR=/path/to/optics/build` |
| Prebuilt SDK prefix | `OPTICS_PREBUILT_DIR=/path/to/prefix` |
| Installed packages | `OPTICS_USE_INSTALLED=1` and the prefix's pkg-config directory on `PKG_CONFIG_PATH` |
| System packages | `OPTICS_USE_INSTALLED=1` |

For a prefix containing multiple architectures, select the target's
pkg-config directory explicitly. Bindgen normally uses the package's
header paths. Set `OPTICS_SOURCE_DIR` to a matching source root when
vendoring the Rust and C sources separately.

With no overrides, the build scripts try the checkout's `build/` directory
and an exact pkg-config match. If neither is available and the checkout
contains C sources, the scripts run Meson and Ninja in a separate cache.
Set `OPTICS_CACHE_DIR` to relocate it or `OPTICS_NO_AUTO_BUILD=1` to require
an existing build or installation. An explicit build tree must already
contain the matching package metadata and compiled libraries.

Automatic builds compile only the selected link mode. An application using
only `optics-gfx` skips the native text library and its font dependencies.
`optics-text` enables the shared graphics and text build. Raw
`optics-gfx-sys` clients keep text support by default and can set
`default-features = false` for graphics alone. Cargo combines these
requests across the dependency graph.

Automatic builds use Meson's `--wrap-mode=nodownload`. Install the required
development packages first or prepare the native SDK separately.

The cache separates source trees, targets, link modes, components and
compiler settings. Supply a target SDK or Meson build for cross-compilation.
After manually removing a cached SDK, run `cargo clean -p optics-gfx-sys`
to trigger a fresh build.

To share configuration across Cargo and Rust Analyzer, put the paths in
the application's `.cargo/config.toml`.

```toml
[env]
OPTICS_BUILD_DIR = "/path/to/optics/build"
```

## 5. Make the shared libraries loadable

Skip this step for static Optics archives. For a
[shared build](choose-a-static-or-shared-link.md), omit the `static`
feature. The loader needs the library directories at runtime.

For deployed applications, install shared libraries on the system loader
path or package them with the executable. For development on Linux or
macOS, you can forward the non-system library paths from the wrapper.
Use this build dependency in the application's `Cargo.toml`.

```toml
[build-dependencies]
optics-build = { path = "../optics/crates/optics-build" }
```

Add a `build.rs` next to `Cargo.toml`.

```rust
fn main() {
    optics_build::relay_rpaths(&["DEP_OPTICS_TEXT_RS_RPATHS"], false);
}
```

Use `DEP_OPTICS_GFX_RS_RPATHS` instead for a direct graphics dependency.
The relay emits no paths for a static link. On Windows the build scripts
stage DLLs beside the target binaries. Distribute them with the application
or add their directory to `PATH`.

A direct `-sys` dependency also provides the semicolon-separated
`DEP_OPTICS_<MOD>_INCLUDE_PATHS` value to your build script for compiling
C code against the headers used by bindgen.

## 6. Build and run

From the application root, run `cargo run`. The program prints the native
Optics version after verifying that both loaded libraries agree.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| pkg-config cannot find an exact version | Verify the selected component, build path and release in step 4. |
| Bindgen cannot load libclang | Install libclang or set `LIBCLANG_PATH`. |
| A shared object cannot be loaded | Check the runtime paths in step 5. |
| A requested link mode fails | See [link troubleshooting](choose-a-static-or-shared-link.md#troubleshooting). |
