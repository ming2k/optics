/*
 * bindless_contract.comp.slang — conformance kernel for the published
 * bindless descriptor ABI (<optics/gfx/shader_abi.h>, ADR-0182 / ADR-0210).
 *
 * Deliberately includes ONLY the installed <optics/gfx/shader_abi.h> header
 * and writes no binding number or handle mask literal of its own.
 *
 * Output: texel (0,0) = sampled(0,0).r + table[0]; every other texel zero.
 */

#include "optics/gfx/shader_abi.h"

[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE, 0)]]
Texture2D<float4> bindless_sampled[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> bindless_storage[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLER, 0)]]
SamplerState bindless_samplers[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER, 0)]]
RWByteAddressBuffer bindless_storage_buffers[];

struct PushConstants {
    uint32_t sampled_handle;
    uint32_t sampler_handle;
    uint32_t storage_handle;
    uint32_t table_handle;
    uint32_t width;
    uint32_t height;
};

[[vk::push_constant]]
PushConstants pc;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    if (dispatchID.x >= pc.width || dispatchID.y >= pc.height)
        return;

    float2 uv = float2(0.5f, 0.5f) / float2(float(pc.width), float(pc.height));
    uint32_t ih = pc.sampled_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t sh = pc.sampler_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t oh = pc.storage_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t bh = pc.table_handle & OPTICS_GFX_SHADER_SLOT_MASK;

    float4 sampled = bindless_sampled[NonUniformResourceIndex(ih)].SampleLevel(
        bindless_samplers[NonUniformResourceIndex(sh)], uv, 0.0f);
    uint table_value = bindless_storage_buffers[NonUniformResourceIndex(bh)].Load(0u);

    float4 value = float4((sampled.r * 255.0f + float(table_value)) / 255.0f, 0.0f, 0.0f, 1.0f);
    if (dispatchID.x != 0u || dispatchID.y != 0u)
        value = float4(0.0f, 0.0f, 0.0f, 0.0f);

    bindless_storage[NonUniformResourceIndex(oh)][int2(dispatchID.xy)] = value;
}
