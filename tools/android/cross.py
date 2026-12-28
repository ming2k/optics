#!/usr/bin/env python3
"""Write an arm64-v8a Meson cross file to stdout using an installed NDK."""

import argparse
import os
from pathlib import Path
import subprocess
import sys

NDK_VERSION = "29.0.14206865"
TARGET = "aarch64-linux-android"


def ndk_candidates(args):
    if args.ndk:
        yield args.ndk
        return
    for key in ("NDK_HOME", "ANDROID_NDK_HOME"):
        if os.getenv(key):
            yield Path(os.environ[key])
    if args.sdk:
        yield args.sdk / "ndk" / NDK_VERSION


def check_ndk(toolchain, suffix, api):
    for name in ("clang", "clang++", "llvm-ar", "llvm-strip"):
        if not (toolchain / "bin" / (name + suffix)).is_file():
            return f"missing {name}"
    if not (toolchain / "sysroot/usr/lib" / TARGET / str(api) / "libvulkan.so").is_file():
        return f"no arm64 Vulkan library for API {api}"
    # NDK r28's Clang 19 does not include upstream Clang 19's #embed.
    clang = toolchain / "bin" / ("clang" + suffix)
    result = subprocess.run(
        [clang, f"--target={TARGET}{api}", "-std=c23", "--embed-dir=.",
         "-x", "c", "-fsyntax-only", "-"],
        input=b"#ifndef __has_embed\n#error missing C23 #embed\n#endif\n",
        capture_output=True, timeout=15)
    if result.returncode:
        return "compiler lacks C23 #embed"
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", type=Path, help="require this NDK instead of automatic selection")
    parser.add_argument("--sdk", type=Path,
                        default=os.getenv("ANDROID_HOME") or os.getenv("ANDROID_SDK_ROOT"))
    parser.add_argument("--api", type=int, default=33, help="Android API level (default 33)")
    args = parser.parse_args()
    if args.api < 33:
        parser.error("direct Vulkan 1.3 linking requires Android API 33 or later")
    host = {"linux": "linux-x86_64", "darwin": "darwin-x86_64", "win32": "windows-x86_64"}
    if sys.platform not in host:
        parser.error(f"no NDK host toolchain for {sys.platform}")
    suffix = ".exe" if sys.platform == "win32" else ""
    for candidate in dict.fromkeys(ndk_candidates(args)):
        ndk = candidate.expanduser().resolve()
        if any(c in ndk.as_posix() for c in "'\r\n"):
            parser.error("the NDK path cannot be quoted in a Meson machine file")
        toolchain = ndk / "toolchains/llvm/prebuilt" / host[sys.platform]
        try:
            error = check_ndk(toolchain, suffix, args.api)
        except (OSError, subprocess.TimeoutExpired) as exc:
            error = str(exc)
        if not error:
            break
        print(f"Skipping {ndk}: {error}", file=sys.stderr)
    else:
        parser.error(f"install ndk;{NDK_VERSION} or pass --ndk pointing to a C23 #embed NDK")
    print(f"Android NDK: {ndk}", file=sys.stderr)
    libdir = toolchain / "sysroot/usr/lib" / TARGET / str(args.api)

    print(f"""[constants]
bin = '{toolchain.as_posix()}/bin'
target = '--target={TARGET}{args.api}'

[binaries]
c = [bin / 'clang{suffix}', target]
cpp = [bin / 'clang++{suffix}', target]
ar = bin / 'llvm-ar{suffix}'
strip = bin / 'llvm-strip{suffix}'
pkg-config = 'pkg-config'

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[properties]
android_ndk = '{ndk.as_posix()}'
needs_exe_wrapper = true
pkg_config_libdir = '{libdir.as_posix()}/pkgconfig'

[built-in options]
default_library = 'shared'
libdir = 'lib'

[project options]
text = false

[freetype2:project options]
harfbuzz = 'disabled'
png = 'disabled'

[harfbuzz:project options]
cairo = 'disabled'
freetype = 'enabled'
tests = 'disabled'
utilities = 'disabled'
subset = 'disabled'
raster = 'disabled'
vector = 'disabled'
""")


if __name__ == "__main__":
    main()
