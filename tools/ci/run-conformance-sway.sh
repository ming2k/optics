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

for cmd in sway meson timeout; do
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
# Start the configure-order probe smaller than the full output so its
# fullscreen request causes a real resize on tiling compositors.
cat > "$runtime_dir/sway.conf" <<'EOF'
xwayland disable
output HEADLESS-1 resolution 640x480
for_window [app_id="^org[.]optics[.]configure-order$"] floating enable
EOF

export XDG_RUNTIME_DIR="$runtime_dir"
unset WAYLAND_SOCKET
export WLR_BACKENDS=headless
if [ -z "${VK_DRIVER_FILES:-}" ] && [ -z "${VK_ICD_FILENAMES:-}" ]; then
    icd="$(sh "$(dirname "$0")/find-lavapipe-icd.sh")"
    export VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd"
fi
export OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1
export WLR_LIBINPUT_NO_DEVICES="${WLR_LIBINPUT_NO_DEVICES:-1}"
export WLR_RENDERER="${WLR_RENDERER:-pixman}"

timeout -k 5 150 sway -c "$runtime_dir/sway.conf" &
sway_pid=$!

wl_sock=""
i=0
while [ "$i" -lt 50 ]; do
    wl_sock="$(find "$runtime_dir" -maxdepth 1 -type s -name 'wayland-*' | head -n 1 || true)"
    if [ -n "$wl_sock" ]; then
        break
    fi
    sleep 0.1
    i=$((i + 1))
done

if [ -z "$wl_sock" ]; then
    printf 'run-conformance-sway: timed out waiting for headless sway sockets\n' >&2
    exit 1
fi

WAYLAND_DISPLAY="$(basename "$wl_sock")"
export WAYLAND_DISPLAY
export OPTICS_TEST_REQUIRE_CONFORMS=1
export OPTICS_TEST_VIRTUAL_POINTER=1
export OPTICS_TEST_REQUIRE_FULLSCREEN_RESIZE=1

meson test -C "$build_dir" --suite conformance --print-errorlogs "$@"
