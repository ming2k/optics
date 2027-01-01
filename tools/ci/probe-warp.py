"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    yield "original", shader, 8
    yield "smaller-group", shader.replace("numthreads(8,8,1)", "numthreads(4,4,1)"), 4
    lazy = shader.replace("[NATIVE_DEPTH] = {};", "[NATIVE_DEPTH];")
    yield "lazy-layers", lazy, 8
    # Keep 32 full-precision layers per lane within 20 KiB of shared memory.
    shared = lazy.replace("    float4 stack[NATIVE_DEPTH];", "").replace("    float opacity[NATIVE_DEPTH];", "")
    shared = shared.replace('[shader("compute")]', '''groupshared float4 stack[NATIVE_DEPTH*32];
groupshared float opacity[NATIVE_DEPTH*32];
[shader("compute")]''').replace("numthreads(8,8,1)", "numthreads(8,4,1)")
    shared = shared.replace("id:SV_DispatchThreadID)", "id:SV_DispatchThreadID, uint lane:SV_GroupIndex)")
    shared = shared.replace("[depth]", "[depth*32+lane]").replace("[depth++]", "[(depth++)*32+lane]")
    yield "shared-layers", shared, 4
    # Only clear packets are exercised by this control. Keep both root descriptors.
    clear = shader[:shader.index("    float4 stack[")] + """
    while(link!=0){
        uint base=word(link+1);
        link=word(link);
        if(word(base+4)==NATIVE_RECT)dst=optics_gfx_unpack_color(word(base+6));
    }
    pixels.Store(index,encode(rgba?dst.bgra:dst));
}
"""
    yield "clear-only-control", clear, 8

def main():
    native = Path("libs/gfx/src/native")
    path = native / "composite.slang"
    driver = native / "d3d12.c"
    original = driver.read_text()
    for name, shader, height in variants(path.read_text()):
        print("Probing", name, flush=True)
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "probe.slang"
            source.write_text(shader)
            subprocess.run(["slangc", str(source), "-I", str(native.resolve()), "-entry", "opticsComposite",
                            "-stage", "compute", "-profile", "sm_6_6", "-target", "dxil",
                            "-o", str(Path(tmp) / "probe.dxil")], check=True, timeout=45)
        if sys.argv[1:] == ["--compile-only"]:
            continue
        if not Path(".isolated-probe").exists():
            raise RuntimeError("Run only in the disposable source copy")
        width = 4 if name == "smaller-group" else 8
        path.write_text(shader)
        driver.write_text(original.replace("(s->e.width + 7) / 8", f"(s->e.width + {width-1}) / {width}")
                          .replace("(s->e.height + 7) / 8", f"(s->e.height + {height-1}) / {height}"))
        subprocess.run(["meson", "compile", "-C", "probe-build", "test_offscreen_composite"], check=True, timeout=240)
        cases = ["offscreen_clear"]
        if name != "clear-only-control":
            cases.extend(["offscreen_image", "offscreen_rounded"])
        result = subprocess.run(["meson", "test", "-C", "probe-build", "--no-rebuild", "-j", "1", *cases], timeout=150)
        print(f"Probe {name} status {result.returncode}", flush=True)

if __name__ == "__main__":
    main()
