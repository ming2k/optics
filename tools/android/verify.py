"""Inspect packaged APKs and the native libraries delivered in the Android SDK."""

from pathlib import Path
import re
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

PACKAGE = "org.optics.demo"
NATIVE_ACTIVITY = "android.app.NativeActivity"
ACTIVITY = "org.optics.window.OpticsActivity"
CHECKS = "org.optics.window.OpticsChecks"
EDITOR = "org.optics.window.OpticsEditor"
ACCESSIBILITY = "org.optics.window.OpticsAccessibility"
DEMO = "liboptics_demo.so"
LAYER = "libVkLayer_khronos_validation.so"
PAGE = 16 * 1024
CORE_TESTS = {"device", "wsi", "graphics_pipeline", "compute_golden", "buffer_retire",
              "canvas_render", "canvas_consistency", "android_recovery", "platform_input"}
UPPER_TESTS = {"text_render_pipeline", "textedit", "a11y_activate", "app_headless_gpu"}


def output(*args):
    return subprocess.check_output(args, text=True, timeout=60)


def require(condition, message):
    if not condition:
        raise SystemExit(f"Android verification failed: {message}")


def api33_libdir(ndk_bin):
    return ndk_bin.parent / "sysroot/usr/lib/aarch64-linux-android/33"


def verify_elf(report, name, platform, packaged=()):
    for key, value in (("Class", "ELF64"), ("Type", "DYN"), ("Machine", "AArch64")):
        require(re.search(rf"^\s*{key}:\s+{value}\b", report, re.M), f"{name} is not arm64-v8a")
    require("little endian" in report and not re.search(r"^\s*INTERP\s", report, re.M),
            f"{name} must be a little-endian shared object")
    sonames = re.findall(r"\(SONAME\).*?\[(.*?)\]", report)
    # Khronos' Android layer is distributed without a SONAME.
    require(sonames == [name] or (name == LAYER and not sonames), f"incorrect SONAME for {name}")
    note = re.search(r"NT_ANDROID_TYPE_IDENT\s+description data:\s*((?:[\da-fA-F]{2}\s+){4})", report)
    require(note and 0 < int.from_bytes(bytes.fromhex(note[1]), "little") <= 33,
            f"{name} must target Android API 33 or earlier")
    loads = [line.split() for line in report.splitlines() if line.lstrip().startswith("LOAD ")]
    require(loads, f"{name} has no loadable segments")
    for load in loads:
        offset, address, align = (int(load[i], 16) for i in (1, 2, -1))
        require(align >= PAGE and align.bit_count() == 1 and (offset - address) % align == 0,
                f"{name} needs 16 KiB LOAD alignment")
    # On a 16 KiB device the loader protects the entire final RELRO page.
    # Even a different writable LOAD must stay out of the tail of that page.
    for line in report.splitlines():
        if not line.lstrip().startswith("GNU_RELRO "):
            continue
        fields = line.split()
        end = int(fields[2], 16) + int(fields[5], 16)
        if end % PAGE == 0:
            continue
        for load in loads:
            address, size = int(load[2], 16), int(load[5], 16)
            if "W" in "".join(load[6:-1]):
                require(address >= end + (-end % PAGE) or end >= address + size,
                        f"{name} has writable data on the last 16 KiB RELRO page")
    needed = re.findall(r"\(NEEDED\).*?\[(.*?)\]", report)
    require(needed, f"cannot determine dependencies of {name}")
    for dep in needed:
        require(dep != name and re.fullmatch(r"[^/:\\]+\.so", dep)
                and (dep in packaged or (platform / dep).is_file()),
                f"{name} needs unpackaged {dep}")
    if name in (DEMO, "liboptics_gfx.so"):
        require("libvulkan.so" in needed, f"{name} does not link Vulkan")
    return needed


def verify_imports(ndk_bin, directory, dependencies):
    """Resolve each delivered DSO against its DT_NEEDED closure and API 33 NDK stubs."""
    platform = api33_libdir(ndk_bin)
    with tempfile.TemporaryDirectory() as tmp:
        for name in dependencies:
            # LLD checks a shared object only when all its dependencies are
            # supplied. Unrelated siblings could hide an undeclared import.
            paths = {}
            pending = [name]
            while pending:
                dep = pending.pop()
                if dep in paths:
                    continue
                if dep in dependencies:
                    paths[dep] = directory / dep
                    pending.extend(dependencies[dep])
                else:
                    paths[dep] = platform / dep
            # Use the NDK linker for versioned symbols and optional weak
            # imports. A library's Android note alone cannot detect newer APIs.
            result = subprocess.run(
                [ndk_bin / "ld.lld", "-shared", "--no-allow-shlib-undefined",
                 "-o", Path(tmp) / "probe.so", *paths.values()],
                capture_output=True, text=True, timeout=60)
            require(result.returncode == 0,
                    f"{name} cannot link against Android API 33:\n{result.stderr.strip()}")


