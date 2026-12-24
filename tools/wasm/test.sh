#!/bin/sh
# Exercise the installed CPU SDK as an external C consumer.
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <cpu-prefix>" >&2
    exit 2
fi
prefix=$(CDPATH='' cd -- "$1" && pwd)
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH
if [ "$(pkg-config --variable=backend optics-gfx)" != cpu ]; then
    echo "Expected a CPU build of optics-gfx under $prefix" >&2
    exit 1
fi
tests=$(CDPATH='' cd "$(dirname "$0")/../../tests/gfx/wasm" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
trap 'exit 1' HUP INT TERM

# A response file preserves quoting in pkg-config paths containing spaces.
pkg-config --static --libs --cflags optics-gfx > "$build/flags"
sdk=${WASI_SDK_PATH:-/opt/wasi-sdk}
LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$sdk/bin/wasm32-wasip1-clang" -std=c23 -O2 -Werror \
        -mexec-model=reactor "$tests/test_cpu.c" "@$build/flags" -o "$build/test_cpu.wasm"
node "$tests/test_cpu.mjs" "$build/test_cpu.wasm"
