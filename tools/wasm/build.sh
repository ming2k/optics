#!/bin/sh
# Build a clean wasm32-wasip1 SDK in the requested installation prefix.
set -eu

usage() {
    echo "usage: $0 <output-prefix> [cpu|webgpu]" >&2
    exit 2
}

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || [ -z "$1" ]; then
    usage
fi
case ${2-cpu} in
    cpu) webgpu=false ;;
    webgpu) webgpu=true ;;
    *) usage ;;
esac

root=$(CDPATH='' cd "$(dirname "$0")/../.." && pwd)
sdk=${WASI_SDK_PATH:-/opt/wasi-sdk}
if [ ! -x "$sdk/bin/wasm32-wasip1-clang" ]; then
    echo 'Set WASI_SDK_PATH to the WASI SDK installation directory.' >&2
    exit 1
fi
sdk=$(CDPATH='' cd "$sdk" && pwd)
export PATH="$sdk/bin:$PATH"
export LD_LIBRARY_PATH="$sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

mkdir -p -- "$1"
prefix=$(CDPATH='' cd -- "$1" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
trap 'exit 1' HUP INT TERM

meson setup "$build" "$root" --cross-file "$root/tools/wasm/wasip1.ini" \
    --prefix "$prefix" --buildtype release -Dwebgpu="$webgpu"
meson install -C "$build"
