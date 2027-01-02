"""Compare WARP versions after an ARM64 CI failure without changing release artifacts."""
from pathlib import Path
import hashlib
import io
import subprocess
import shutil
import urllib.request
import zipfile

PACKAGES = {
    "1.0.12": "3cbb8d05984fb3057ef9bf27add7cc2f2fd7f4282bc60271e19158f0b5053b79",
    "1.0.21": "ea44b77eb30eec14427193e20f40cdb2e4c31ed11ab39cb880538fdf4bac2681",
}
BUILD = Path("probe-build")
OFFSCREEN = BUILD / "libs/gfx/tests/canvas/test_offscreen_composite.exe"
SHADER = BUILD / "libs/gfx/composite.dxil"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_cases(label, full=False):
    print("Comparison", label, digest(OFFSCREEN), digest(SHADER), flush=True)
    cases = ["--suite", "integration"] if full else [
        "offscreen_clear", "offscreen_image", "offscreen_rounded"]
    result = subprocess.run(["meson", "test", "-C", str(BUILD), "--no-rebuild",
                             "-j", "1", "--verbose", *cases], timeout=260)
    print(f"Probe {label} status {result.returncode}", flush=True)


def main():
    if not Path(".isolated-probe").is_file():
        raise RuntimeError("Disposable source tree required")
    test = Path("libs/gfx/tests/canvas/test_offscreen_composite.c")
    test.write_text('#include <windows.h>\n' + test.read_text().replace(
        "    optics_gfx_surface_desc sd", r'''
    char path[MAX_PATH];
    HMODULE warp = GetModuleHandleW(L"d3d10warp.dll");
    OT_REQUIRE(warp && GetModuleFileNameA(warp, path, MAX_PATH));
    fprintf(stderr, "Loaded WARP %s\n", path);
    fflush(stderr);
    optics_gfx_surface_desc sd'''))
    subprocess.run(["meson", "compile", "-C", str(BUILD)], check=True, timeout=240)
    if shutil.which("dxv.exe"):
        subprocess.run(["dxv.exe", str(SHADER)], check=True, timeout=30)
    else:
        subprocess.run(["dxc.exe", "-dumpbin", str(SHADER)], stdout=subprocess.DEVNULL, check=True, timeout=30)
    run_cases("system-before")
    destinations = {exe.with_name("d3d10warp.dll") for exe in BUILD.rglob("*.exe")}
    for version, expected in PACKAGES.items():
        url = f"https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.warp/{version}/microsoft.direct3d.warp.{version}.nupkg"
        with urllib.request.urlopen(url, timeout=45) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError("Unexpected WARP test package")
        with zipfile.ZipFile(io.BytesIO(data)) as package:
            runtime = package.read("build/native/bin/arm64/d3d10warp.dll")
        installed = []
        try:
            for target in destinations:
                with target.open("xb") as file:
                    installed.append(target)
                    file.write(runtime)
            run_cases("WARP-" + version, full=True)
        finally:
            for target in installed:
                target.unlink()
    run_cases("system-after")


if __name__ == "__main__":
    main()
