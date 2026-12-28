#!/usr/bin/env python3
"""Check a dedicated Android runner and its explicitly assigned physical devices."""

import argparse
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

from build import ROOT
from verify import LAYER, api33_libdir, require, verify_elf, verify_imports, verify_layer


def _path(name, *, private=False):
    path = Path(os.environ.get(name, ""))
    require(path.is_absolute(), f"set {name} to an absolute path")
    try:
        path = path.resolve(strict=True)
        if private:
            require(not path.is_relative_to(ROOT), f"keep {name} outside the checkout")
        if name == "ANDROID_HOME":
            require(path.is_dir(), "ANDROID_HOME must point to the Android SDK")
        else:
            require(path.is_file() and path.stat().st_size, f"{name} must point to a nonempty file")
    except (OSError, RuntimeError):
        raise SystemExit(f"Cannot access {name}") from None
    return path


def _run(step, *args):
    # ADB and signing tools can repeat the serial, local paths or key metadata
    # in diagnostics. Never forward their output or exception arguments to CI.
    try:
        result = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True,
                                text=True, check=True, timeout=30)
        return result.stdout.rstrip("\n")
    except (OSError, UnicodeError, subprocess.SubprocessError):
        raise SystemExit(f"Android runner check failed: {step}") from None


def read_config(name):
    def unique(pairs):
        result = dict(pairs)
        require(len(pairs) == len(result), f"duplicate key in {name}")
        return result

    path = _path(name, private=True)
    try:
        return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)
    except (OSError, ValueError, RecursionError):
        raise SystemExit(f"Cannot read {name} as JSON") from None


