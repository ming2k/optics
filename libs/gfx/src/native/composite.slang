// One invocation per pixel. Ordered tile lists are independent and each output
// word has exactly one writer, including at translucent triangle boundaries.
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
float edge(float2 a,float2 b,float2 p) {
    float2 d=b-a;
    return d.x*(p.y-a.y)-d.y*(p.x-a.x);
}
bool inside(float e,float2 a,float2 b) {
    return e>0 || (e==0 && (a.y>b.y || (a.y==b.y && a.x<b.x)));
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
    // Keep a single texel decode in the bilinear loop. Inlining all four
    // taps duplicates address, format and color conversion for every caller.
    float4 left=0,top=0,result=0;
    [loop]
    for(int i=0;i<4;++i){
        float4 tap=texel(image,a+int2(i&1,i>>1),flags);
        if((i&1)==0)left=tap;
        else{
            float4 row=lerp(left,tap,f.x);
            if(i==1)top=row;
            else result=lerp(top,row,f.y);
        }
    }
    return result;
}
float shape(uint pc,float2 p){
    float4 inv=four(pc+8),box=four(pc+32),radii=four(pc+16),shadow=four(pc+12);
    float2 q=float2(dot(inv.xy,p-box.xy),dot(inv.zw,p-box.xy));
    float aa=max(1e-4,scalar(pc+38));
    float d=optics_gfx_sdf_rrect(q,box.zw,radii,scalar(pc+37));
    if(shadow.x>0){
        float ds=optics_gfx_sdf_rrect(q-shadow.zw,box.zw,radii,scalar(pc+37))-shadow.y;
        float u=max(ds,0.0)/max(shadow.x*0.5,1e-4);
        return exp(-0.5*u*u)*saturate(0.5+d/aa);
    }
    return saturate(0.5-optics_gfx_sdf_ring(d,scalar(pc+36))/aa);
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
        uint pc=base+NATIVE_PUSH,v=base+NATIVE_VERTICES;
        if(op==NATIVE_SDF){
            dst=blend(optics_gfx_unpack_color(word(base+6))*shape(pc,p),dst,mode);
            continue;
        }
        if(op==NATIVE_SAVE){
            float4 box=four(pc+32);
            float cover=box.z>0?saturate(0.5-optics_gfx_sdf_rrect(p-box.xy,box.zw,four(pc+16),scalar(pc+37))):1;
            float4 bounds=four(pc+8);
            if(word(pc+6)!=0 && (any(p<bounds.xy)||any(p>=bounds.zw)))cover=0;
            stack[depth]=dst;opacity[depth++]=cover*scalar(pc+38);dst=0;continue;
        }
        if(op==NATIVE_RESTORE){--depth;dst=blend(dst*opacity[depth],stack[depth],0);continue;}
        float4 src;
        if(mask!=0){
            uint kind=word(pc+6);
            src=optics_gfx_unpack_color(word(mask+3));
            if(image!=0){
                float2 st=float2(dot(pairAt(pc+34),p),dot(pairAt(pc+36),p))+pairAt(pc+38);
                src*=sampleImage(image,st,word(pc+33)|(kind==6?32u:0u));
            }else if(kind!=0)src=gradient(pc,p);
            src*=scalar(mask+4+(id.y-word(mask+1))*word(mask+2)+id.x-word(mask));
        }else{
            float2 a=pairAt(v),b=pairAt(v+4),c=pairAt(v+8);
            float det=edge(a,b,c);
            if(abs(det)<1e-10)continue;
            uint vb=v+4,vc=v+8;
            if(det<0){float2 t=b;b=c;c=t;vb=v+8;vc=v+4;det=-det;}
            float3 e=float3(edge(b,c,p),edge(c,a,p),edge(a,b,p));
            if(!inside(e.x,b,c)||!inside(e.y,c,a)||!inside(e.z,a,b))continue;
            e/=det;
            src=optics_gfx_unpack_color(word(v+2))*e.x+optics_gfx_unpack_color(word(vb+2))*e.y+optics_gfx_unpack_color(word(vc+2))*e.z;
            if(op==1)src=gradient(pc,p);
            if(image!=0){
                float2 st=uv(v+3)*e.x+uv(vb+3)*e.y+uv(vc+3)*e.z;
                if(op==2)st=pairAt(pc+36)+st*pairAt(pc+38);
                float4 tex=sampleImage(image,st,word(pc+31)|(word(pc+6)==6?32u:0u));
                src*=op==3||word(pc+6)==4?float4(tex.rrrr):tex;
                if(scalar(pc+12)>0){
                    float4 box=four(pc+32);
                    src*=saturate(0.5-optics_gfx_sdf_rrect(p-box.xy,box.zw,float4(scalar(pc+12)),0));
                }
            }
        }
        dst=blend(src,dst,mode);
    }
    pixels.Store(index,encode(rgba?dst.bgra:dst));
}
