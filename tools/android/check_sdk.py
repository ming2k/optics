#!/usr/bin/env python3
"""Link an API 33 consumer using only the installed five-library Android SDK."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

from verify import (ACCESSIBILITY, ACTIVITY, EDITOR, api33_libdir, output, require,
                    verify_elf, verify_imports)

# Allowed Optics dependencies, including transitive dependencies which can
# appear directly in DT_NEEDED when the linker retains them.
MODULES = {"gfx": (), "window": ("gfx",), "text": ("gfx",), "ui": ("gfx", "text"),
           "app": ("window", "ui", "text", "gfx")}


def check_framework(directory):
    # The installed files are the consumer's only source for the Activity,
    # Java services and the rules preserving names looked up through JNI.
    source = Path(__file__).resolve().parents[2] / "libs/window/android"
    files = [Path("consumer-rules.pro")]
    for name in (ACTIVITY, EDITOR, ACCESSIBILITY):
        files.append(Path("java", *name.split(".")).with_suffix(".java"))
    for path in files:
        installed = directory / path
        require(installed.is_file() and installed.resolve().is_relative_to(directory.resolve())
                and installed.stat().st_size and installed.read_bytes() == (source / path).read_bytes(),
                f"missing or stale SDK file {path}")
    require(not list(directory.rglob("OpticsChecks*")), "instrumentation in shared SDK")


def check_flags(flags, lib):
    # A stray -I/-L or an absolute object can make the consumer link against
    # the developer's checkout even with PKG_CONFIG_LIBDIR set correctly.
    required = {f"-I{lib.parent / 'include'}", f"-L{lib}", *(f"-loptics_{m}" for m in MODULES)}
    require(required.issubset(flags), f"incomplete SDK flags: {sorted(required.difference(flags))}")
    for flag in flags:
        require(flag in required or flag in ("-lm", "-pthread", "-lvulkan")
                or flag.startswith("-DOPTICS_"), f"non-SDK consumer flag {flag}")


@contextmanager
def staged_sdk(build):
    info = json.loads((build / "meson-info/intro-compilers.json").read_bytes())
    compiler = info["host"]["c"]["exelist"]
    tools = Path(compiler[0]).parent
    platform = api33_libdir(tools)
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        subprocess.run(["meson", "install", "-C", build, "--skip-subprojects", "--no-rebuild",
                        "--destdir", stage], check=True, timeout=60)
        metadata, = stage.rglob("optics.pc")
        lib = metadata.parent.parent
        check_framework(lib.parent / "share/optics/android")
        names = {f"liboptics_{m}.so" for m in MODULES}
        require({p.name for p in lib.glob("*.so*")} == names, "incomplete or unexpected shared SDK")
        dependencies = {}
        for module, deps in MODULES.items():
            name = f"liboptics_{module}.so"
            require((lib / name).resolve().parent == lib.resolve(), f"unpackaged SDK file {name}")
            report = output(tools / "llvm-readelf", "-h", "-lW", "-d", "-n", lib / name)
            dependencies[name] = verify_elf(report, name, platform, {f"liboptics_{dep}.so" for dep in deps})
            require(not re.search(r"\((?:RUNPATH|RPATH)\)", report), f"runtime search path in {name}")
        verify_imports(tools, lib, dependencies)
        exports = output(tools / "llvm-nm", "-D", "--defined-only", lib / "liboptics_text.so")
        require(not re.search(r"^\S+\s+\w\s+(?:FT_|hb_|fribidi_)", exports, re.M),
                "private font symbols exported by liboptics_text.so")
        # Exclude build tree, system .pc files and compiler search overrides.
        env = {k: v for k, v in os.environ.items() if not k.startswith("PKG_CONFIG_")
               and k not in ("CPATH", "C_INCLUDE_PATH", "LIBRARY_PATH")}
        env["PKG_CONFIG_LIBDIR"] = str(metadata.parent)
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--define-prefix", "--cflags", "--libs", "optics"],
            text=True, env=env, timeout=10))
        check_flags(flags, lib)
        source = stage / "consumer.c"
        source.write_text("""
#include <optics/optics.h>
#include <optics/window/android.h>
int main(void) {
    int major, minor, patch;
    optics_gfx_version(&major, &minor, &patch);
    optics_ui_version(&major, &minor, &patch);
    optics_text_version(&major, &minor, &patch);
    optics_window_android_bind(nullptr);
    return optics_app_run(nullptr);
}
""", encoding="utf-8")
        subprocess.run([tools / "clang", "--target=aarch64-linux-android33", "-std=c23", "-Werror",
                        "-Wl,--no-undefined", source, *flags, "-o", stage / "consumer"],
                       check=True, env=env, timeout=30)
        yield lib


if __name__ == "__main__":
    with staged_sdk(Path(sys.argv[1]).resolve()) as installed:
        print(f"Verified SDK in {installed}")