def _inventory():
    devices = read_config("OPTICS_ANDROID_DEVICES")
    require(isinstance(devices, dict) and devices, "configure at least one Android device")
    for name, serial in devices.items():
        require(re.fullmatch(r"[a-z][a-z0-9-]{0,39}", name), "invalid Android device label")
        require(isinstance(serial, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*(?::[0-9]{1,5})?", serial)
                and serial.lower() != "unknown", "provide exactly one ADB serial per device")
        require(not serial.startswith("emulator-"), "emulators cannot qualify a physical device")
    require(len(set(devices.values())) == len(devices), "duplicate Android device serial")
    require(devices.keys().isdisjoint(devices.values()), "use anonymous labels unrelated to serials")
    return devices


def check_awake(name, serial):
    adb = _path("ANDROID_HOME") / "platform-tools/adb"
    power = _run(f"{name} power state", adb, "-s", serial, "shell", "dumpsys", "power")
    require(re.search(r"(?m)^\s*mWakefulness=Awake\s*$", power),
            f"{name} must stay awake and unlocked throughout the lab run")


def _probe(adb, name, serial):
    def query(*args):
        return _run(f"{name} ADB {' '.join(args)}", adb, "-s", serial, *args)

    def prop(key):
        return query("shell", "getprop", key)

    require(query("get-state") == "device", f"{name} is offline or unauthorized")
    require(query("get-serialno") == serial, f"{name} did not match the selected device")
    require(prop("ro.kernel.qemu") in ("", "0") and prop("ro.boot.qemu") in ("", "0")
            and not prop("ro.hardware").lower().startswith(("goldfish", "ranchu", "cutf", "vbox", "qemu")),
            f"{name} reports virtual hardware")
    require(prop("ro.product.cpu.abilist").split(",")[0] == "arm64-v8a"
            and query("shell", "uname", "-m") == "aarch64", f"{name} needs native arm64-v8a")
    model = prop("ro.product.model").strip()
    sdk = prop("ro.build.version.sdk")
    page = query("shell", "getconf", "PAGE_SIZE")
    require(model and model.isprintable() and model.lower() != "unknown" and serial not in model,
            f"{name} has no usable model")
    require(re.fullmatch(r"[0-9]{2,3}", sdk) and int(sdk) >= 33, f"{name} needs Android API 33+")
    require(page in ("4096", "16384"), f"{name} needs 4 KiB or 16 KiB pages")
    check_awake(name, serial)
    return {"model": model, "sdk": int(sdk), "page_size": int(page)}


def discover():
    """Validate all labels before contacting any device. Serials remain private to the runner."""
    devices = _inventory()
    adb = _path("ANDROID_HOME") / "platform-tools/adb"
    return {name: (serial, _probe(adb, name, serial)) for name, serial in devices.items()}


def _ndk_bin(sdk):
    # Use the packager's NDK search order, C23 #embed and Vulkan probes.
    cross = _run("NDK r29 with C23 #embed and API 33", sys.executable, "-B",
                 ROOT / "tools/android/cross.py", "--sdk", sdk)
    selected = re.search(r"^android_ndk = '([^']+)'$", cross, re.M)
    require(selected, "missing NDK in cross file")
    ndk = Path(selected[1])
    try:
        revision = (ndk / "source.properties").read_text(encoding="utf-8")
    except (OSError, UnicodeError):
        raise SystemExit("Cannot read the selected NDK revision") from None
    require(re.search(r"^Pkg\.Revision\s*=\s*29\.", revision, re.M), "select Android NDK r29")
    return ndk / "toolchains/llvm/prebuilt/linux-x86_64/bin"


def _check_layer(ndk_bin):
    layer = _path("OPTICS_ANDROID_VALIDATION_LAYER")
    report = _run("validation layer ELF", ndk_bin / "llvm-readelf", "-h", "-lW", "-d", "-n", layer)
    deps = verify_elf(report, LAYER, api33_libdir(ndk_bin))
    symbols = _run("validation layer exports", ndk_bin / "llvm-nm", "-D", "--defined-only", layer)
    try:
        verify_layer(symbols, layer.read_bytes())
    except OSError:
        raise SystemExit("Cannot read OPTICS_ANDROID_VALIDATION_LAYER") from None
    try:
        verify_imports(ndk_bin, layer.parent, {layer.name: deps})
    except (SystemExit, OSError, subprocess.SubprocessError):
        raise SystemExit("Cannot link the validation layer against Android API 33") from None


def _check_signing(sdk, tools):
    key = _path("OPTICS_ANDROID_TEST_KEY", private=True)
    _run("disposable optics-debug key", "keytool", "-list", "-keystore", key, "-alias", "optics-debug",
         "-storepass", "android")
    # Listing a certificate does not establish that the private key can sign.
    # Match build.py's signer arguments without its fallback key generation.
    with tempfile.TemporaryDirectory() as tmp:
        unsigned, aligned, signed = (Path(tmp) / name for name in ("probe.apk", "aligned.apk", "signed.apk"))
        _run("Android platform 36 and aapt2", tools / "aapt2", "link", "-I",
             sdk / "platforms/android-36/android.jar", "--manifest",
             ROOT / "examples/android/AndroidManifest.xml", "-o", unsigned)
        _run("16 KiB zipalign", tools / "zipalign", "-P", "16", "4", unsigned, aligned)
        _run("test signing", tools / "apksigner", "sign", "--ks", key, "--ks-pass", "pass:android",
             "--v1-signing-enabled", "false", "--out", signed, aligned)
        _run("test signature verification", tools / "apksigner", "verify", signed)


def check_host():
    require(sys.platform == "linux" and platform.machine() == "x86_64", "use a Linux x64 runner")
    sdk = _path("ANDROID_HOME")
    tools = sdk / "build-tools/36.0.0"
    for binary in (sdk / "platform-tools/adb", tools / "dexdump"):
        require(binary.is_file() and os.access(binary, os.X_OK), f"install {binary.name} in the Android SDK")
    version = re.match(r"(\d+)\.(\d+)", _run("Meson", "meson", "--version"))
    require(version and tuple(map(int, version.groups())) >= (1, 8), "install Meson 1.8+")
    for name in ("git", "ninja", "pkg-config"):
        _run(name, name, "--version")
    _run("Slang", "slangc", "-version")
    _run("Python Pillow", sys.executable, "-B", "-c", "from PIL import Image")
    for name in ("java", "javac"):
        version = re.match(r"\S+ (\d+)", _run(f"{name} 17+", name, "--version"))
        require(version and int(version[1]) >= 17, f"install {name} 17+")
    _run("Android build-tools 36.0.0", tools / "d8", "--version")
    _check_layer(_ndk_bin(sdk))
    _check_signing(sdk, tools)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host-only", action="store_true", help="skip inventory and device probes")
    args = parser.parse_args()
    check_host()
    print("Android runner host checks passed")
    if not args.host_only:
        print(f"Android device checks passed for {len(discover())} selected device(s)")


if __name__ == "__main__":
    main()
