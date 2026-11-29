/*
 * bindless_contract.comp.slang — conformance kernel for the published
 * bindless descriptor contract (ADR-0182).
 *
 * Deliberately includes ONLY the installed header and writes no binding
 * number, mask, or pixel format of its own. If the header and the host-side
 * accessors ever disagree, the pixels this kernel produces stop matching
 * `test_bindless_contract.c`'s expectation.
 *
 * Output: texel (0,0) = sampled(0,0).r + table[0]; every other texel zero.
 */

#include "optics_gfx_bindless.slang"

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

    float4 sampled = optics_gfx_bindless_sample(pc.sampled_handle, pc.sampler_handle,
                                                float2(0.5f, 0.5f) /
                                                    float2(float(pc.width), float(pc.height)));

    /* Binding 3 through the same packed-handle rule as the images: the handle
     * names the array slot of the buffer *descriptor*, and the shader indexes
     * inside that buffer with a byte offset of its own. */
    uint buffer_slot = optics_gfx_bindless_slot(pc.table_handle);
    uint table_value =
        optics_gfx_bindless_storage_buffers[NonUniformResourceIndex(buffer_slot)].Load(0u);

    float4 value = float4((sampled.r * 255.0f + float(table_value)) / 255.0f, 0.0f, 0.0f, 1.0f);
    if (dispatchID.x != 0u || dispatchID.y != 0u)
        value = float4(0.0f, 0.0f, 0.0f, 0.0f);

    optics_gfx_bindless_store(pc.storage_handle, int2(dispatchID.xy), value);
}
