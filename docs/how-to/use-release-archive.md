# Build from a source release without Slang

Choose the maintainer's `optics-VERSION.tar.xz` asset from
[Optics releases](https://github.com/ming2k/optics/releases).
Git checkouts, Cargo Git tags and GitHub's automatic snapshots omit the
built-in shaders. The asset includes the original sources, generated shaders
and matching Rust workspace. Keep these files together.

## Verify and extract

On Linux, start in a new directory. Set the version and obtain the expected
SHA-256 from a trusted release record. For repeat builds, pin it in your
package manifest. A checksum downloaded alongside the archive detects
transfer errors but cannot establish publisher identity on its own.

```bash
set -eu
version=0.0.129
file="optics-$version.tar.xz"
url="https://github.com/ming2k/optics/releases/download/v$version/$file"
curl -fL --retry 3 -o "$file" "$url"
printf '%s  %s\n' "${OPTICS_SHA256:?Set the trusted digest}" "$file" | sha256sum -c -
mkdir optics
tar xf "$file" --strip-components=1 -C optics
test -f optics/libs/gfx/generated/manifest.json
```

## Build the C libraries

Install the [native dependencies](../tutorials/01-getting-started.md#step-1--prepare-the-environment)
including a C23 compiler with `#embed`, Meson, Ninja and pkg-config.
For this library build you can omit Slang and the test tools. Install all
dependencies before disconnecting from the network.

```bash
meson setup build optics --buildtype=release --wrap-mode=nodownload \
  -Dshader_mode=precompiled --prefix="$PWD/prefix" --libdir=lib
meson compile -C build
meson install -C build
PKG_CONFIG_PATH="$PWD/prefix/lib/pkgconfig" pkg-config --modversion optics
```

The version should match the archive. If validation fails, extract a
fresh verified copy. To rebuild shaders after editing sources, install Slang
and configure a separate directory with `-Dshader_mode=source`. Tests and
examples may compile additional shaders.

## Use Cargo offline

Place the application next to `optics/`. Follow the
[Rust path dependency example](use-optics-from-rust.md) and install
libclang for bindgen. Use that same tree for every Optics dependency.
Resolve the application lockfile first. From the application directory,
run `cargo fetch --locked` while online, then `cargo build --frozen` with
the same Cargo cache or a configured vendor directory. The archive supplies
Optics sources. Cargo registry dependencies still need to be staged.

## Package with Flatpak

For a Rust application with a path dependency on `../optics/crates/optics-app`,
place the application sources under `app/` and build from that subdirectory.
Add one Optics entry to the module's `sources` list. Replace the digest
placeholder before building.

```yaml
- type: archive
  url: https://github.com/ming2k/optics/releases/download/v0.0.129/optics-0.0.129.tar.xz
  sha256: REPLACE_WITH_VERIFIED_SHA256
  dest: optics
  strip-components: 1
```

Include the Cargo vendor sources and toolchain in the sandbox. Remove any
second Optics Git source and update the application lockfile for the path
dependency. Run the build without network access. On upgrades, change the
archive URL, digest and application lockfile together.
