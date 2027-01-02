// One invocation per pixel. Ordered tile lists are independent and each output
// word has exactly one writer, including at shared quad boundaries.
#include "stream.h"
#include "../canvas/shaders/canvas_color.slang"
#include "../shaders/optics_gfx_sdf.slang"

ByteAddressBuffer commands;
RWByteAddressBuffer pixels;

uint word(uint i) { return commands.Load(4*i); }
float scalar(uint i) { return asfloat(word(i)); }
float2 pairAt(uint i) { return asfloat(commands.Load2(4*i)); }
float4 four(uint i) { return asfloat(commands.Load4(4*i)); }
float2 uv(uint i) { uint v=word(i);return float2(v&65535u,v>>16)/65535.0; }
float4 bgra(uint v) {return float4((v>>16)&255,(v>>8)&255,v&255,v>>24)/255.0;}
uint encode(float4 c) {
    float3 rgb=c.rgb/max(c.a,1e-8);
    // PLUS can accumulate alpha above one. Re-premultiply with the same
    // alpha used to recover straight RGB, then clamp the final RGBA8 bytes.
    float a=c.a;
    uint4 bytes=uint4(round(saturate(float4(optics_gfx_srgb_encode(rgb.b)*a,
        optics_gfx_srgb_encode(rgb.g)*a,optics_gfx_srgb_encode(rgb.r)*a,a))*255));
    return bytes.x|(bytes.y<<8)|(bytes.z<<16)|(bytes.w<<24);
}
float4 blend(float4 src,float4 dst,uint mode) {
    if(mode==1)return src;
    if(mode==2)return src+dst;
    if(mode==3)return src*dst+(1-src.a)*dst;
    return src+(1-src.a)*dst;
}
// Each shared edge has one equation and complementary inclusion bits.
float edgeDistance(uint base, uint edge, float2 p) {
    float4 line = four(base + NATIVE_QUAD + edge * NATIVE_EDGE_WORDS);
    return dot(line.zw, p - line.xy);
}
bool quadCoordinates(uint base, float2 p, out float2 local) {
    float4 d = float4(edgeDistance(base, 0, p), edgeDistance(base, 1, p),
                      edgeDistance(base, 2, p), edgeDistance(base, 3, p));
    local = abs(d.xy) * scalar(base + NATIVE_INV_AREA);
    bool4 inclusive = (word(base + NATIVE_INCLUSIVE) & uint4(1, 2, 4, 8)) != 0;
    return all((d >= 0) == inclusive);
}
float4 gradient(uint pc,float2 p) {
    float2 start=pairAt(pc+8), delta=pairAt(pc+10)-start;
    float t=word(pc+6)==1 ? dot(p-start,delta)/max(dot(delta,delta),1e-10)
                            : length(p-start)/max(scalar(pc+12),1e-8);
    float4 color=optics_gfx_unpack_color(word(pc+15));
    for(uint k=1;k<min(word(pc+7),8u);++k) {
        uint at=pc+14+2*k;
        float a=scalar(at-2),b=scalar(at);
        color=lerp(color,optics_gfx_unpack_color(word(at+1)),saturate((t-a)/max(b-a,1e-8)));
        if(t<=b)break;
    }
    return color;
}
int address(int x,int n,uint mode){
    if(mode==1)return clamp(x,0,n-1);
    if(mode==3)return x;
    int period=mode==0?n:2*n;
    int j=((x%period)+period)%period;
    return j<n?j:period-j-1;
}
float4 texel(uint image,int2 pos,uint flags){
    int w=int(word(image)),h=int(word(image+1));
    int x=address(pos.x,w,(flags>>1)&3),y=address(pos.y,h,(flags>>3)&3);
    if(x<0||x>=w||y<0||y>=h)return 0;
    uint index=uint(y*w+x),fmt=word(image+2);
    if(fmt==1){
        float m=float((word(image+NATIVE_IMAGE_HEADER+index/4)>>((index&3)*8))&255)/255.0;
        return float4(m,m,m,m);
    }
    float4 c=bgra(word(image+NATIVE_IMAGE_HEADER+index));
    if(fmt==2||fmt==4)c=c.bgra;
    if((flags&32u)!=0)c.a=1;
    c=optics_gfx_decode_premul_texel_srgb(c);
    c.rgb=four(image+3).xyz*c.r+four(image+6).xyz*c.g+four(image+9).xyz*c.b;
    return c;
}
float4 sampleImage(uint image,float2 coord,uint flags){
    float2 p=coord*float2(word(image),word(image+1));
    if((flags&1)==0)return texel(image,int2(floor(p)),flags);
    p-=0.5;
    int2 a=int2(floor(p));
    float2 f=frac(p);
    return lerp(lerp(texel(image,a,flags),texel(image,a+int2(1,0),flags),f.x),
                lerp(texel(image,a+int2(0,1),flags),texel(image,a+1,flags),f.x),f.y);
}

