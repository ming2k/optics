"""Compare validated DXIL variants in a disposable ARM64 source tree."""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import sys

def variants(shader):
    yield "original", shader, []
    yield "no-gvn", shader, ["-Xdxc", "-opt-disable", "-Xdxc", "gvn"]
    yield "prefer-branches", shader, ["-Xdxc", "-Gfp"]
    yield "alias", shader, ["-Xdxc", "-res-may-alias"]
    yield "dxc-strict", shader, ["-Xdxc", "-Gis"]
    yield "slang-unoptimized", shader, ["-O0", "-Xdxc", "-O3"]
    yield "dxc-unoptimized", shader, ["-Xdxc", "-Od"]
    yield "unoptimized", shader, ["-O0"]
    for label, token in [("rect","if(op==NATIVE_RECT)"),("sdf","if(op==NATIVE_SDF)"),
                         ("save","if(op==NATIVE_SAVE)"),("mask","if(mask!=0)"),
                         ("triangle","if(abs(det)"),("image","if(image!=0)"),
                         ("inside","if(!inside("),("link","while(link!=0)")]:
        attr="[loop] " if label=="link" else "[branch] "
        yield label, shader.replace(token,attr+token), []
    yield "branch-all",shader.replace("if(", "[branch] if("),[]
    yield "wave32",shader.replace("[numthreads", "[WaveSize(32)]\n[numthreads"),[]

def main():
    native = Path("libs/gfx/src/native")
    driver = native / "d3d12.c"
    original = driver.read_text()
    shader = native / "composite.slang"
    dry = sys.argv[1:] == ["--compile-only"]
    if not dry and not Path(".isolated-probe").exists():
        raise RuntimeError("Run only in the disposable source copy")
    seen = {}
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "probe.slang"
        output = (Path(tmp) if dry else native) / "probe.dxil"
        for name, code, opts in variants(shader.read_text()):
            source.write_text(code)
            subprocess.run(["slangc", str(source), "-I", str(native.resolve()), "-entry", "opticsComposite",
                            "-stage", "compute", "-profile", "sm_6_6", "-target", "dxil", *opts,
                            "-o", str(output)], check=True, timeout=45)
            key = hashlib.sha256(output.read_bytes()).hexdigest()
            if key in seen:
                print(f"Duplicate {name} = {seen[key]}",flush=True)
                continue
            seen[key]=name
            if dry:
                print(name,output.stat().st_size)
                continue
            driver.write_text(original.replace('#embed "composite.dxil"', '#embed "probe.dxil"'))
            subprocess.run(["meson", "compile", "-C", "probe-build", "test_offscreen_composite"], check=True, timeout=240)
            result = subprocess.run(["meson", "test", "-C", "probe-build", "--no-rebuild", "-j", "1",
                                     "offscreen_clear"],timeout=60)
            print(f"Probe {name} status {result.returncode}",flush=True)

if __name__ == "__main__":
    main()
