#include "canvas_color.slang"

[[vk::binding(0, 0)]] Texture2D<float4> albedo;
[[vk::binding(1, 0)]] SamplerState nearestClamp;

[shader("fragment")]
#ifdef DEPTH_ONLY
void main([[vk::location(1)]] float2 uv : TEXCOORD0)
#else
float4 main([[vk::location(0)]] float4 vertexColor : COLOR0,
            [[vk::location(1)]] float2 uv : TEXCOORD0) : SV_Target
#endif
{
    float4 texel = albedo.Sample(nearestClamp, uv);
#ifndef BLEND
    if (texel.a < 0.5f)
        discard;
#endif
#ifndef DEPTH_ONLY
    float3 color = texel.rgb * vertexColor.rgb;

    // sRGB attachments do the transfer in hardware. UNORM surfaces need
    // encoded pixels for presentation and for a subsequent Canvas LOAD.
#ifdef ENCODE_SRGB
    color = optics_gfx_tf_encode3(OPTICS_GFX_TF_SRGB, 0.0f, color);
#endif
#ifdef BLEND
    float alpha = texel.a * vertexColor.a;
    return float4(color * alpha, alpha);
#else
    return float4(color, 1.0f);
#endif
#endif
}
