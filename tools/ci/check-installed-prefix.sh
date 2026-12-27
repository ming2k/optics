#!/usr/bin/env bash
# Smoke-test a staged Linux or MSYS2 desktop install.
set -euo pipefail
build_dir=${1:-build}
CC=${CC:-cc}
CXX=${CXX:-c++}
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
meson install -C "$build_dir" --destdir="$STAGE/root" --quiet
PCDIR="$(dirname "$(find "$STAGE/root" -name optics.pc | head -n 1)")"
LIBDIR="$(dirname "$PCDIR")"
INCDIR="$(dirname "$(find "$STAGE/root" -path '*/include/optics/optics.h' | head -n 1)")"
INCDIR="$(dirname "$INCDIR")"
version=$(meson introspect --projectinfo "$build_dir" | python3 -c 'import json, sys; print(json.load(sys.stdin)["version"])')
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$STAGE"
export PKG_CONFIG_PATH="$PCDIR"
pc_args=()
link_args=()
if [[ -n ${MSYSTEM:-} ]]; then
  # Relocate the .pc prefix from lib/pkgconfig and find DLLs in bin.
  pc_args+=(--define-prefix)
  export PATH="${INCDIR%/*}/bin:$PATH"
else
  # pkgconf inserts the sysroot verbatim, even when TMPDIR contains spaces.
  export PKG_CONFIG_SYSROOT_DIR=./root
  export LD_LIBRARY_PATH="$LIBDIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  link_args+=("-Wl,-rpath,$LIBDIR")
fi
packages=(optics optics-gfx optics-text optics-window optics-ui optics-app)
for package in "${packages[@]}"; do
    [[ -f "$PCDIR/$package.pc" ]] || { echo "Missing staged $package.pc" >&2; exit 1; }
    pkg-config --print-errors --exact-version="$version" "$package"
done
pkg-config --validate "${packages[@]}"

# Each component must reject a newer dependency even without the umbrella.
for edge in text:gfx window:gfx ui:gfx ui:text app:window app:ui; do
  consumer="optics-${edge%:*}"
  dependency="optics-${edge#*:}"
  sed 's/^Version:.*/Version: 999.0.0/' "$PCDIR/$dependency.pc" > "$dependency.pc"
  if PKG_CONFIG_PATH=".:$PCDIR" pkg-config --exists "$consumer"; then
    echo "$consumer accepted a mismatched $dependency" >&2
    exit 1
  fi
  rm "$dependency.pc"
done

# Compile the in-tree consumers with only the flags from the installed package.
pkg-config "${pc_args[@]}" --cflags --libs optics > ./optics.rsp
c_args=(-std=c23 -Wall -Wextra -Werror -I"$root/tests/support")
"$CC" "${c_args[@]}" -D_POSIX_C_SOURCE=200809L -c "$root/tests/support/optics_test.c" -o ./harness.o

IFS=. read -r major minor patch <<< "$version"
"$CC" "${c_args[@]}" -DOPTICS_PROJECT_VERSION_MAJOR="$major" \
  -DOPTICS_PROJECT_VERSION_MINOR="$minor" -DOPTICS_PROJECT_VERSION_PATCH="$patch" \
  "$root/tests/optics/test_version_lockstep.c" ./harness.o @optics.rsp \
  "${link_args[@]}" -o ./version
./version

"$CC" "${c_args[@]}" "$root/tests/optics/test_optics_facade.c" ./harness.o \
  @optics.rsp "${link_args[@]}" -o ./facade
./facade

"$CXX" -std=c++23 -Wall -Wextra -Wno-missing-field-initializers -Wpedantic -Werror \
  "$root/tests/optics/test_optics_cpp23.cpp" @optics.rsp "${link_args[@]}" -o ./cpp23
./cpp23

# Motion must remain usable without linking any Optics library.
"$CC" "${c_args[@]}" -I"$INCDIR" "$root/libs/ui/tests/test_motion.c" ./harness.o -lm -o ./motion
./motion
