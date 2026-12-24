#!/bin/sh
# Run against installed artifacts, without including the source tree.
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || [ "$1" = "--help" ]; then
    cat >&2 <<'HELP'
Usage
    tools/wasm/build.sh /tmp/optics-web webgpu
    tests/gfx/webgpu/run.sh /tmp/optics-web [rust.wasm]

Requires WASI SDK (set WASI_SDK_PATH if outside /opt/wasi-sdk), pkg-config,
timeout, Node.js, playwright-core and its matching Chromium headless shell.
Set PLAYWRIGHT_CORE_PATH to the absolute playwright-core package directory
if Node cannot resolve it locally. The test uses SwiftShader and serves only
the installed assets and the test reactor through Playwright.
HELP
    [ "${1-}" = "--help" ] && exit 0
    exit 2
fi
prefix=$(CDPATH='' cd -- "$1" && pwd)
shift
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
sdk=${WASI_SDK_PATH:-/opt/wasi-sdk}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH
if [ "$(pkg-config --variable=backend optics-gfx)" != webgpu ]; then
    echo "Expected a WebGPU build of optics-gfx under $prefix" >&2
    exit 1
fi
pkg-config --static --libs --cflags optics-gfx > "$tmp/flags"
LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$sdk/bin/wasm32-wasip1-clang" -std=c23 -O2 -Wall -Wextra -Werror -mexec-model=reactor \
        -Wl,-z,stack-size=1048576 "$here/scene.c" "@$tmp/flags" -o "$tmp/scene.wasm"
timeout 60 node "$here/test.mjs" "$(pkg-config --modversion optics-gfx)" "$prefix/share/optics" "$tmp/scene.wasm" "$@"
