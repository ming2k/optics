"""Compare DXIL code generation in a disposable source copy after an ARM64 failure."""
from pathlib import Path
import subprocess
import sys
import tempfile

def variants(shader):
    yield "original",shader
    def replace(s, a, b, body):
        i=s.index(a)
        return s[:i] + body + s[s.index(b,i):]
    def shared(s):
        return replace(s, "        float4 src;", "        dst=blend(src", """
        float4 src;
        float2 st=0;
        uint flags=0;
        uint kind=word(pc+6);
        bool grad=false;
        if(mask!=0){
            src=optics_gfx_unpack_color(word(mask+3));
            grad=image==0 && kind!=0;
            if(image!=0){
                st=float2(dot(pairAt(pc+34),p),dot(pairAt(pc+36),p))+pairAt(pc+38);
                flags=word(pc+33);
            }
        }else{
"""+s[s.index("            float2 a=pairAt(v)"):s.index("            if(op==1)src=gradient")]+"""
            grad=op==1;
            if(image!=0){
                st=uv(v+3)*e.x+uv(vb+3)*e.y+uv(vc+3)*e.z;
                if(op==2)st=pairAt(pc+36)+st*pairAt(pc+38);
                flags=word(pc+31);
            }
        }
        if(grad)src=gradient(pc,p);
        if(image!=0){
            float4 tex=sampleImage(image,st,flags|(kind==6?32u:0u));
            src*=mask==0 && (op==3||kind==4)?float4(tex.rrrr):tex;
            if(mask==0 && scalar(pc+12)>0){
                float4 box=four(pc+32);
                src*=saturate(0.5-optics_gfx_sdf_rrect(p-box.xy,box.zw,float4(scalar(pc+12)),0));
            }
        }
        if(mask!=0)src*=scalar(mask+4+(id.y-word(mask+1))*word(mask+2)+id.x-word(mask));
""")
    def roll(s):
        return replace(s, "    float2 p=coord*", "\n}", """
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
    def color(s, method):
        h=Path("libs/gfx/src/canvas/shaders/canvas_color.slang").read_text()
        a="float optics_gfx_srgb_decode(float e) {"
        if method=="ni":
            h=h.replace(a,"[noinline] "+a)
        elif method=="linear":
            h=replace(h,a,"\n}",a+" return e;")
        else:
            h=replace(h,a,"\n}",a+"""
    e=saturate(e);
    return select(e<=0.04045f,e/12.92f,pow((e+0.055f)/1.055f,2.4f));""")
        return s.replace('#include "../canvas/shaders/canvas_color.slang"',h)
    def bare(s):
        return replace(s,"    float4 stack[","    float2 p=float2(id.xy)","").replace(s[s.index("        if(op==NATIVE_SAVE)"):s.index("        float4 src;")],"")
    def short(s):
        s=replace(s,"float4 sampleImage(","float shape(","float4 sampleImage(uint i,float2 p,uint f){return 1;}\n")
        s=replace(s,"float4 gradient(","int address(","float4 gradient(uint i,float2 p){return 1;}\n")
        s=s.replace("optics_gfx_sdf_rrect(", "probeSdf(").replace("float shape(", "float probeSdf(float2 p,float2 h,float4 r,float c){return 0;}\nfloat shape(")
        return bare(s)
    yield "shared", shared(shader)
    yield "shared-loop", roll(shared(shader))
    for m in ["ni","saturate","linear"]:
        yield m,color(shader,m)
        yield m+"-shared",color(shared(shader),m)
        yield m+"-loop",color(roll(shared(shader)),m)
    yield "no-stack",bare(roll(shared(shader)))
    yield "short",short(shader)
    yield "short-linear",color(short(shader),"linear")
    yield "short-loop",color(bare(roll(shared(shader))),"saturate")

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
