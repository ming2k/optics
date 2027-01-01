"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    yield "baseline", shader
    start = shader.index("    if(mode==1)")
    stop = shader.index("\n}", start)
    fast = shader[:start] + """
    float4 over=src+(1-src.a)*dst;
    float4 multiply=src*dst+(1-src.a)*dst;
    return select(mode==1,src,select(mode==2,src+dst,select(mode==3,multiply,over)));""" + shader[stop:]
    yield "blend", fast
    def bounds(s):
        return s.replace("id.x<word(base)||id.y<word(base+1)||id.x>=word(base+2)||id.y>=word(base+3)",
                         "any(id.xy<commands.Load2(4*base)) | any(id.xy>=commands.Load2(4*(base+2)))")
    def coverage(s):
        return s.replace("if(abs(det)<1e-10)continue;", "").replace(
            "if(!inside(e.x,b,c)||!inside(e.y,c,a)||!inside(e.z,a,b))continue;",
            "if(!((det>=1e-10) & inside(e.x,b,c) & inside(e.y,c,a) & inside(e.z,a,b)))continue;").replace(
            "e>0 || (e==0 && (a.y>b.y || (a.y==b.y && a.x<b.x)))",
            "(e>0) | ((e==0) & ((a.y>b.y) | ((a.y==b.y) & (a.x<b.x))))")
    yield "bounds", bounds(shader)
    yield "coverage", coverage(shader)
    yield "all", coverage(bounds(fast))
    yield "blend-coverage", coverage(fast)
    yield "bounds-coverage", coverage(bounds(shader))
    def simplify(s):
        return s.replace("if(abs(det)<1e-10)continue;", "").replace(
            "if(!inside(e.x,b,c)||!inside(e.y,c,a)||!inside(e.z,a,b))continue;", "")
    yield "no-coverage", simplify(shader)
    yield "no-coverage-blend", simplify(fast)
    yield "no-blend", shader[:start] + "return src;" + shader[stop:]
    yield "no-bounds", shader.replace("if(id.x<word(base)||id.y<word(base+1)||id.x>=word(base+2)||id.y>=word(base+3))continue;", "")
    yield "no-triangle-or-mask", shader[:shader.index("        float4 src;")] + "        continue;\n" + shader[shader.index("    }\n    pixels.Store"):]
    yield "no-rect-branch", shader.replace("if(op==NATIVE_RECT){dst=blend(optics_gfx_unpack_color(word(base+6)),dst,mode);continue;}", "if(op==NATIVE_RECT){dst=optics_gfx_unpack_color(word(base+6));continue;}")
    yield "triangle-first", shader.replace("if(mask!=0){", "if(mask==0){")[:shader.index("            uint kind=word(pc+6);")] + shader[shader.index("            float2 a=pairAt(v)"):shader.index("        }\n        dst=blend(src")] + "        }else{\n" + shader[shader.index("            uint kind=word(pc+6);"):shader.index("        }else{\n            float2 a=pairAt(v)")] + shader[shader.index("        }\n        dst=blend(src"):]

def main():
    native = Path("libs/gfx/src/native")
    path = native / "composite.slang"
    driver = native / "d3d12.c"
    original = driver.read_text()
    for name, shader in variants(path.read_text()):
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
        path.write_text(shader)
        driver.write_text(original)
        subprocess.run(["meson", "compile", "-C", "probe-build", "test_offscreen_composite"], check=True, timeout=240)
        cases = ["offscreen_clear"]
        result = subprocess.run(["meson", "test", "-C", "probe-build", "--no-rebuild", "-j", "1", *cases], timeout=150)
        print(f"Probe {name} status {result.returncode}", flush=True)

if __name__ == "__main__":
    main()
