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
 * `libs/gfx/tests/shaders/test_bindless_contract.c` dispatches this header and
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

#include "optics/gfx/shader_abi.h"

/* Binding numbers inside set 0. ABI: append only, never renumber.
 *
 * The numbers live once, in <optics/gfx/shader_abi.h>, which the host headers include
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

#ifdef OPTICS_GFX_TARGET_METAL
/* Metal 3/4 bindless Argument Buffer (ADR-0212): fixed-capacity descriptor
 * arrays matching the host bindless heap defaults, bound at [[buffer(0)]]
 * while push constants ride [[buffer(1)]] via setBytes. */
struct OpticsBindlessHeap {
    Texture2D<float4>   sampled[16384];
    RWTexture2D<float4> storage[4096];
    SamplerState        samplers[256];
    RWByteAddressBuffer storage_buffers[4096];
};
ParameterBlock<OpticsBindlessHeap> optics_gfx_bindless_heap;
#define optics_gfx_bindless_sampled         optics_gfx_bindless_heap.sampled
#define optics_gfx_bindless_storage         optics_gfx_bindless_heap.storage
#define optics_gfx_bindless_samplers        optics_gfx_bindless_heap.samplers
#define optics_gfx_bindless_storage_buffers optics_gfx_bindless_heap.storage_buffers
#else
/* Vulkan: set 0, bindings 0..3 (unbounded descriptor indexing).
 * D3D12: explicit register spaces space1..space4 so every shader shares one
 * deterministic Root Signature (Root Constants at b0 space0). */
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE, 0)]] Texture2D<float4>
    optics_gfx_bindless_sampled[] : register(t0, space1);
#ifdef OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba16f")]]
RWTexture2D<float4> optics_gfx_bindless_storage[] : register(u0, space2);
#else
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> optics_gfx_bindless_storage[] : register(u0, space2);
#endif
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLER, 0)]] SamplerState
    optics_gfx_bindless_samplers[] : register(s0, space3);
/* Vulkan graphics pipelines only read binding 3. ByteAddressBuffer emits
 * NonWritable without requiring vertex/fragment stores and atomics.
 * DXIL uses the same UAV register range in every stage (ADR-0212). */
#if defined(OPTICS_GFX_BUFFER_WRITES) || defined(OPTICS_GFX_TARGET_DXIL)
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER, 0)]] RWByteAddressBuffer
    optics_gfx_bindless_storage_buffers[] : register(u0, space4);
#else
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER, 0)]] ByteAddressBuffer
    optics_gfx_bindless_storage_buffers[];
#endif
#endif

/* Array index of a packed handle, in the binding that handle names. */
uint32_t optics_gfx_bindless_slot(uint32_t handle)
{
    return handle & OPTICS_GFX_BINDLESS_SLOT_MASK;
}

uint32_t optics_gfx_bindless_binding(uint32_t handle)
{
    return handle >> OPTICS_GFX_BINDLESS_SLOT_SHIFT;
}

/* Sample at normalised UV with the fragment shader's implicit derivatives.
 * Handles come from dynamically uniform push constants across a draw/dispatch,
 * so direct indexing avoids unnecessary NonUniform waterfall scalarization. */
float4 optics_gfx_bindless_sample(uint32_t image_handle, uint32_t sampler_handle, float2 uv)
{
    return optics_gfx_bindless_sampled[optics_gfx_bindless_slot(image_handle)]
        .Sample(optics_gfx_bindless_samplers[optics_gfx_bindless_slot(sampler_handle)], uv);
}

/* Sample at normalised UV and an explicit mip level. This also works in compute
 * shaders on the baseline device, which enables no compute derivative feature. */
float4 optics_gfx_bindless_sample_level(uint32_t image_handle, uint32_t sampler_handle,
                                        float2 uv, float lod)
{
    return optics_gfx_bindless_sampled[optics_gfx_bindless_slot(image_handle)]
        .SampleLevel(optics_gfx_bindless_samplers[optics_gfx_bindless_slot(sampler_handle)], uv,
                     lod);
}

/* Fetch without filtering: `pixel` is an integer texel coordinate. */
float4 optics_gfx_bindless_fetch(uint32_t image_handle, int2 pixel)
{
    return optics_gfx_bindless_sampled[optics_gfx_bindless_slot(image_handle)][pixel];
}

/* Write one texel to the storage image named by `image_handle`, in the
 * pipeline's storage format. Handles come from dynamically uniform push
 * constants across a dispatch, so direct indexing works identically on
 * Vulkan, Direct3D 12, and Metal (ADR-0212). */
void optics_gfx_bindless_store(uint32_t image_handle, int2 pixel, float4 value)
{
    optics_gfx_bindless_storage[optics_gfx_bindless_slot(image_handle)][pixel] = value;
}

/* Cross-native 8-byte buffer reference (ADR-0212): low 32 bits carry the
 * packed storage-buffer bindless handle, high 32 bits carry the byte offset
 * within that buffer. Replaces raw BDA pointers (`T*`) so the same Slang
 * shader compiles cleanly to SPIR-V 1.6, DXIL SM 6.6, and Metal MSL. */
struct OpticsBufRef {
    uint32_t handle;
    uint32_t offset;
};

T optics_gfx_buf_load<T>(OpticsBufRef ref, uint32_t byte_offset)
{
    return optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .Load<T>(ref.offset + byte_offset);
}

uint32_t optics_gfx_buf_load_u32(OpticsBufRef ref, uint32_t byte_offset)
{
    return optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .Load(ref.offset + byte_offset);
}

int32_t optics_gfx_buf_load_i32(OpticsBufRef ref, uint32_t byte_offset)
{
    return asint(optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
                     .Load(ref.offset + byte_offset));
}

#ifdef OPTICS_GFX_BUFFER_WRITES
void optics_gfx_buf_store<T>(OpticsBufRef ref, uint32_t byte_offset, T value)
{
    optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .Store<T>(ref.offset + byte_offset, value);
}

void optics_gfx_buf_store_u32(OpticsBufRef ref, uint32_t byte_offset, uint32_t value)
{
    optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .Store(ref.offset + byte_offset, value);
}

void optics_gfx_buf_store_i32(OpticsBufRef ref, uint32_t byte_offset, int32_t value)
{
    optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .Store(ref.offset + byte_offset, asuint(value));
}

void optics_gfx_buf_atomic_add_u32(OpticsBufRef ref, uint32_t byte_offset, uint32_t value,
                                   out uint32_t original)
{
    optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .InterlockedAdd(ref.offset + byte_offset, value, original);
}

void optics_gfx_buf_atomic_add_i32(OpticsBufRef ref, uint32_t byte_offset, int32_t value)
{
    uint32_t ignored = 0u;
    optics_gfx_bindless_storage_buffers[optics_gfx_bindless_slot(ref.handle)]
        .InterlockedAdd(ref.offset + byte_offset, asuint(value), ignored);
}

#endif /* OPTICS_GFX_BUFFER_WRITES */

#endif /* OPTICS_GFX_BINDLESS_SLANG */
