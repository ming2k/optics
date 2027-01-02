"""Compare system and Microsoft test WARP builds in a disposable CI checkout."""
from pathlib import Path
import hashlib
import subprocess
import sys
import urllib.request
import zipfile

PACKAGES = {
    "1.0.21": "ea44b77eb30eec14427193e20f40cdb2e4c31ed11ab39cb880538fdf4bac2681",
    "1.0.20": "e5fe5de661ce98b58ef9cfb736e73c0a7a2623d3bbf5f14839b2d55566d87e40",
    "1.0.15": "98c645f20af5b43bf4c9cc5f9158a7091673190e19aedff6e67e2b1f4490dd52",
    "1.0.14.2": "e688a64b2fcc6f17fadb338a0fa29841c9743c5513baeccaf2b88b95e5d66b22",
}

def compile_shader(name, args, output):
    subprocess.run(args + [str(output)], check=True, timeout=60)
    print("DXIL", name, hashlib.sha256(output.read_bytes()).hexdigest(), flush=True)


def run_cases(label):
    result = subprocess.run(["meson", "test", "-C", "probe-build", "--no-rebuild",
                             "-j", "1", "--verbose", "offscreen_clear", "offscreen_image",
                             "offscreen_rounded"], timeout=130)
    print(f"Probe {label} status {result.returncode}", flush=True)


def main():
    dry = sys.argv[1:] == ["--compile-only"]
    if not dry and not Path(".isolated-probe").is_file():
        raise RuntimeError("Disposable source tree required")
    native = Path("libs/gfx/src/native")
    driver = native / "d3d12.c"
    test = Path("libs/gfx/tests/canvas/test_offscreen_composite.c")
    shader = native / "composite.slang"
    hlsl = Path("probe.hlsl")
    entry = ["slangc", str(shader), "-entry", "opticsComposite", "-stage", "compute", "-profile", "sm_6_6"]
    subprocess.run(entry + ["-target", "hlsl", "-o", str(hlsl)], check=True, timeout=45)
    out = native / "probe.dxil"
    code = driver.read_text().replace('#embed "composite.dxil"', '#embed "probe.dxil"')
    if not dry:
        test.write_text('#include <windows.h>\n' + test.read_text().replace(
            "    optics_gfx_surface_desc sd", r'''
    char path[MAX_PATH];
    HMODULE warp = GetModuleHandleW(L"d3d10warp.dll");
    OT_REQUIRE(warp && GetModuleFileNameA(warp, path, MAX_PATH));
    fprintf(stderr, "Loaded WARP %s\n", path);
    fflush(stderr);
    optics_gfx_surface_desc sd'''))
    exe = Path("probe-build/libs/gfx/tests/canvas/test_offscreen_composite.exe")
    local = exe.with_name("d3d10warp.dll")
    dxc = ["dxc", str(hlsl), "-E", "opticsComposite", "-T", "cs_6_6"]
    jobs = {"stock": entry + ["-target", "dxil", "-o"],
            "Slang-O0": entry + ["-target", "dxil", "-O0", "-o"]}
    for flag in ["-Od", "-O0", "-O1", "-O2", "-O3"]:
        jobs["DXC"+flag] = dxc + [flag, "-Fo"]
    for label, args in jobs.items():
        compile_shader(label, args, out)
        if dry:
            continue
        driver.write_text(code)
        subprocess.run(["meson", "compile", "-C", "probe-build", "test_offscreen_composite"],
                       check=True, timeout=240)
        run_cases(label)
        if label != "stock":
            continue
        for version, digest in PACKAGES.items():
            url = f"https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.warp/{version}/microsoft.direct3d.warp.{version}.nupkg"
            with urllib.request.urlopen(url,timeout=40) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != digest:
                raise ValueError("Unexpected test package")
            import io
            with zipfile.ZipFile(io.BytesIO(data)) as package:
                local.write_bytes(package.read("build/native/bin/arm64/d3d10warp.dll"))
            try:
                run_cases("WARP-"+version)
            finally:
                local.unlink()


if __name__ == "__main__":
    main()
