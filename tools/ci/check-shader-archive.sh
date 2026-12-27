#!/usr/bin/env bash
# Exercise a trusted Meson release archive on a Linux builder without Slang.
set -euo pipefail
archive=$(realpath "${1:?Pass the source archive}")
if command -v slangc >/dev/null; then
    echo "Remove slangc from PATH for the consumer check" >&2
    exit 1
fi
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
mkdir "$work/src"
tar xf "$archive" -C "$work/src" --strip-components=1
cd "$work/src"

# Verify every backend, including those this builder cannot execute.
python3 -B - <<'PY'
import json
from pathlib import Path
import sys

sys.path.insert(0, "libs/gfx")
import shaders

version = json.loads((shaders.BUNDLE / "manifest.json").read_text())["version"]
for target in shaders.TARGETS:
    shaders.verify(target, version)
PY

# A fresh cache forces Cargo to configure the unpacked C libraries in auto mode.
export OPTICS_CACHE_DIR="$work/cache" CARGO_TARGET_DIR="$work/target"
cargo build --locked --offline -p optics-app --example hello --features static
find "$OPTICS_CACHE_DIR" -name meson-log.txt -exec grep -h 'Using verified spirv shaders' {} + | grep 'verified'

meson setup "$work/build" -Dshader_mode=precompiled --buildtype=release
meson compile -C "$work/build"
expect_failure() {
    local reason=$1
    shift
    if "$@" >"$work/log" 2>&1 || ! grep -F "$reason" "$work/log"; then
        cat "$work/log" >&2
        echo "Expected rejection for $reason" >&2
        exit 1
    fi
}

# Exercise incremental validation as well as fresh configuration.
printf '\n' >> libs/gfx/include/optics/gfx/shader_abi.h
expect_failure 'Shader bundle sources mismatch' meson compile -C "$work/build"
tar xf "$archive" --strip-components=1 --wildcards '*/libs/gfx/include/optics/gfx/shader_abi.h'
printf 'corrupt' >> libs/gfx/generated/canvas_solid.vert.spv
expect_failure 'Shader checksum mismatch' meson setup "$work/corrupt"
mv libs/gfx/generated "$work/removed"
expect_failure 'manifest.json' meson setup "$work/missing" -Dshader_mode=precompiled
expect_failure 'slangc' meson setup "$work/source" -Dshader_mode=source
