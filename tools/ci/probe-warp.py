"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    def replace_body(src, signature, body):
        i = src.index("{", src.index(signature)) + 1
        return src[:i] + "\n" + body + src[src.index("\n}", i):]

    def sampler(src):
        return replace_body(src, "float4 sampleImage(", """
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
    def color(src):
        transfer = Path("libs/gfx/src/canvas/shaders/canvas_color.slang").read_text()
        transfer = replace_body(transfer, "float optics_gfx_srgb_encode(", """
    float v=saturate(l);
    return select(v>=1.0,1.0,select(v<=0.0031308, v*12.92,1.055*pow(v,1.0/2.4)-0.055));""")
        transfer = replace_body(transfer, "float optics_gfx_srgb_decode(", """
    float v=saturate(e);
    return select(v>=1.0,1.0,select(v<=0.04045,v/12.92,pow((v+0.055)/1.055,2.4)));""")
        return src.replace('#include "../canvas/shaders/canvas_color.slang"', transfer)
    def sdf(src):
        shape = Path("libs/gfx/src/shaders/optics_gfx_sdf.slang").read_text()
        return src.replace('#include "../shaders/optics_gfx_sdf.slang"', shape.replace('[unroll]', '[loop]'))
    def blend(src):
        return replace_body(src, "float4 blend(", """
    float4 over=(1-src.a)*dst;
    return select(mode==1,src,select(mode==2,src+dst,select(mode==3,src*dst+over,src+over)));""")
    def compact(src):
        return blend(color(sampler(sdf(src))))
    def shared(src):
        return src.replace("=optics_gfx_sdf_rrect(", "=evalRect(").replace("-optics_gfx_sdf_rrect(", "-evalRect(").replace("float shape(", """
[noinline]
float rectField(float x,float y,float w,float h,float tl,float tr,float br,float bl,float k){
    return optics_gfx_sdf_rrect(float2(x,y),float2(w,h),float4(tl,tr,br,bl),k);
}
float evalRect(float2 p,float2 h,float4 r,float k){
    return rectField(p.x,p.y,h.x,h.y,r.x,r.y,r.z,r.w,k);
}
float shape(""")
    def no_sdf(src):
        return src.replace("=optics_gfx_sdf_rrect(", "=probeSdf(").replace("-optics_gfx_sdf_rrect(", "-probeSdf(").replace(
          "float shape(", "float probeSdf(float2 p,float2 h,float4 r,float c){return 0;}\nfloat shape(")
    def no_layers(src):
        return src[:src.index("        if(op==NATIVE_SAVE)")] + src[src.index("        float2 local = 0;"):]
    def no_quad(src):
        return replace_body(src, "bool quadCoordinates(", "local=0;return true;")
    def no_sample(src):
        return replace_body(src, "float4 sampleImage(", "return 1;")
    def no_gradient(src):
        return replace_body(src, "float4 gradient(", "return 1;")
    def no_imageclip(src):
        return src[:src.index("            if (mask == 0 && scalar")] + src[src.index("        }\n        if (mask != 0)\n            src *="):]

    yield "original", shader
    yield "color", color(shader)
    yield "sampler", sampler(shader)
    yield "sdf", sdf(shader)
    yield "blend", blend(shader)
    yield "color-sampler", color(sampler(shader))
    yield "color-sdf", color(sdf(shader))
    yield "sdf-sampler", sdf(sampler(shader))
    yield "all-three", color(sdf(sampler(shader)))
    yield "compact", compact(shader)
    yield "shared", shared(shader)
    yield "shared-compact", shared(compact(shader))
    for f in (no_sdf, no_layers, no_sample, no_gradient, no_quad, no_imageclip):
        yield f.__name__, f(shader)
        yield "compact-"+f.__name__, f(compact(shader))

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
