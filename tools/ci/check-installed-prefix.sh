#!/usr/bin/env bash
# Smoke-test a staged Linux or MSYS2 desktop install.
set -euo pipefail
build_dir=${1:-build}
CC=${CC:-cc}
CXX=${CXX:-c++}
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
meson install -C "$build_dir" --destdir="$STAGE/root" >/dev/null
PCDIR="$(dirname "$(find "$STAGE/root" -name optics.pc | head -n 1)")"
LIBDIR="$(dirname "$PCDIR")"
INCDIR="$(dirname "$(find "$STAGE/root" -path '*/include/optics/optics.h' | head -n 1)")"
INCDIR="$(dirname "$INCDIR")"
export PKG_CONFIG_PATH="$PCDIR"
pc_args=()
link_args=()
if [[ -n ${MSYSTEM:-} ]]; then
  # Relocate the .pc prefix from lib/pkgconfig and find DLLs in bin.
  pc_args+=(--define-prefix)
  export PATH="${INCDIR%/*}/bin:$PATH"
else
  export PKG_CONFIG_SYSROOT_DIR="$STAGE/root"
  export LD_LIBRARY_PATH="$LIBDIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  link_args+=("-Wl,-rpath,$LIBDIR")
fi
version=$(meson introspect --projectinfo "$build_dir" | python3 -c 'import json, sys; print(json.load(sys.stdin)["version"])')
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
  sed 's/^Version:.*/Version: 999.0.0/' "$PCDIR/$dependency.pc" > "$STAGE/$dependency.pc"
  if PKG_CONFIG_PATH="$STAGE:$PCDIR" pkg-config --exists "$consumer"; then
    echo "$consumer accepted a mismatched $dependency" >&2
    exit 1
  fi
  rm "$STAGE/$dependency.pc"
done

read -ra cflags <<< "$(pkg-config "${pc_args[@]}" --cflags optics)"
read -ra libs <<< "$(pkg-config "${pc_args[@]}" --libs optics)"
cat > "$STAGE/c23_consumer.c" <<'EOF'
#include <assert.h>
#include <optics/optics.h>
int main(void) {
  int maj = 0, min = 0, pat = 0;
  optics_gfx_version(&maj, &min, &pat);
  assert(maj == OPTICS_GFX_VERSION_MAJOR && min == OPTICS_GFX_VERSION_MINOR && pat == OPTICS_GFX_VERSION_PATCH);
  optics_text_version(&maj, &min, &pat);
  assert(maj == OPTICS_TEXT_VERSION_MAJOR && min == OPTICS_TEXT_VERSION_MINOR && pat == OPTICS_TEXT_VERSION_PATCH);
  optics_window_version(&maj, &min, &pat);
  assert(maj == OPTICS_WINDOW_VERSION_MAJOR && min == OPTICS_WINDOW_VERSION_MINOR && pat == OPTICS_WINDOW_VERSION_PATCH);
  optics_ui_version(&maj, &min, &pat);
  assert(maj == OPTICS_UI_VERSION_MAJOR && min == OPTICS_UI_VERSION_MINOR && pat == OPTICS_UI_VERSION_PATCH);
  (void)optics_gfx_site_label(OPTICS_GFX_SITE_NONE);
  optics_ui_spring s = optics_ui_spring_at(0.0f);
  (void)optics_ui_spring_advance(&s, 1.0f, optics_ui_spring_snappy(), 1.0f / 60.0f, false);
  return 0;
}
EOF
"$CC" -std=c23 -Wall -Wextra -Werror \
  "${cflags[@]}" "$STAGE/c23_consumer.c" "${libs[@]}" \
  "${link_args[@]}" -o "$STAGE/c23_consumer"
"$STAGE/c23_consumer"

cat > "$STAGE/cpp23_consumer.cpp" <<'EOF'
#include <cassert>
#include <optics/optics.h>
int main() {
  int maj = 0, min = 0, pat = 0;
  optics_gfx_version(&maj, &min, &pat);
  assert(maj == OPTICS_GFX_VERSION_MAJOR && min == OPTICS_GFX_VERSION_MINOR && pat == OPTICS_GFX_VERSION_PATCH);
  optics_ui_version(&maj, &min, &pat);
  assert(maj == OPTICS_UI_VERSION_MAJOR && min == OPTICS_UI_VERSION_MINOR && pat == OPTICS_UI_VERSION_PATCH);
  (void)optics_gfx_site_label(OPTICS_GFX_SITE_NONE);
  optics_gfx_rect r = {0.0f, 0.0f, 100.0f, 40.0f};
  optics_gfx_geometry g = optics_gfx_geom_rrect(r, optics_gfx_corner_radii_uniform(8.0f), 0.6f);
  assert(g.kind == OPTICS_GFX_GEOM_RRECT);
  optics_ui_spring s = optics_ui_spring_at(0.0f);
  assert(optics_ui_spring_advance(&s, 1.0f, optics_ui_spring_snappy(), 1.0f / 60.0f, true) == 1.0f);
  return 0;
}
EOF
"$CXX" -std=c++23 -Wall -Wextra -Wno-missing-field-initializers -Wpedantic -Werror \
  "${cflags[@]}" "$STAGE/cpp23_consumer.cpp" "${libs[@]}" \
  "${link_args[@]}" -o "$STAGE/cpp23_consumer"
"$STAGE/cpp23_consumer"

cat > "$STAGE/motion_standalone.c" <<'EOF'
#include <assert.h>
#include <optics/ui/motion.h>
int main(void) {
  optics_ui_spring s = optics_ui_spring_at(0.0f);
  assert(optics_ui_spring_advance(&s, 1.0f, optics_ui_spring_snappy(), 1.0f / 60.0f, true) == 1.0f);
  return 0;
}
EOF
"$CC" -std=c23 -Wall -Wextra -Werror -I"$INCDIR" \
  "$STAGE/motion_standalone.c" -lm -o "$STAGE/motion_standalone"
"$STAGE/motion_standalone"
