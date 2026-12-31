#!/usr/bin/env bash
# Exercise a trusted Meson release archive on a Linux builder without Slang.
set -euo pipefail
archive=$(realpath "${1:?Pass the source archive}")
prepare=$(realpath tools/prepare-source.py)
if command -v slangc >/dev/null; then
    echo "Remove slangc from PATH for the consumer check" >&2
    exit 1
fi
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
expect_failure() {
    local reason=$1
    shift
    if "$@" >"$work/log" 2>&1 || ! grep -F "$reason" "$work/log"; then
        cat "$work/log" >&2
        echo "Expected rejection for $reason" >&2
        exit 1
    fi
}

mkdir -p "$work/app/optics"
tar xf "$archive" -C "$work/app/optics" --strip-components=1
cd "$work/app/optics"

# Verify every backend, including those this builder cannot execute.
python3 -B - <<'PY'
import json
import runpy
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, "libs/gfx")
import shaders

version = tomllib.loads(Path("Cargo.toml").read_text())["workspace"]["package"]["version"]
checksums = runpy.run_path("tools/ci/cargo-directory.py")["checksums"]
for manifest in Path("crates").glob("*/Cargo.toml"):
    root = manifest.parent
    if json.loads((root / ".cargo-checksum.json").read_text()) != checksums(root):
        sys.exit(f"Invalid Cargo directory source: {root}")

for target in shaders.TARGETS:
    shaders.verify(target, version)
PY

# A fresh cache forces Cargo to configure the unpacked C libraries in auto mode.
export OPTICS_CACHE_DIR="$work/cache" CARGO_TARGET_DIR="$work/target"
# A graphics-only consumer should need neither text nor shared libraries.
# Repeat the identical build to catch scripts watching their own outputs.
check_static_build() {
    local package=$1
    cargo build --frozen -p "$package" --lib --features static
    cargo build --frozen -p "$package" --lib --features static --message-format=json |
        jq -es '[.[] | select(.reason == "compiler-artifact") | .fresh] | length > 0 and all'
}
native_outputs() {
    find "$OPTICS_CACHE_DIR" -type f -name 'liboptics_*' -printf '%f\n' | LC_ALL=C sort
}
check_static_build optics-gfx
test "$(native_outputs)" = liboptics_gfx.a
check_static_build optics-text
diff -u <(printf '%s\n' liboptics_gfx.a liboptics_gfx.a liboptics_text.a) <(native_outputs)

# Resolve a real path dependency outside the distributed workspace. Seed resolution
# with the fetched versions, then require the resulting application lockfile.
mkdir -p "$work/app/src"
cp Cargo.lock "$work/app/"
cat > "$work/app/Cargo.toml" <<'TOML'
[workspace]
exclude = ["optics"]

[package]
name = "consumer"
version = "0.1.0"
edition = "2024"

[dependencies]
optics-text = { path = "optics/crates/optics-text", features = ["static"] }
TOML
cat > "$work/app/src/main.rs" <<'RS'
fn main() {
    assert_eq!(optics_text::gfx::version(), env!("OPTICS_EXPECTED_VERSION"));
}
RS
meson setup "$work/build" -Dshader_mode=precompiled --buildtype=release
version=$(meson introspect --projectinfo "$work/build" | jq -er .version)
(
    cd "$work/app"
    export OPTICS_CACHE_DIR="$work/external-cache" CARGO_TARGET_DIR="$work/external-target"
    cargo metadata --offline --format-version=1 >/dev/null
    OPTICS_EXPECTED_VERSION="$version" cargo run --frozen
    # Model a consumer with a Git lockfile before the release tag exists.
    url=https://github.com/formastack/optics
    commit=$(cat optics/REVISION)
    digest=$(sha256sum "$archive" | cut -d ' ' -f1)
    sed -i "s|path = \"optics/crates/optics-text\"|git = \"$url\", tag = \"v$version\"|" Cargo.toml
    sed -i "/^name = \"optics-/a source = \"git+$url?tag=v$version#$commit\"" Cargo.lock
    # The enclosing workspace must not capture Optics workspace inheritance.
    printf '\n[workspace.metadata.optics]\nsha256 = "%s"\n' "$digest" >> Cargo.toml
    expect_failure 'No staged Optics source' python3 "$prepare" "$work/release" --offline
    config=$(python3 "$prepare" "$work/release" --sha256 "$digest" --archive "$archive")
    # No --archive. The pinned cache must suffice on a disconnected builder.
    test "$(python3 "$prepare" "$work/release" --offline)" = "$config"
    cargo --config "$config" metadata --format-version=1 --frozen | jq -e --arg dir "$work/release/crates/" '
      [.packages[] | select(.name | startswith("optics-"))] |
      length > 0 and all(.[]; .manifest_path | startswith($dir))'
    OPTICS_EXPECTED_VERSION="$version" cargo --config "$config" run --frozen
    grep -rF --include=meson-log.txt 'Using verified spirv shaders' "$OPTICS_CACHE_DIR"
    printf 'modification' >> "$work/release/libs/gfx/meson.build"
    expect_failure 'Modified Optics source' python3 "$prepare" "$work/release" --sha256 "$digest"
    sed -i "s/tag=v$version/rev=$commit/" Cargo.lock
    sed -i "s/tag = \"v$version\"/rev = \"$commit\"/" Cargo.toml
    config=$(python3 "$prepare" "$work/revision" --sha256 "$digest" --archive "$archive")
    cargo --config "$config" metadata --format-version=1 --frozen >/dev/null
    sed -i "s/$commit/0000000000000000000000000000000000000000/g" Cargo.lock
    expect_failure 'revision differs' python3 "$prepare" "$work/wrong" --sha256 "$digest" --archive "$archive"
    test ! -e "$work/wrong"
)

bash tools/ci/check-installed-prefix.sh "$work/build"

# Source mode must bypass even a complete bundle.
expect_failure 'Source shaders require slangc' meson setup "$work/source" -Dshader_mode=source

# Exercise incremental validation as well as fresh configuration.
printf '\n' >> libs/gfx/include/optics/gfx/shader_abi.h
expect_failure 'Shader bundle sources mismatch' meson compile -C "$work/build"
tar xf "$archive" --strip-components=1 --wildcards '*/libs/gfx/include/optics/gfx/shader_abi.h'
printf 'corrupt' >> libs/gfx/generated/canvas_solid.vert.spv
expect_failure 'Shader checksum mismatch' meson setup "$work/corrupt"
rm libs/gfx/generated/canvas_solid.vert.spv
expect_failure 'canvas_solid.vert.spv' meson setup "$work/incomplete"
mv libs/gfx/generated "$work/removed"
expect_failure 'manifest.json' meson setup "$work/missing" -Dshader_mode=precompiled
