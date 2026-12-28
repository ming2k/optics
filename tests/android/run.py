#!/usr/bin/env python3
"""Run one Optics native test from a private temporary directory on an ADB device."""

import os
from pathlib import Path
import re
import subprocess
import sys

SDK = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
ADB = Path(SDK) / "platform-tools/adb" if SDK else "adb"


def run(executable, *libraries):
    test = Path(executable)
    if not re.fullmatch(r"test_[a-z0-9_]+", test.name):
        raise SystemExit("Expected a native test executable")
    if installed := os.environ.get("OPTICS_ANDROID_TEST_LIBDIR"):
        libraries = [Path(installed) / Path(lib).name for lib in libraries]
        if not libraries or not all(lib.is_file() for lib in libraries):
            raise SystemExit("Incomplete staged Android SDK")
    serial = subprocess.check_output([ADB, "get-serialno"], text=True, timeout=10).strip()
    if not serial or serial == "unknown":
        raise SystemExit("Select one Android device")
    os.environ["ANDROID_SERIAL"] = serial
    remote = subprocess.check_output(
        [ADB, "shell", "mktemp", "-d", "/data/local/tmp/optics.XXXXXXXX"],
        text=True, timeout=10).strip()
    if not re.fullmatch(r"/data/local/tmp/optics\.[a-zA-Z0-9]{8}", remote):
        raise SystemExit("Could not create the device test directory")
    try:
        subprocess.run([ADB, "push", test, *libraries, remote + "/"], check=True, timeout=25)
        # Do not forward code 77 (skip) as a green test on a device lane.
        subprocess.run([ADB, "shell", f"cd {remote} && chmod 700 {test.name} && "
                        f"LD_LIBRARY_PATH=. OPTICS_TEST_REQUIRE_GPU=1 timeout 60 ./{test.name}"],
                       check=True, timeout=70)
    finally:
        subprocess.run([ADB, "shell", "rm", "-rf", remote], check=True, timeout=10)


if __name__ == "__main__":
    run(*sys.argv[1:])
