#!/bin/sh
# Compile and run a consumer using only the installed WASI SDK and its .pc file.
set -eu

case "${2-}:$#" in
    cpu:2|webgpu:2|webgpu:3) ;;
    *)
        echo "usage: $0 <prefix> cpu | <prefix> webgpu [rust.wasm]" >&2
        [ "${1-}" = --help ] && exit 0
        exit 2 ;;
esac

prefix=$(CDPATH='' cd -- "$1" && pwd)
backend=$2
shift 2
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH
if [ "$(pkg-config --variable=backend optics-gfx)" != "$backend" ]; then
    echo "Expected a $backend build of optics-gfx under $prefix" >&2
    exit 1
fi

here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
sdk=${WASI_SDK_PATH:-/opt/wasi-sdk}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

# A response file preserves quoted flags for installation paths with spaces.
pkg-config --static --libs --cflags optics-gfx > "$tmp/flags"
reactor="$tmp/test.wasm"
source="$here/test_cpu.c"
if [ "$backend" = webgpu ]; then
    source="$here/../webgpu/scene.c"
    echo '-Wl,-z,stack-size=1048576' >> "$tmp/flags"
fi
LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$sdk/bin/wasm32-wasip1-clang" -std=c23 -O2 -Wall -Wextra -Werror \
        -mexec-model=reactor "$source" "@$tmp/flags" -o "$reactor"

if [ "$backend" = cpu ]; then
    node "$here/test_cpu.mjs" "$reactor"
else
    timeout 60 node "$here/../webgpu/test.mjs" "$(pkg-config --modversion optics-gfx)" \
        "$prefix/share/optics" "$reactor" "$@"
fi
