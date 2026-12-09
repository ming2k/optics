/*
 * optics_gfx_bindless.slang — the shader half of the bindless descriptor
 * contract (ADR-0182).
 *
 * Every pipeline gfx creates binds one descriptor set at `set = 0` holding
 * four unbounded arrays: sampled images, storage images, samplers, and
 * storage buffers. A push-constant `uint32_t` carries a packed handle: the
 * binding in the top 4 bits, the array slot in the low 28.
 *
 * Include this from a custom effect shader instead of restating the binding
 * numbers, the slot mask, or the storage-image pixel format:
 *
 *     #include "optics_gfx_bindless.slang"
 *
 *     [[vk::push_constant]] struct Push {
 *         uint32_t input_handle;
 *         uint32_t sampler_handle;
 *         uint32_t output_handle;
 *         uint32_t width;
 *         uint32_t height;
 *     } pc;
 *
 *     [shader("compute")] [numthreads(8, 8, 1)]
 *     void main(uint3 id : SV_DispatchThreadID)
 *     {
 *         if (id.x >= pc.width || id.y >= pc.height)
 *             return;
 *         float2 uv = (float2(id.xy) + 0.5f) / float2(pc.width, pc.height);
 *         float4 c = optics_gfx_bindless_sample_level(pc.input_handle, pc.sampler_handle, uv, 0.0f);
 *         optics_gfx_bindless_store(pc.output_handle, int2(id.xy), c);
 *     }
 *
 * The host counterpart is <optics/gfx/vulkan.h>: `optics_gfx_bindless_handle_pack`,
 * `optics_gfx_bindless_handle_binding`, `optics_gfx_bindless_handle_slot`.
 * `tests/gfx/integration/test_bindless_contract.c` dispatches this header and
 * the host accessors against each other, so neither side can drift.
 *
 * Storage-image pixel format
 *   The storage array is declared with ONE format per pipeline: `rgba8` by
 *   default, `rgba16f` when the pipeline is built for 16F working space (the
 *   way gfx's own effects ship two SPIR-V variants, ADR-0069). Define
 *   OPTICS_GFX_BINDLESS_STORAGE_RGBA16F before including this header for the
 *   16F variant. A dispatch may only write images of the matching format.
 */

#ifndef OPTICS_GFX_BINDLESS_SLANG
#define OPTICS_GFX_BINDLESS_SLANG

#include "optics_gfx_abi.h"

/* Binding numbers inside set 0. ABI: append only, never renumber.
 *
 * The numbers live once, in optics_gfx_abi.h, which the host headers include
 * and tie to their enums with static_assert (ADR-0197). These are this
 * translation unit's names for them, kept because shaders read better with a
 * `OPTICS_GFX_BINDLESS_` prefix and because a mask is a value here, not a
 * preprocessor token. */
static const uint32_t OPTICS_GFX_BINDLESS_SLOT_SHIFT = OPTICS_GFX_SHADER_SLOT_SHIFT;
static const uint32_t OPTICS_GFX_BINDLESS_SLOT_MASK = OPTICS_GFX_SHADER_SLOT_MASK;

static const uint32_t OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE =
    OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE =
    OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_SAMPLER = OPTICS_GFX_SHADER_BINDING_SAMPLER;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER =
    OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER;

[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE, 0)]] Texture2D<float4>
    optics_gfx_bindless_sampled[];
#ifdef OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba16f")]]
RWTexture2D<float4> optics_gfx_bindless_storage[];
#else
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> optics_gfx_bindless_storage[];
#endif
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLER, 0)]] SamplerState
    optics_gfx_bindless_samplers[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER, 0)]] RWByteAddressBuffer
    optics_gfx_bindless_storage_buffers[];

/* Array index of a packed handle, in the binding that handle names. */
uint32_t optics_gfx_bindless_slot(uint32_t handle)
{
    return handle & OPTICS_GFX_BINDLESS_SLOT_MASK;
}

uint32_t optics_gfx_bindless_binding(uint32_t handle)
{
    return handle >> OPTICS_GFX_BINDLESS_SLOT_SHIFT;
}

/* Sample at normalised UV with the fragment shader's implicit derivatives. */
float4 optics_gfx_bindless_sample(uint32_t image_handle, uint32_t sampler_handle, float2 uv)
{
    return optics_gfx_bindless_sampled[NonUniformResourceIndex(
                                           optics_gfx_bindless_slot(image_handle))]
        .Sample(optics_gfx_bindless_samplers[NonUniformResourceIndex(
                                                optics_gfx_bindless_slot(sampler_handle))],
                uv);
}

/* Sample at normalised UV and an explicit mip level. This also works in compute
 * shaders on the baseline device, which enables no compute derivative feature. */
float4 optics_gfx_bindless_sample_level(uint32_t image_handle, uint32_t sampler_handle,
                                        float2 uv, float lod)
{
    return optics_gfx_bindless_sampled[NonUniformResourceIndex(
                                           optics_gfx_bindless_slot(image_handle))]
        .SampleLevel(optics_gfx_bindless_samplers[NonUniformResourceIndex(
                                                     optics_gfx_bindless_slot(sampler_handle))],
                     uv, lod);
}

/* Fetch without filtering: `pixel` is an integer texel coordinate. */
float4 optics_gfx_bindless_fetch(uint32_t image_handle, int2 pixel)
{
    return optics_gfx_bindless_sampled[NonUniformResourceIndex(optics_gfx_bindless_slot(image_handle))]
        [pixel];
}

/* Write one texel to the storage image named by `image_handle`, in the
 * pipeline's storage format. */
void optics_gfx_bindless_store(uint32_t image_handle, int2 pixel, float4 value)
{
    optics_gfx_bindless_storage[NonUniformResourceIndex(optics_gfx_bindless_slot(image_handle))]
                               [pixel] = value;
}

#endif /* OPTICS_GFX_BINDLESS_SLANG */
