/*
 * custom_effect.comp.slang — a caller-owned image-domain effect.
 *
 * Every binding, mask, and pixel format comes from the installed contract
 * header (ADR-0182). Nothing here is gfx-internal: this is exactly what an
 * out-of-tree effect compiles against.
 *
 * Reads the blurred backdrop, mixes in a warm tint, writes the result.
 */

#include "optics_gfx_bindless.slang"

struct PushConstants {
    uint32_t input_handle;
    uint32_t sampler_handle;
    uint32_t output_handle;
    float    tint_r;
    float    tint_g;
    float    tint_b;
    float    strength;
    uint32_t width;
    uint32_t height;
};

[[vk::push_constant]]
PushConstants pc;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    float2 uv = (float2(id.xy) + 0.5f) / float2(float(pc.width), float(pc.height));
    float4 src = optics_gfx_bindless_sample_level(pc.input_handle, pc.sampler_handle, uv, 0.0f);

    /* Straight-alpha tint: keep the capture's premultiplied RGB, tint the
     * luminance, restore alpha. Alpha stays premultiplied in the output so a
     * canvas draw composites it without a second conversion. */
    float3 tint = float3(pc.tint_r, pc.tint_g, pc.tint_b);
    float3 straight = src.a > 0.0f ? src.rgb / src.a : float3(0.0f, 0.0f, 0.0f);
    float luma = dot(straight, float3(0.2126f, 0.7152f, 0.0722f));
    float3 tinted = lerp(straight, tint * (0.35f + 0.9f * luma), saturate(pc.strength));

    optics_gfx_bindless_store(pc.output_handle, int2(id.xy),
                              float4(tinted * src.a, src.a));
}
