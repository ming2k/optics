#!/usr/bin/env bash
# Ubuntu Actions runner, after setup-linux.sh --stage-slang.
set -euo pipefail
cargo fetch --locked
(
    cd "$RUNNER_TEMP"
    curl -fsSL --retry 3 --max-time 120 -o dxc.tar.gz \
        https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/linux_dxc_2026_11_25.x86_x64.tar.gz
    echo "71ee050836a94a9086dd8dfae37c7aa82e7bec55743f4601c3c38d6fb648f005  dxc.tar.gz" | sha256sum -c -
    mkdir dxc
    tar xf dxc.tar.gz -C dxc
)
PATH="$RUNNER_TEMP/slang/bin:$RUNNER_TEMP/dxc/bin:$PATH" LD_LIBRARY_PATH="$RUNNER_TEMP/dxc/lib" \
    bash tools/ci/build-shader-archive.sh build-archive "$@"
# Only namespace setup needs root. Run all archive code as the runner.
sudo unshare --net --setgid "$(id -g)" --setuid "$(id -u)" \
    env PATH="$PATH" HOME="$HOME" CC="$CC" CXX="$CXX" CC_LD="$CC_LD" CXX_LD="$CXX_LD" \
    bash tools/ci/check-shader-archive.sh build-archive/*.tar.xz
(cd build-archive && sha256sum --check ./*.sha256sum)
