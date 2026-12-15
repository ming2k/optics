#!/bin/sh
# Run the real-window Wayland conformance suite inside an isolated headless
# sway compositor so neither CI nor local desktop sessions ever pop up windows.
#
# Usage: sh tools/ci/run-conformance-sway.sh [build-dir] [meson-test-args...]
set -eu

build_dir="${1:-build}"
if [ "$#" -gt 0 ]; then
    shift
fi

for cmd in sway swaymsg meson; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        printf 'run-conformance-sway: required command not found: %s\n' "$cmd" >&2
        exit 1
    fi
done

runtime_dir="$(mktemp -d)"
sway_pid=""
cleanup() {
    if [ -n "$sway_pid" ]; then
        kill "$sway_pid" 2>/dev/null || true
        wait "$sway_pid" 2>/dev/null || true
    fi
    rm -rf "$runtime_dir"
}
trap cleanup EXIT INT TERM

chmod 700 "$runtime_dir"
printf 'output HEADLESS-1 resolution 640x480\n' > "$runtime_dir/sway.conf"

export XDG_RUNTIME_DIR="$runtime_dir"
export WLR_BACKENDS="${WLR_BACKENDS:-headless}"
export WLR_LIBINPUT_NO_DEVICES="${WLR_LIBINPUT_NO_DEVICES:-1}"
export WLR_RENDERER="${WLR_RENDERER:-pixman}"

sway -c "$runtime_dir/sway.conf" &
sway_pid=$!

wl_sock=""
ipc_sock=""
i=0
while [ "$i" -lt 50 ]; do
    wl_sock="$(find "$runtime_dir" -maxdepth 1 -name 'wayland-*' ! -name '*.lock' | head -n 1 || true)"
    ipc_sock="$(find "$runtime_dir" -maxdepth 1 -name 'sway-ipc.*.sock' | head -n 1 || true)"
    if [ -n "$wl_sock" ] && [ -n "$ipc_sock" ]; then
        break
    fi
    sleep 0.1
    i=$((i + 1))
done

if [ -z "$wl_sock" ] || [ -z "$ipc_sock" ]; then
    printf 'run-conformance-sway: timed out waiting for headless sway sockets\n' >&2
    exit 1
fi

export WAYLAND_DISPLAY="$(basename "$wl_sock")"
export SWAYSOCK="$ipc_sock"
export OPTICS_TEST_REQUIRE_CONFORMS=1
export OPTICS_CONFORMANCE_INJECT_CMD='swaymsg "seat seat0 cursor set 160 120; seat seat0 cursor press button1; seat seat0 cursor release button1"'

meson test -C "$build_dir" --suite conformance --print-errorlogs "$@"
