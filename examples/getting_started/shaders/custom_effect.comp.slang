/*
 * custom_effect.comp.slang — a caller-owned image-domain effect.
 *
 * Uses only the published <optics/gfx/shader_abi.h> binding numbers and handle
 * mask. Any shader language that compiles to Vulkan 1.3 SPIR-V works the same.
 *
 * Reads the blurred backdrop, mixes in a warm tint, writes the result.
 */

#include "optics/gfx/shader_abi.h"

[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE, 0)]]
Texture2D<float4> bindless_sampled[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> bindless_storage[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLER, 0)]]
SamplerState bindless_samplers[];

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
    uint32_t ih = pc.input_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t sh = pc.sampler_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t oh = pc.output_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    float4 src = bindless_sampled[NonUniformResourceIndex(ih)].SampleLevel(
        bindless_samplers[NonUniformResourceIndex(sh)], uv, 0.0f);

    /* Straight-alpha tint: keep the capture's premultiplied RGB, tint the
     * luminance, restore alpha. Alpha stays premultiplied in the output so a
     * canvas draw composites it without a second conversion. */
    float3 tint = float3(pc.tint_r, pc.tint_g, pc.tint_b);
    float3 straight = src.a > 0.0f ? src.rgb / src.a : float3(0.0f, 0.0f, 0.0f);
    float luma = dot(straight, float3(0.2126f, 0.7152f, 0.0722f));
    float3 tinted = lerp(straight, tint * (0.35f + 0.9f * luma), saturate(pc.strength));

    bindless_storage[NonUniformResourceIndex(oh)][int2(id.xy)] =
        float4(tinted * src.a, src.a);
}
