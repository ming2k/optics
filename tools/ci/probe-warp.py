"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    yield "vector-edges", shader
    a = shader.index("            float2 a=pairAt(v)")
    b = shader.index("            if(op==1)src=gradient", a)
    c = shader.index("            if(image!=0)", b)
    end = shader.index("        dst=blend(src,dst,mode)", c)
    yield "no-triangle", shader[:a] + "            continue;\n        }\n" + shader[end:]
    yield "no-triangle-texture", shader[:c] + "        }\n" + shader[end:]
    yield "solid-triangle", shader[:shader.index("            e/=det;")] + "            src=1;\n        }\n" + shader[end:]
    yield "no-edges", shader.replace("if(!insideTriangle(e,a,b,c))continue;", "")
    yield "fixed-winding", shader.replace("if(det<0){float2 t=b;b=c;c=t;vb=v+8;vc=v+4;det=-det;}", "")
    yield "no-det-exit", shader.replace("if(abs(det)<1e-10)continue;", "")
    yield "flat-color", shader[:shader.index("            src=optics_gfx_unpack_color(word(v+2))")] + "            src=1;\n" + shader[b:]
    yield "indexed-winding", shader.replace("if(det<0){float2 t=b;b=c;c=t;vb=v+8;vc=v+4;det=-det;}",
        "vb=det<0?v+8:v+4;vc=det<0?v+4:v+8;b=pairAt(vb);c=pairAt(vc);det=abs(det);")
    yield "select-winding", shader.replace("if(det<0){float2 t=b;b=c;c=t;vb=v+8;vc=v+4;det=-det;}",
        "bool flip=det<0;float2 t=b;b=flip?c:b;c=flip?t:c;vb=flip?v+8:v+4;vc=flip?v+4:v+8;det=abs(det);")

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