// Keep the analytic field in a single function across all four uses.
// Scalar arguments keep this call boundary representable in DXIL.
// All distances are relative to the packet's box, in its local units.
// Image clips carry one screen-space radius. Layer clips, fills, strokes
// and shadows carry the full four radii and corner curvature.
[noinline]
float distanceAt(uint pc, float x, float y, bool imageClip) {
    float4 r = imageClip ? float4(scalar(pc + 12)) : four(pc + 16);
    float k = imageClip ? 0.0 : scalar(pc + 37);
    return optics_gfx_sdf_rrect(float2(x, y), pairAt(pc + 34), r, k);
}
float clipCoverage(uint pc, float2 p, bool imageClip) {
    float2 q = p - pairAt(pc + 32);
    return saturate(0.5 - distanceAt(pc, q.x, q.y, imageClip));
}
float shapeCoverage(uint pc, float2 p) {
    float4 inv = four(pc + 8);
    float2 delta = p - pairAt(pc + 32);
    float2 q = float2(dot(inv.xy, delta), dot(inv.zw, delta));
    float aa = max(1e-4, scalar(pc + 38));
    float d = distanceAt(pc, q.x, q.y, false);
    float4 shadow = four(pc + 12);
    if (shadow.x > 0) {
        float2 offset = q - shadow.zw;
        float ds = distanceAt(pc, offset.x, offset.y, false) - shadow.y;
        float u = max(ds, 0.0) / max(shadow.x * 0.5, 1e-4);
        return exp(-0.5 * u * u) * saturate(0.5 + d / aa);
    }
    return saturate(0.5 - optics_gfx_sdf_ring(d, scalar(pc + 36)) / aa);
}
[shader("compute")]
[numthreads(8,8,1)]
void opticsComposite(uint3 id:SV_DispatchThreadID){
    if(word(NATIVE_ACTIVE)!=0){
        uint tile=word(NATIVE_HEADER+2*id.z+1);
        id.xy+=uint2(tile%word(3),tile/word(3))*NATIVE_TILE;
    }
    if(id.x>=word(0)||id.y>=word(1))return;
    uint link=word(NATIVE_HEADER+2*((id.y/NATIVE_TILE)*word(3)+id.x/NATIVE_TILE));
    bool reset=(word(2)&NATIVE_RESET)!=0;
    if(link==0&&!reset)return;
    uint index=(id.y*(word(2)&NATIVE_STRIDE)+id.x)*4;
    bool rgba=(word(2)&NATIVE_RGBA)!=0;
    float4 dst=0;
    if(!reset){
        float4 prev=bgra(pixels.Load(index));
        dst=optics_gfx_decode_premul_texel_srgb(rgba?prev.bgra:prev);
    }
    float4 stack[NATIVE_DEPTH] = {};
    float opacity[NATIVE_DEPTH] = {};
    uint depth=0;
    float2 p=float2(id.xy)+0.5;
    while(link!=0){
        uint base=word(link+1);
        link=word(link);
        if(id.x<word(base)||id.y<word(base+1)||id.x>=word(base+2)||id.y>=word(base+3))continue;
        uint op=word(base+4),mode=word(base+5);
        if(op==NATIVE_RECT){dst=blend(optics_gfx_unpack_color(word(base+6)),dst,mode);continue;}
        uint image=word(base+6),mask=word(base+7);
        uint pc=base+NATIVE_PUSH;
        if(op==NATIVE_SDF){
            dst=blend(optics_gfx_unpack_color(word(base+6)) * shapeCoverage(pc, p),dst,mode);
            continue;
        }
        if(op==NATIVE_SAVE){
            float cover = scalar(pc + 34) > 0 ? clipCoverage(pc, p, false) : 1;
            float4 bounds=four(pc+8);
            if(word(pc+6)!=0 && (any(p<bounds.xy)||any(p>=bounds.zw)))cover=0;
            stack[depth]=dst;opacity[depth++]=cover*scalar(pc+38);dst=0;continue;
        }
        if(op==NATIVE_RESTORE){--depth;dst=blend(dst*opacity[depth],stack[depth],0);continue;}
        float2 local = 0;
        if (mask == 0 && !quadCoordinates(base, p, local)) continue;

        uint kind = word(pc + 6);
        float4 src;
        if (op == NATIVE_GRADIENT || (mask != 0 && image == 0 && kind != 0)) {
            src = gradient(pc, p);
        } else {
            uint tint = mask != 0 ? mask + 3 : base + NATIVE_TINT;
            src = optics_gfx_unpack_color(word(tint));
        }
        if (image != 0) {
            float2 st;
            uint flags;
            if (mask != 0) {
                st = float2(dot(pairAt(pc+34),p),dot(pairAt(pc+36),p)) + pairAt(pc+38);
                flags = word(pc+33);
            } else {
                st = lerp(uv(base+NATIVE_UV), uv(base+NATIVE_UV+1), local);
                if (op == NATIVE_IMAGE) st = pairAt(pc+36) + st * pairAt(pc+38);
                flags = word(pc+31);
            }
            float4 tex = sampleImage(image, st, flags | (kind == 6 ? 32u : 0u));
            bool coverage = op == NATIVE_GLYPH || (mask == 0 && kind == 4);
            src *= coverage ? float4(tex.rrrr) : tex;
            if (mask == 0 && scalar(pc + 12) > 0)
                src *= clipCoverage(pc, p, true);
        }
        if (mask != 0)
            src *= scalar(mask+4+(id.y-word(mask+1))*word(mask+2)+id.x-word(mask));
        dst=blend(src,dst,mode);
    }
    pixels.Store(index,encode(rgba?dst.bgra:dst));
}
