"""Negative packaging tests. Also runnable on a host without an Android SDK."""

from io import BytesIO
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET
import zipfile

from build import ANDROID, write_manifest
from check_sdk import check_flags, check_framework
from verify import (ACTIVITY, CHECKS, DEMO, LAYER, NATIVE_ACTIVITY, PACKAGE, api33_libdir, output,
                    verify_apk, verify_dex, verify_elf, verify_entries, verify_exports, verify_imports,
                    verify_layer, verify_manifest)


class AndroidPackaging(unittest.TestCase):
    def test_release_rejects_layer_before_build(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / "build"
            result = subprocess.run([sys.executable, "-B", Path(__file__).with_name("build.py"),
                                     out, "--release", "--validation-layer", "layer.so"],
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 2)
            self.assertIn("--validation-layer", result.stderr)
            self.assertFalse(out.exists())

    def test_manifest_variants(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "AndroidManifest.xml"
            for canvas, checks in ((True, False), (False, True), (False, False)):
                write_manifest(path, canvas, checks)
                manifest = ET.parse(path)
                app = manifest.find("application")
                self.assertNotIn(ANDROID + "debuggable", app.attrib)
                self.assertEqual(app.get(ANDROID + "hasCode"), "false" if canvas else "true")
                self.assertEqual(app.find("activity").get(ANDROID + "name"),
                                 NATIVE_ACTIVITY if canvas else ACTIVITY)
                self.assertEqual([test.attrib for test in manifest.findall("instrumentation")],
                                 [{ANDROID + "name": CHECKS, ANDROID + "targetPackage": PACKAGE}]
                                 if checks else [])

    def test_manifest_requires_launcher_lifecycle_and_its_own_metadata(self):
        badging = f"""package: name='{PACKAGE}' compileSdkVersion='36'
minSdkVersion:'33'
targetSdkVersion:'36'
launchable-activity: name='{ACTIVITY}'
  uses-feature: name='android.hardware.vulkan.version' version='4206592'
"""
        namespace = "http://schemas.android.com/apk/res/android"
        tree = f"""  E: manifest (line=2)
      E: application (line=5)
        A: {namespace}:hasCode(0x0101000c)=true
        A: {namespace}:allowBackup(0x01010280)=false
        A: {namespace}:usesCleartextTraffic(0x010104ec)=false
          E: activity (line=6)
            A: {namespace}:name(0x01010003)="{ACTIVITY}"
            A: {namespace}:exported(0x01010010)=true
            A: {namespace}:launchMode(0x0101001d)=2
            A: {namespace}:configChanges(0x0101001f)=0x00001fb0
              E: meta-data (line=7)
                A: {namespace}:name(0x01010003)="android.app.lib_name"
                A: {namespace}:value(0x01010024)="optics_demo"
"""
        verify_manifest(badging, tree, canvas=False, release=True, checks=False)
        for old, new in (("0x00001fb0", "0x00001f30"), ("0x01010010)=true", "0x01010010)=false"),
                         ("0x01010280)=false", "0x01010280)=true"),
                         ("              E: meta-data", "          E: meta-data"),
                         (':value(0x01010024)', ':label(0x01010001)')):
            with self.subTest(old=old), self.assertRaises(SystemExit):
                verify_manifest(badging, tree.replace(old, new), False, True, False)
        debug = badging + "application-debuggable\n"
        runner = f"""      E: instrumentation (line=14)
        A: {namespace}:name(0x01010003)="{CHECKS}"
        A: {namespace}:targetPackage(0x01010021)="{PACKAGE}"
"""
        verify_manifest(debug, tree + runner, False, False, True)
        with self.assertRaisesRegex(SystemExit, "instrumentation target"):
            # Both strings are present, but the test targets a different app.
            verify_manifest(debug, tree + runner.replace(PACKAGE, "wrong") +
                            f'      E: other\n        A: {namespace}:targetPackage(0x00)="{PACKAGE}"',
                            False, False, True)

    def test_debug_ui_cannot_opt_out_of_checks(self):
        for canvas, release, layer, checks in ((False, False, False, False),
                                               (False, True, False, True),
                                               (True, False, False, True),
                                               (True, True, True, False)):
            with self.subTest(canvas=canvas, release=release), self.assertRaises(SystemExit):
                verify_apk(None, None, None, canvas=canvas, release=release, layer=layer, checks=checks)

    def test_apk_payload_is_exact_and_mappable(self):
        library = "lib/arm64-v8a/" + DEMO
        canvas = ["AndroidManifest.xml", "resources.arsc", library]
        ui = [*canvas, "classes.dex"]

        def check(files, *, compressed=None, native_only=False, layer=False, misaligned=None):
            data = BytesIO()
            with zipfile.ZipFile(data, "w") as package:
                for name in files:
                    info = zipfile.ZipInfo(name)
                    if name.endswith(".so"):
                        alignment = 4096 if name == misaligned else 16384
                        info.extra = bytes(-(data.tell() + 30 + len(name)) % alignment)
                    method = zipfile.ZIP_DEFLATED if name == compressed else zipfile.ZIP_STORED
                    package.writestr(info, b"payload", compress_type=method)
                    info.extra = b""  # zipalign padding occurs only in the local header.
            with zipfile.ZipFile(data) as package:
                verify_entries(package, [DEMO, LAYER] if layer else [DEMO], native_only)

        check(canvas, native_only=True)
        check(ui)
        validation = "lib/arm64-v8a/" + LAYER
        check([*ui, validation], layer=True)
        for native in (library, validation):
            with self.subTest(native=native), self.assertRaisesRegex(SystemExit, "16 KiB ZIP"):
                check([*ui, validation], layer=True, misaligned=native)
        for name in (library, "resources.arsc"):
            with self.subTest(name=name), self.assertRaisesRegex(SystemExit, "compressed"):
                check(ui, compressed=name)
        for extra in ("lib/arm64-v8a/" + LAYER, "lib/x86_64/" + DEMO, "classes2.dex", "META-INF/CERT.SF"):
            with self.subTest(extra=extra), self.assertRaisesRegex(SystemExit, "entries"):
                check([*ui, extra])
        with self.assertWarns(UserWarning), self.assertRaisesRegex(SystemExit, "entries"):
            check([*ui, "classes.dex"])
        with self.assertRaisesRegex(SystemExit, "entries"):
            check(canvas)
        with self.assertRaisesRegex(SystemExit, "entries"):
            check(ui, native_only=True)

    def test_ui_dex_requires_services_and_isolates_instrumentation(self):
        def dex_class(name, base, *members):
            header = f"""Class descriptor  : 'Lorg/optics/window/{name};'
  Access flags      : 0x0001 (PUBLIC)
  Superclass        : 'L{base};'
"""
            return header + "".join(f"""      name          : '{field}'
      type          : '{signature}'
      access        : {flags}
""" for field, signature, flags in members)

        ui = (dex_class("OpticsActivity", "android/app/NativeActivity",
                        ("opticsEditor", "Lorg/optics/window/OpticsEditor;", "0x0010"),
                        ("opticsAccessibility", "Lorg/optics/window/OpticsAccessibility;", "0x0010")) +
              dex_class("OpticsEditor", "java/lang/Object",
                        ("nativeEdit", "(JIII[B[BIIII)Z", "0x010a"),
                        ("update", "(JI[BIIIZZZIII)V", "0x0000")) +
              dex_class("OpticsAccessibility", "android/view/accessibility/AccessibilityNodeProvider",
                        ("connect", "(J)V", "0x0002"), ("publish", "(J[B)V", "0x0002"),
                        ("request", "(JJI)Z", "0x0102")))
        instrumentation = dex_class("OpticsChecks", "android/app/Instrumentation",
                                    ("inject", "(Z)V", "0x010a"), ("presented", "(II)Z", "0x010a"))
        verify_dex(ui, checks=False)
        verify_dex(ui + instrumentation, checks=True)
        for name in ("OpticsEditor", "OpticsAccessibility"):
            with self.subTest(name=name), self.assertRaisesRegex(SystemExit, name):
                verify_dex(ui.replace(name, name + "$Nested"), checks=False)
        for old, new in (("opticsEditor", "removed"), ("(JIII[B[BIIII)Z", "(JII[B[BIIII)Z"),
                         ("0x010a", "0x0102"), ("(J[B)V", "(J)V"), ("(JJI)Z", "(JJI)V"),
                         ("(II)Z", "(II)V"), ("(Z)V", "(I)V")):
            with self.subTest(old=old), self.assertRaisesRegex(SystemExit, "incorrect"):
                verify_dex((ui + instrumentation).replace(old, new), checks=True)
        with self.assertRaisesRegex(SystemExit, "OpticsChecks"):
            verify_dex(ui + instrumentation, checks=False)
        with self.assertRaisesRegex(SystemExit, "OpticsChecks"):
            verify_dex(ui, checks=True)

    def test_sdk_requires_installed_framework_and_shrinker_rules(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(__file__).resolve().parents[2] / "libs/window/android"
            directory = Path(temp) / "android"
            shutil.copytree(source, directory)
            check_framework(directory)
            for path in (directory / "consumer-rules.pro", *directory.rglob("*.java")):
                with self.subTest(file=path.name), self.assertRaisesRegex(SystemExit, path.name):
                    path.write_text("stale", encoding="utf-8")
                    check_framework(directory)
                shutil.copyfile(source / path.relative_to(directory), path)

    def test_sdk_consumer_cannot_fall_back_to_build_tree(self):
        for lib in (PurePosixPath("/sdk/lib"), PureWindowsPath("C:/sdk/lib")):
            flags = [f"-I{lib.parent / 'include'}", f"-L{lib}", "-loptics_gfx", "-loptics_text",
                     "-loptics_window", "-loptics_app", "-loptics_ui"]
            check_flags(flags, lib)
            for extra in ("-I/build", "-L/build", "-lfreetype", "/tmp/liboptics.so"):
                with self.subTest(lib=lib, extra=extra), self.assertRaises(SystemExit):
                    check_flags([extra, *flags], lib)
            with self.subTest(lib=lib), self.assertRaises(SystemExit):
                check_flags(flags[:-1], lib)

    def test_validation_layer_cannot_be_an_arbitrary_native_library(self):
        exports = """0001 T vkGetInstanceProcAddr
0002 T vkGetDeviceProcAddr
0003 T vkEnumerateInstanceLayerProperties
"""
        name = b"VK_LAYER_KHRONOS_validation\0"
        verify_layer(exports, name)
        with self.assertRaisesRegex(SystemExit, "layer name"):
            verify_layer(exports, b"VK_LAYER_other\0")
        with self.assertRaisesRegex(SystemExit, "vkGetDeviceProcAddr"):
            verify_layer(exports.replace("vkGetDeviceProcAddr", "removed"), name)

    def test_recovery_exports_are_only_in_instrumented_apks(self):
        entry = "00001000 T ANativeActivity_onCreate\n"
        inject = "00002000 T Java_org_optics_window_OpticsChecks_inject\n"
        presented = "00003000 T Java_org_optics_window_OpticsChecks_presented\n"
        verify_exports(entry, checks=False)
        verify_exports(entry + inject + presented, checks=True)
        with self.assertRaisesRegex(SystemExit, "NativeActivity"):
            verify_exports(inject + presented, checks=True)
        for symbol in (inject, presented):
            with self.subTest(symbol=symbol), self.assertRaisesRegex(SystemExit, "OpticsChecks"):
                verify_exports(entry + symbol, checks=True)
            with self.subTest(symbol=symbol), self.assertRaisesRegex(SystemExit, "OpticsChecks"):
                verify_exports(entry + symbol, checks=False)

    def test_elf_requires_arm64_platform_libraries_and_16k_segments(self):
        report = """Class: ELF64
  Machine: AArch64
  Data: 2's complement, little endian
  Type: DYN (Shared object file)
  LOAD 0x000000 0x000000 0x000000 0x08000 0x08000 R E 0x4000
  LOAD 0x010000 0x014000 0x014000 0x08000 0x08000 RW  0x4000
  0x00001 (NEEDED) Shared library: [libvulkan.so]
  0x0000e (SONAME) Library soname: [liboptics_demo.so]
  Android              0x00000084 NT_ANDROID_TYPE_IDENT
   description data: 21 00 00 00 72 32 39 00
"""
        with tempfile.TemporaryDirectory() as temp:
            platform = Path(temp)
            (platform / "libvulkan.so").touch()
            verify_elf(report, DEMO, platform)
            # The final read-only page must not contain subsequent writable
            # data. A shorter LOAD with no data after RELRO is still safe.
            relro = "  GNU_RELRO 0x010000 0x014000 0x014000 0x01000 0x04000 R 0x1\n"
            verify_elf(report + relro, DEMO, platform)
            unaligned = relro.replace("0x04000", "0x03000")
            with self.assertRaisesRegex(SystemExit, "RELRO"):
                verify_elf(report + unaligned, DEMO, platform)
            shorter = report.replace("0x08000 0x08000 RW", "0x02000 0x03000 RW") + unaligned
            verify_elf(shorter, DEMO, platform)
            with self.assertRaisesRegex(SystemExit, "RELRO"):
                verify_elf(shorter + "  LOAD 0x013000 0x017000 0x017000 0x100 0x100 RW 0x4000\n",
                           DEMO, platform)
            # The official Khronos Android build omits SONAME and targets API 26.
            verify_elf(report.replace("(SONAME)", "absent").replace("21 00", "1a 00"), LAYER, platform)
            for before, after in (("liboptics_demo.so", "wrong.so"), ("little endian", "big endian"),
                                  ("21 00", "23 00"), ("0x4000", "0x6000"),
                                  ("Machine:", "INTERP 0x1000\n  Machine:"),
                                  ("AArch64", "ARM"), ("RW  0x4000", "RW  0x1000"),
                                  ("0x014000", "0x015000"), ("libvulkan.so", "libprivate.so")):
                with self.subTest(after=after), self.assertRaises(SystemExit):
                    verify_elf(report.replace(before, after), DEMO, platform)

    def test_import_checks_only_use_the_declared_dependency_closure(self):
        tools = Path("ndk/bin")
        sdk = Path("sdk/lib")
        platform = api33_libdir(tools)
        dependencies = {"libapp.so": ["libui.so", "libc.so"],
                        "libui.so": ["libgfx.so", "libc.so"],
                        "libgfx.so": ["libvulkan.so"],
                        "libunrelated.so": ["liblog.so"]}
        with patch("verify.subprocess.run") as run:
            run.return_value.returncode = 0
            verify_imports(tools, sdk, dependencies)
        self.assertEqual(run.call_count, len(dependencies))
        links = {}
        for call in run.call_args_list:
            args, = call.args
            self.assertIn("--no-allow-shlib-undefined", args)
            inputs = [path for path in args if isinstance(path, Path) and path.suffix == ".so"
                      and path.parent in (sdk, platform)]
            links[inputs[0].name] = set(inputs)
        self.assertEqual(links["libapp.so"], {sdk / "libapp.so", sdk / "libui.so", sdk / "libgfx.so",
                                              platform / "libc.so", platform / "libvulkan.so"})
        self.assertEqual(links["libgfx.so"], {sdk / "libgfx.so", platform / "libvulkan.so"})

    def test_api33_note_does_not_hide_newer_imports(self):
        # The Android CI job supplies the NDK. Other host test suites need no SDK.
        ndk = os.getenv("NDK_HOME") or os.getenv("ANDROID_NDK_HOME")
        if not ndk:
            self.skipTest("no NDK configured")
        prebuilt = Path(ndk) / "toolchains/llvm/prebuilt"
        tools = next(prebuilt.glob("*/bin"), None)
        if not tools or not (api33_libdir(tools).parent / "34/libandroid.so").is_file():
            self.skipTest("test needs NDK stubs through API 34")
        platform = api33_libdir(tools)
        newer = platform.parent / "34"
        with tempfile.TemporaryDirectory() as tmp:
            lib = Path(tmp) / "libprobe.so"
            # Only the API 34 stubs supply these two symbols. Link them into
            # an otherwise valid API 33 library, then check the final binary.
            source = """
IMPORT int AConfiguration_getGrammaticalGender(void *);
IMPORT int close_range(unsigned, unsigned, int);
int probe(void *config) {
#ifdef OPTIONAL
    if (!AConfiguration_getGrammaticalGender || !close_range)
        return -1;
#endif
    return AConfiguration_getGrammaticalGender(config) + close_range(0, 1, 0);
}
"""
            for weak in (False, True):
                flags = ["-DOPTIONAL", "-DIMPORT=[[gnu::weak]] extern"] if weak else ["-DIMPORT=extern"]
                subprocess.run([tools / "clang", "--target=aarch64-linux-android33", "-shared", *flags,
                                "-std=c23", "-fPIC", "-Wl,-soname,libprobe.so", "-Wl,--no-undefined",
                                "-Wl,-z,max-page-size=16384,-z,common-page-size=16384",
                                "-x", "c", "-", "-x", "none", newer / "libandroid.so",
                                newer / "libc.so", "-o", lib],
                               input=source, text=True, check=True, timeout=30)
                report = output(tools / "llvm-readelf", "-h", "-lW", "-d", "-n", lib)
                deps = {lib.name: verify_elf(report, lib.name, platform)}
                if weak:
                    verify_imports(tools, lib.parent, deps)
                else:
                    with self.assertRaisesRegex(SystemExit, "API 33") as error:
                        verify_imports(tools, lib.parent, deps)
                    self.assertIn("AConfiguration_getGrammaticalGender", str(error.exception))
                    self.assertIn("close_range@LIBC_U", str(error.exception))


if __name__ == "__main__":
    unittest.main()
