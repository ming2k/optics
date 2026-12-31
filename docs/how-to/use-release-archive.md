# Build from a source release without Slang

Choose the maintainer's `optics-VERSION.tar.xz` asset from
[Optics releases](https://github.com/formastack/optics/releases).
Git checkouts, Cargo Git tags and GitHub's automatic snapshots omit the
built-in shaders. The asset includes the original sources, generated shaders
and matching Rust workspace. Keep these files together. The v0.0.137 tag
predates the Portico split. Use the archive for the exact revision you
target. For unreleased changes, build [from source](build-and-run.md).

## Verify and extract

On Linux, start in a new directory. Set the version and obtain the expected
SHA-256 from a trusted release record. For repeat builds, pin it in your
package manifest. A checksum downloaded alongside the archive detects
transfer errors but cannot establish publisher identity on its own.

```bash
set -eu
version=${OPTICS_VERSION:?Set the published version without the v prefix}
file="optics-$version.tar.xz"
url="https://github.com/formastack/optics/releases/download/v$version/$file"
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
and configure a separate directory with `-Dshader_mode=source`. Tests may
compile additional shaders.

## Use Cargo offline

Place the application next to `optics/`. Follow the
[Rust path dependency example](use-optics-from-rust.md) and install
libclang for bindgen. Use that same tree for every Optics dependency.
Resolve the application lockfile first. From the application directory,
run `cargo fetch --locked` while online, then `cargo build --frozen` with
the same Cargo cache or a configured vendor directory. The archive supplies
Optics sources. Cargo registry dependencies still need to be staged.

### Prepare a locked Rust application

For a Git dependency on Optics 0.0.138 or later, use
[`tools/prepare-source.py`](../../tools/prepare-source.py) from a trusted
Optics checkout. The standalone script requires Python 3.11 or newer.
It reads the application's `Cargo.lock`, including indirect dependencies,
and requires one Optics release tag or full revision across the SDK.

Run this from the application directory with the trusted archive digest.
The preparation step downloads the matching release using curl. To start
from an existing archive offline, add `--archive /path/to/optics-VERSION.tar.xz`
and omit the fetch if the other packages are already cached.

```bash
set -eu
config=$(python3 ../optics/tools/prepare-source.py target/optics-"$OPTICS_SHA256" \
  --sha256 "$OPTICS_SHA256")
cargo --config "$config" fetch --locked
cargo --config "$config" build --release --frozen
```

Preparation verifies the archive before extracting into a temporary
directory and publishing the completed tree. It checks the workspace
and shader versions. Releases with a `REVISION` file also have to match
the commit in the lockfile. For 0.0.138, independently verify that the
archive digest and locked commit belong to the same release.

You can pin the digest in `[workspace.metadata.optics]` as `sha256` in
the `Cargo.toml` next to the lockfile and omit `--sha256`. Pass `--offline`
to require an existing cache or a local archive even on first use.

Reusing the directory verifies the saved archive and extracted files
offline. Keep native build outputs elsewhere. A changed or incomplete
directory fails validation. Choose a fresh directory to recover. The
printed config uses an absolute path and leaves local Cargo settings
unchanged. Neither a Cargo build script nor Meson fetches shaders.

### Keep a Git dependency and lockfile

In archives containing `crates/*/.cargo-checksum.json`, Cargo can resolve
the Git source directly from the extracted workspace. Check for
`crates/optics-text/.cargo-checksum.json` first. The published 0.0.130
archive and earlier versions lack these files.

Match the Git URL and selector in the application's existing lockfile.
For a tag dependency use the following entry in `.cargo/config.toml`,
substituting the pinned version and extraction directory. For a revision
dependency such as Portico's graphics workspace, replace the `tag` line
with `rev = "FULL_COMMIT_ID"`. The archive must come from that same
commit. Cargo distinguishes a tag and a revision even at the same commit.

```toml
[source.optics]
git = "https://github.com/formastack/optics"
tag = "vVERSION"
replace-with = "optics-archive"

[source.optics-archive]
directory = "optics/crates"
```

Here the archive sits in `optics/` inside the application root. Optics
crates explicitly name their own workspace to preserve dependency inheritance. Keep its
workspace manifest and native sources together. Leave `OPTICS_SOURCE_DIR`
and `OPTICS_BUILD_DIR` unset. The Rust packages retain their Git identities
in the lockfile. Use `cargo metadata --frozen --format-version=1` to check
that their manifest paths lead into the archive. Verify the archive digest
separately because Cargo's file checksums only cover the crate directories.

## Package with Flatpak

For a Rust application with a path dependency on `../optics/crates/optics-text`,
place the application sources under `app/` and build from that subdirectory.
Add one Optics entry to the module's `sources` list. Replace VERSION and the digest
placeholder before building.

```yaml
- type: archive
  url: https://github.com/formastack/optics/releases/download/vVERSION/optics-VERSION.tar.xz
  sha256: REPLACE_WITH_VERIFIED_SHA256
  dest: optics
  strip-components: 1
```

For a Git-pinned application, instead extract into `optics/` under the
application root and configure the directory source above. Keep registry
vendoring separate. Omit all Optics copies, manifest rewrites and Git
downloads from the vendor sources. Keep the original Git lockfile.

Include the remaining Cargo vendor sources and toolchain in the sandbox. Run the build without network access. On upgrades, change the
archive URL, digest and application lockfile together.