def manifest_elements(tree):
    """Retain aapt2's element nesting and associate each Android attribute with its owner."""
    stack = [(-1, ET.Element("document"))]
    for line in tree.splitlines():
        element = re.match(r"^( *)E: ([\w.-]+)", line)
        if element:
            depth = len(element[1])
            while depth <= stack[-1][0]:
                stack.pop()
            stack.append((depth, ET.SubElement(stack[-1][1], element[2])))
        attribute = re.match(r'\s*A: http://schemas.android.com/apk/res/android:(\w+)\(\w+\)=("[^"]*"|\S+)', line)
        if attribute:
            stack[-1][1].set(attribute[1], attribute[2].strip('"'))
    return stack[0][1]


def verify_manifest(badging, tree, canvas, release, checks):
    activity = NATIVE_ACTIVITY if canvas else ACTIVITY
    for marker in (f"package: name='{PACKAGE}'", "compileSdkVersion='36'", "minSdkVersion:'33'",
                   "targetSdkVersion:'36'", f"launchable-activity: name='{activity}'",
                   "uses-feature: name='android.hardware.vulkan.version' version='4206592'"):
        require(marker in badging, f"missing {marker}")
    require(("application-debuggable" in badging) == (not release), "incorrect debuggable flag")
    doc = manifest_elements(tree)
    app = doc.find("manifest/application")
    require(app is not None and app.get("hasCode") == ("false" if canvas else "true"),
            "incorrect hasCode flag")
    require(app.get("allowBackup") == app.get("usesCleartextTraffic") == "false",
            "demo backup and cleartext traffic must be disabled")
    launcher = app.find(f"activity[@name='{activity}']")
    require(launcher is not None and launcher.get("exported") == "true", "launcher is not exported")
    # The window and IME need the same Activity across rotation, density,
    # screen layout, theme and keyboard configuration changes.
    require(launcher.get("launchMode") == "2" and
            int(launcher.get("configChanges", "0"), 0) & 0x1fb0 == 0x1fb0,
            "incorrect launcher lifecycle configuration")
    metadata = launcher.findall("meta-data[@name='android.app.lib_name']")
    require(len(metadata) == 1 and metadata[0].get("value") == "optics_demo", "missing demo metadata")
    runners = doc.findall("manifest/instrumentation")
    require(len(runners) == int(checks), "unexpected instrumentation count")
    if checks:
        require(runners[0].get("name") == CHECKS and runners[0].get("targetPackage") == PACKAGE,
                "incorrect instrumentation target")


def verify_dex(report, checks):
    def descriptor(name):
        return "L" + name.replace(".", "/") + ";"

    # The native bridge looks up fields and methods by class, name and JNI
    # descriptor. A renamed member can leave every class present but unusable.
    classes = {}
    members = {}
    for block in re.split(r"^\s*Class descriptor\s*:\s*", report, flags=re.M)[1:]:
        header = re.match(r"'([^']+)'\n.*\n\s*Superclass\s*: '([^']+)'", block)
        require(header and header[1] not in classes, "malformed or duplicate DEX class")
        classes[header[1]] = header[2]
        for name, signature, flags in re.findall(
                r"name\s*: '([^']+)'\s+type\s*: '([^']+)'\s+access\s*: (0x\w+)", block):
            members[header[1], name, signature] = int(flags, 16)

    def member(owner, name, signature, flags=0):
        # ACC_STATIC and ACC_NATIVE determine how the VM calls the bridge.
        actual = members.get((descriptor(owner), name, signature))
        require(actual is not None and actual & 0x108 == flags, f"incorrect {owner}.{name} {signature}")

    require(classes.get(descriptor(ACTIVITY)) == descriptor(NATIVE_ACTIVITY), "missing NativeActivity subclass")
    require(descriptor(EDITOR) in classes, "missing OpticsEditor")
    require(classes.get(descriptor(ACCESSIBILITY)) ==
            descriptor("android.view.accessibility.AccessibilityNodeProvider"),
            "missing OpticsAccessibility provider")
    member(ACTIVITY, "opticsEditor", descriptor(EDITOR))
    member(ACTIVITY, "opticsAccessibility", descriptor(ACCESSIBILITY))
    member(EDITOR, "nativeEdit", "(JIII[B[BIIII)Z", 0x108)
    member(EDITOR, "update", "(JI[BIIIZZZIII)V")
    member(ACCESSIBILITY, "request", "(JJI)Z", 0x100)
    member(ACCESSIBILITY, "connect", "(J)V")
    member(ACCESSIBILITY, "publish", "(J[B)V")
    if checks:
        require(classes.get(descriptor(CHECKS)) == descriptor("android.app.Instrumentation"),
                "missing OpticsChecks instrumentation")
        member(CHECKS, "inject", "(Z)V", 0x108)
        member(CHECKS, "presented", "(II)Z", 0x108)
    else:
        require(not any(name.startswith(descriptor(CHECKS)[:-1]) for name in classes),
                "OpticsChecks in non-test DEX")


