#!/usr/bin/env python3
"""Build a signed Android debug APK or an unsigned release APK for external signing."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from verify import CHECKS, DEMO, LAYER, NATIVE_ACTIVITY, PACKAGE, verify_apk

ROOT = Path(__file__).resolve().parents[2]
ANDROID = "{http://schemas.android.com/apk/res/android}"


def run(*args):
    subprocess.run(args, check=True, cwd=ROOT, timeout=900)


def build_native(out, sdk, canvas, release):
    out.mkdir(parents=True, exist_ok=True)
    cross = out / "android.ini"
    machine = subprocess.check_output([sys.executable, ROOT / "tools/android/cross.py", "--sdk", sdk],
                                      timeout=60)
    if cross.exists() and cross.read_bytes() != machine:
        sys.exit("cross toolchain changed, choose a fresh output directory")
    if not cross.exists():
        cross.write_bytes(machine)
    build = out / ("canvas" if canvas else "ui")
    setup = ["--reconfigure"] if (build / "build.ninja").exists() else []
    run("meson", "setup", *setup, build, ROOT, "--cross-file", cross,
        "--buildtype=release" if release else "--buildtype=debugoptimized",
        "-Db_ndebug=if-release", "-Ddefault_library=static", "-Dexamples=true",
        "-Ddevtools=disabled", "-Dtext=" + ("false" if canvas else "true"))
    run("meson", "compile", "-C", build, "optics_demo")
    compilers = json.loads((build / "meson-info/intro-compilers.json").read_text())
    return build, Path(compilers["host"]["c"]["exelist"][0]).parent


def write_manifest(path, canvas, checks):
    ET.register_namespace("android", ANDROID[1:-1])
    manifest = ET.parse(ROOT / "examples/android/AndroidManifest.xml")
    if canvas:
        manifest.find("application").set(ANDROID + "hasCode", "false")
        manifest.find("application/activity").set(ANDROID + "name", NATIVE_ACTIVITY)
    elif checks:
        ET.SubElement(manifest.getroot(), "instrumentation",
                      {ANDROID + "name": CHECKS, ANDROID + "targetPackage": PACKAGE})
    manifest.write(path, encoding="utf-8", xml_declaration=True)


def build_dex(stage, tools, jar, release, tests):
    sources = sorted((ROOT / "libs/window/android/java/org/optics/window").glob("*.java"))
    if not sources:
        sys.exit("OpticsActivity sources missing")
    classes = stage / "classes"
    classes.mkdir()
    run("javac", "--release", "17", "-encoding", "UTF-8", "-classpath", jar, "-d", classes,
        *sources, *tests)
    run(tools / "d8", "--lib", jar, "--min-api", "33", "--release" if release else "--debug",
        "--output", stage, *sorted(classes.rglob("*.class")))
    if list(stage.glob("*.dex")) != [stage / "classes.dex"]:
        sys.exit("expected one classes.dex")


def sign_debug(tools, key, aligned, apk):
    # Dedicated disposable debug key shared by both variants for adb install -r.
    if not key.exists():
        run("keytool", "-genkeypair", "-keystore", key, "-alias", "optics-debug",
            "-storepass", "android", "-keypass", "android", "-keyalg", "RSA", "-keysize", "2048",
            "-dname", "CN=Optics Debug", "-validity", "3650")
    signer = tools / "apksigner"
    run(signer, "sign", "--ks", key, "--ks-pass", "pass:android", "--v1-signing-enabled", "false",
        "--out", apk, aligned)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="build root (release builds use its release/ subtree)")
    parser.add_argument("--canvas", action="store_true", help="omit Java, text, UI and app")
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--release", action="store_true", help="build an unsigned release APK")
    profile.add_argument("--validation-layer", type=Path, help=f"debug-only arm64-v8a {LAYER}")
    parser.add_argument("--sdk", type=Path, default=os.getenv("ANDROID_HOME") or os.getenv("ANDROID_SDK_ROOT"))
    parser.add_argument("--build-tools", default="36.0.0")
    args = parser.parse_args()
    if not args.sdk:
        parser.error("set ANDROID_HOME or pass --sdk")
    sdk = args.sdk.resolve()
    tools = sdk / "build-tools" / args.build_tools
    jar = sdk / "platforms/android-36/android.jar"
    if not jar.is_file() or not (tools / "aapt2").is_file():
        parser.error(f"install platforms;android-36 and build-tools;{args.build_tools} in {sdk}")

    out = args.output.resolve()
    if args.release:
        out /= "release"
    tests = []
    checks = not args.canvas and not args.release
    if checks:
        tests = sorted((ROOT / "examples/android/tests").glob("*.java"))
        if not tests:
            parser.error("debug UI requires Android instrumentation sources")
    build, ndk_bin = build_native(out, sdk, args.canvas, args.release)

    # Build from a clean class path, even when switching app/test sources.
    # Publish only the APK that passed verification. Meson keeps the unstripped library.
    with tempfile.TemporaryDirectory(dir=build) as directory:
        stage = Path(directory)
        run(ndk_bin / "llvm-strip", "--strip-unneeded", "-o", stage / DEMO,
            build / "examples/android" / DEMO)
        manifest = stage / "AndroidManifest.xml"
        write_manifest(manifest, args.canvas, checks)
        if not args.canvas:
            build_dex(stage, tools, jar, args.release, tests)
        unsigned = stage / "unsigned.apk"
        aligned = stage / "aligned.apk"
        debug = [] if args.release else ["--debug-mode"]
        run(tools / "aapt2", "link", "-I", jar, "--manifest", manifest, *debug, "-o", unsigned)
        with zipfile.ZipFile(unsigned, "a") as package:
            package.write(stage / DEMO, "lib/arm64-v8a/" + DEMO)
            if not args.canvas:
                package.write(stage / "classes.dex", "classes.dex")
            if args.validation_layer:
                package.write(args.validation_layer, "lib/arm64-v8a/" + LAYER)
        run(tools / "zipalign", "-P", "16", "4", unsigned, aligned)
        if args.release:
            apk = aligned
            target = build / "optics-unsigned.apk"
        else:
            apk = stage / "signed.apk"
            sign_debug(tools, out / "debug.keystore", aligned, apk)
            target = build / "optics.apk"
        verify_apk(apk, tools, ndk_bin, canvas=args.canvas, release=args.release,
                   layer=bool(args.validation_layer), checks=checks)
        apk.replace(target)
    print(target)


if __name__ == "__main__":
    main()
