"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    yield "reciprocal", shader
    shader = shader.replace("e*=rcp(det);", "e/=det;")
    a = shader.index("            float2 a=pairAt(v)")
    b = shader.index("            e/=det;")
    c = shader.index("            if(op==1)src=gradient", b)
    end = shader.index("        dst=blend(src,dst,mode)", c)
    def solid(expr):
        return shader[:b] + "            src=" + expr + ";\n        }\n" + shader[end:]
    yield "edges-as-color", solid("float4(e,1)")
    yield "weights-as-color", solid("float4(e/det,1)")
    yield "first-vertex", solid("optics_gfx_unpack_color(word(v+2))")
    yield "first-weight", solid("optics_gfx_unpack_color(word(v+2))*e.x/det")
    yield "only-colors", shader[:c] + "        }\n" + shader[end:]
    yield "no-division", shader.replace("e/=det;", "")
    yield "constant-weights", shader.replace("e/=det;", "e=float3(0.2,0.3,0.5);")
    yield "only-gradient", solid("gradient(pc,p)")
    yield "no-attributes", shader[:a] + "            src=gradient(pc,p);\n        }\n" + shader[end:]
    yield "precise-det", shader.replace("float det=", "precise float det=")
    yield "precise-edges", shader.replace("float3 e=", "precise float3 e=")
    yield "dot-edges", shader.replace("d.x*(p.y-a.y)-d.y*(p.x-a.x)", "dot(float2(-d.y,d.x),p-a)")
    yield "absolute-det", shader.replace("e/=det;", "e/=abs(edge(a,b,c));")
    yield "sum-weights", shader.replace("e/=det;", "e/=e.x+e.y+e.z;")
    yield "offset-pixel", shader.replace("float2 p=float2(id.xy)+0.5;", "float2 p=float2(id.xy)+0.50001;")
    yield "no-swap", shader.replace("if(det<0){float2 t=b;b=c;c=t;vb=v+8;vc=v+4;det=-det;}", "if(det<0)continue;")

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
