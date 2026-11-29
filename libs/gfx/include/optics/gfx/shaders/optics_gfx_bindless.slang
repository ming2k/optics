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
 *     } pc;
 *
 *     [shader("compute")] [numthreads(8, 8, 1)]
 *     void main(uint3 id : SV_DispatchThreadID)
 *     {
 *         float4 c = optics_gfx_bindless_sample(pc.input_handle, pc.sampler_handle,
 *                                               float2(id.xy) + 0.5f);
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

/* Binding numbers inside set 0. ABI: append only, never renumber. */
static const uint32_t OPTICS_GFX_BINDLESS_SLOT_SHIFT = 28u;
static const uint32_t OPTICS_GFX_BINDLESS_SLOT_MASK = 0x0fffffffu;

static const uint32_t OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE = 0u;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE = 1u;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_SAMPLER = 2u;
static const uint32_t OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER = 3u;

[[vk::binding(0, 0)]] Texture2D<float4> optics_gfx_bindless_sampled[];
#ifdef OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4>
    optics_gfx_bindless_storage[];
#else
[[vk::binding(1, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4>
    optics_gfx_bindless_storage[];
#endif
[[vk::binding(2, 0)]] SamplerState optics_gfx_bindless_samplers[];
[[vk::binding(3, 0)]] RWByteAddressBuffer optics_gfx_bindless_storage_buffers[];

/* Array index of a packed handle, in the binding that handle names. */
uint32_t optics_gfx_bindless_slot(uint32_t handle)
{
    return handle & OPTICS_GFX_BINDLESS_SLOT_MASK;
}

uint32_t optics_gfx_bindless_binding(uint32_t handle)
{
    return handle >> OPTICS_GFX_BINDLESS_SLOT_SHIFT;
}

/* Sample the image named by `image_handle` through `sampler_handle` at `uv`
 * (normalised [0,1] texture space, not pixel space). */
float4 optics_gfx_bindless_sample(uint32_t image_handle, uint32_t sampler_handle, float2 uv)
{
    return optics_gfx_bindless_sampled[NonUniformResourceIndex(
                                           optics_gfx_bindless_slot(image_handle))]
        .Sample(optics_gfx_bindless_samplers[NonUniformResourceIndex(
                                                optics_gfx_bindless_slot(sampler_handle))],
                uv);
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
