#!/usr/bin/env bash
# Configure the Ubuntu runner for native Meson builds. Keep the WASI SDK isolated.
set -euo pipefail

compiler=${1:?pass clang-N or gcc-N}
major=${compiler##*-}
[[ $major =~ ^[0-9]+$ ]] || exit 2
case "$compiler" in
  clang-"$major")
    cxx=clang++-$major
    packages=(clang-"$major" lld-"$major" libclang-rt-"$major"-dev)
    ;;
  gcc-"$major")
    cxx=g++-$major
    packages=(gcc-"$major" g++-"$major")
    ;;
  *) echo "Unsupported CI compiler: $compiler" >&2; exit 2 ;;
esac

sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends \
  build-essential "${packages[@]}" ninja-build pkg-config \
  libvulkan-dev vulkan-validationlayers mesa-vulkan-drivers spirv-tools \
  libfreetype-dev libharfbuzz-dev libfontconfig1-dev libfribidi-dev \
  libwayland-dev wayland-protocols libxkbcommon-dev libsystemd-dev
sudo python3 -m pip install --break-system-packages --ignore-installed 'meson>=1.8.0'

{
  echo "CC=$compiler"
  echo "CXX=$cxx"
  if [[ $compiler == clang-* ]]; then
    # Resolve -fuse-ld=lld against the selected LLVM installation.
    echo "/usr/lib/llvm-$major/bin" >> "$GITHUB_PATH"
    echo 'CC_LD=lld'
    echo 'CXX_LD=lld'
  fi
} >> "$GITHUB_ENV"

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
# The release archive check first builds as a consumer without Slang.
if [[ ${2:-} != --stage-slang ]]; then
  echo "$RUNNER_TEMP/slang/bin" >> "$GITHUB_PATH"
fi