def verify_exports(report, checks):
    functions = set(re.findall(r"^\S+\s+T\s+(\S+)$", report, re.M))
    require("ANativeActivity_onCreate" in functions, "NativeActivity entry point missing")
    if checks:
        for method in ("inject", "presented"):
            require("Java_org_optics_window_OpticsChecks_" + method in functions,
                    f"missing OpticsChecks.{method} JNI export")
    else:
        require("OpticsChecks" not in report, "OpticsChecks exports in non-test APK")


def verify_layer(report, data):
    require(b"VK_LAYER_KHRONOS_validation\0" in data, "incorrect validation layer name")
    exports = set(re.findall(r"^\S+\s+T\s+(\S+)$", report, re.M))
    for name in ("vkGetInstanceProcAddr", "vkGetDeviceProcAddr", "vkEnumerateInstanceLayerProperties"):
        require(name in exports, f"validation layer missing {name}")


def verify_entries(package, libs, canvas):
    stored = ["resources.arsc", *("lib/arm64-v8a/" + name for name in libs)]
    expected = ["AndroidManifest.xml", *stored]
    if not canvas:
        expected.append("classes.dex")
    # Comparing lists also rejects duplicate ZIP names.
    require(sorted(package.namelist()) == sorted(expected), "unexpected or missing APK entries")
    for name in stored:
        require(package.getinfo(name).compress_type == zipfile.ZIP_STORED, f"compressed {name}")
    # zipalign pads the local header. Its extra length can differ from the
    # central directory's, and it is the payload offset that mmap uses.
    local = struct.Struct("<4s4xH16xHH")
    for name in libs:
        entry = package.getinfo("lib/arm64-v8a/" + name)
        package.fp.seek(entry.header_offset)
        header = package.fp.read(local.size)
        require(len(header) == local.size, f"truncated local header for {name}")
        signature, method, name_size, extra_size = local.unpack(header)
        require(signature == b"PK\x03\x04" and method == zipfile.ZIP_STORED,
                f"invalid native ZIP header for {name}")
        require((entry.header_offset + local.size + name_size + extra_size) % PAGE == 0,
                f"{name} needs 16 KiB ZIP alignment")
    require(package.testzip() is None, "corrupt APK entry")


def verify_apk(apk, tools, ndk_bin, *, canvas, release, layer, checks):
    require(not release or not layer, "debug payload in release")
    require(checks == (not canvas and not release), "only debug UI requires instrumentation")
    subprocess.run([tools / "zipalign", "-c", "-P", "16", "4", apk], check=True, timeout=60)
    if not release:
        subprocess.run([tools / "apksigner", "verify", apk], check=True, timeout=60)
    aapt = tools / "aapt2"
    verify_manifest(output(aapt, "dump", "badging", apk),
                    output(aapt, "dump", "xmltree", apk, "--file", "AndroidManifest.xml"),
                    canvas, release, checks)

    libs = [DEMO, LAYER] if layer else [DEMO]
    with zipfile.ZipFile(apk) as package, tempfile.TemporaryDirectory() as scratch:
        verify_entries(package, libs, canvas)
        if release:
            # v1 signatures require extra META-INF entries. v2+ place a block before the directory.
            with apk.open("rb") as stream:
                stream.seek(package.start_dir - 16)
                require(stream.read(16) != b"APK Sig Block 42", "release APK already signed")
        if not canvas:
            verify_dex(output(tools / "dexdump", apk), checks)
        dependencies = {}
        for name in libs:
            entry = package.getinfo("lib/arm64-v8a/" + name)
            path = package.extract(entry, scratch)
            report = output(ndk_bin / "llvm-readelf", "-h", "-lW", "-d", "-n", path)
            dependencies[name] = verify_elf(report, name, api33_libdir(ndk_bin))
            symbols = output(ndk_bin / "llvm-nm", "-D", "--defined-only", path)
            if name == DEMO:
                verify_exports(symbols, checks)
            else:
                verify_layer(symbols, package.read(entry))
        verify_imports(ndk_bin, Path(scratch) / "lib/arm64-v8a", dependencies)
