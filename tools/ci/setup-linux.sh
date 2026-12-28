#!/usr/bin/env bash
# Stage the verified Linux Slang distribution for native and cross builds.
set -euo pipefail

compiler=${1:?pass clang-N, gcc-N or cross}
packages=(ninja-build pkg-config)
if [[ $compiler != cross ]]; then
  major=${compiler##*-}
  [[ $major =~ ^[0-9]+$ ]] || exit 2
  packages+=(build-essential libvulkan-dev vulkan-validationlayers mesa-vulkan-drivers spirv-tools
             libfreetype-dev libharfbuzz-dev libfontconfig1-dev libfribidi-dev
             libwayland-dev wayland-protocols libxkbcommon-dev libsystemd-dev dbus-daemon)
  case "$compiler" in
    clang-"$major")
      cxx=clang++-$major
      packages+=("$compiler" lld-"$major" libclang-rt-"$major"-dev)
      # Resolve -fuse-ld=lld against the selected LLVM installation.
      echo "/usr/lib/llvm-$major/bin" >> "$GITHUB_PATH"
      printf 'CC_LD=lld\nCXX_LD=lld\n' >> "$GITHUB_ENV"
      ;;
    gcc-"$major")
      cxx=g++-$major
      packages+=("$compiler" "$cxx")
      ;;
    *) echo "Unsupported CI compiler: $compiler" >&2; exit 2 ;;
  esac
  printf 'CC=%s\nCXX=%s\n' "$compiler" "$cxx" >> "$GITHUB_ENV"
fi

sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends "${packages[@]}"
pipx install 'meson>=1.8.0'
echo "$HOME/.local/bin" >> "$GITHUB_PATH"

cd "$RUNNER_TEMP"
version=2026.21
arch=$(uname -m)
case "$arch" in
  x86_64) sha=691f9341e5bec099eec97ee30a83bcbef541cee7fe3b4de68a821d42f9506c2f ;;
  aarch64) sha=8d5974d27b3d8ce517091482ac154ccc9442b24abb9568e8de739c62f9a638aa ;;
  *) echo "No Slang archive for $arch" >&2; exit 1 ;;
esac
curl -fsSL --retry 3 --max-time 120 -o slang.tar.gz \
  "https://github.com/shader-slang/slang/releases/download/v$version/slang-$version-linux-$arch.tar.gz"
echo "$sha  slang.tar.gz" | sha256sum -c -
mkdir slang
tar xf slang.tar.gz -C slang
"$RUNNER_TEMP/slang/bin/slangc" -version
# The release consumer runs before the staged compiler enters PATH.
if [[ ${2:-} != --stage-slang ]]; then
  echo "$RUNNER_TEMP/slang/bin" >> "$GITHUB_PATH"
fi
