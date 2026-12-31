#!/usr/bin/env bash
# Assemble from a clean checkout with the release tools on PATH. Linux x86-64.
set -euo pipefail
out=${1:?Pass a new output directory}
tag=${2:-}
version=$(meson introspect --projectinfo meson.build | jq -er .version)
if [[ -n $tag && ( $tag != "v$version" || ! $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ) ]]; then
    echo "Expected tag v$version, got $tag" >&2
    exit 1
fi
git diff --quiet HEAD -- || { echo "Commit tracked changes before assembly" >&2; exit 1; }
epoch=$(git log -1 --format=%ct)
export SOURCE_DATE_EPOCH=$epoch LC_ALL=C TZ=UTC
umask 022
dxc --version
spirv-val --version
meson --version
tar --version
xz --version
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
name=optics-$version
archive=$name.tar.xz
assemble() {
    local dir=$1
    meson setup "$dir/build" --buildtype=release -Dshader_mode=source -Dbundle_shaders=true
    meson dist -C "$dir/build" --formats gztar --no-tests
    tar xf "$dir/build/meson-dist/$name.tar.gz" -C "$dir"
    git rev-parse HEAD > "$dir/$name/REVISION"
    # Meson stages generated files with wall-clock timestamps and host ownership.
    tar -C "$dir" --sort=name --format=gnu --mtime="@$epoch" --owner=0 --group=0 \
        --numeric-owner --mode='u+rwX,go+rX,go-w' -cf - "$name" |
        xz -T1 -6 > "$dir/$archive"
}

assemble "$work/first"
assemble "$work/repeat"
if ! cmp "$work/first/$archive" "$work/repeat/$archive"; then
    diff -qr "$work/first/$name" "$work/repeat/$name" >&2
    exit 1
fi

# Exercise source selection even with a complete bundle present.
meson setup "$work/source" "$work/first/$name" --buildtype=release -Dshader_mode=source -Dtests=true
meson compile -C "$work/source"
meson test -C "$work/source" --no-rebuild version_lockstep_tree --print-errorlogs
for file in "$work/first/$name"/libs/gfx/generated/*.spv; do
    cmp "$file" "$work/source/libs/gfx/${file##*/}"
done
meson test -C "$work/source" --no-rebuild --suite unit --suite e2e --print-errorlogs
mkdir "$out"
mv "$work/first/$archive" "$out/"
(cd "$out" && sha256sum "$archive" | tee "$archive.sha256sum")
