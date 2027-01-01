"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    def replace_body(src, signature, body):
        i = src.index("{", src.index(signature)) + 1
        return src[:i] + "\n" + body + src[src.index("\n}", i):]

    # Each reduction preserves the full clear path. These isolated builds
    # never provide test results or artifacts for the actual release.
    yield "original", shader
    yield "no-sample", replace_body(shader, "float4 sampleImage(", "return 1;")
    yield "no-gradient", replace_body(shader, "float4 gradient(", "return 1;")
    yield "no-sdf", shader.replace("optics_gfx_sdf_rrect(", "probeSdf(").replace(
        "float shape(", "float probeSdf(float2 p,float2 h,float4 r,float c){return 0;}\nfloat shape(")
    yield "no-layer", shader[:shader.index("        if(op==NATIVE_SAVE)")] + shader[shader.index("        float4 src;"):]
    yield "no-vector-mask", shader[:shader.index("        if(mask!=0)")] + "        {\n" + shader[shader.index("            float2 a=pairAt(v)"):]
    yield "no-triangle", shader[:shader.index("        }else{\n            float2 a=pairAt(v)")] + "        }else continue;\n" + shader[shader.index("        dst=blend(src,dst,mode)"):]
    yield "nearest", replace_body(shader, "float4 sampleImage(", """
    return texel(image,int2(floor(coord*float2(word(image),word(image+1)))),flags);""")
    yield "scalar-loads", shader.replace("asfloat(commands.Load4(4*i))", "float4(scalar(i),scalar(i+1),scalar(i+2),scalar(i+3))").replace("asfloat(commands.Load2(4*i))", "float2(scalar(i),scalar(i+1))")
    yield "rolled-sampling", replace_body(shader, "float4 sampleImage(", """
    bool linear=(flags&1)!=0;
    float2 p=coord*float2(word(image),word(image+1))-(linear?0.5:0.0);
    int2 a=int2(floor(p));
    float2 f=frac(p);
    float4 left=0,top=0,result=0;
    [loop]
    for(int i=0;i<(linear?4:1);++i){
        float4 tap=texel(image,a+int2(i&1,i>>1),flags);
        if(!linear)return tap;
        if((i&1)==0)left=tap;
        else{
            float4 row=lerp(left,tap,f.x);
            if(i==1)top=row;
            else result=lerp(top,row,f.y);
        }
    }
    return result;""")
    yield "bounded-links", shader.replace("while(link!=0)", "for(uint n=0;link!=0 && n<65536;++n)")
    yield "uniform-layer-index", shader.replace("stack[depth]", "stack[0]").replace("opacity[depth++]", "opacity[0]").replace("opacity[depth]", "opacity[0]")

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
