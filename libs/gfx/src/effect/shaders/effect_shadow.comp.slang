/*
 * effect_shadow.comp.slang — Drop shadow compute pipeline in Slang (ADR-0074).
 */

/* 16F working space selects the rgba16f storage variant (ADR-0069). */
#ifdef EFFECT_STORAGE_RGBA16F
#define OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
#endif
#include "optics_gfx_bindless.slang"

struct PushConstants {
    uint32_t in_handle;
    uint32_t sampler_handle;
    uint32_t out_handle;
    uint32_t width;
    uint32_t height;
    int32_t  radius;
    float    sigma;
    uint32_t mode; /* 0 = horizontal, 1 = vertical, 2 = combine */
    float    offset_x;
    float    offset_y;
    float    tint_r;
    float    tint_g;
    float    tint_b;
    float    alpha;
};

[[vk::push_constant]]
PushConstants pc;

groupshared float kernel_weights[65];

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 groupThreadID : SV_GroupThreadID, uint3 dispatchID : SV_DispatchThreadID)
{
    if (pc.mode <= 1u) {
        uint32_t local_index = groupThreadID.y * 16u + groupThreadID.x;
        if (local_index <= uint32_t(pc.radius)) {
            float i = float(local_index);
            float two_sigma_sq = 2.0f * pc.sigma * pc.sigma;
            kernel_weights[local_index] = exp(-(i * i) / two_sigma_sq);
            if (pc.radius == 0) kernel_weights[0] = 1.0f;
        }
        GroupMemoryBarrierWithGroupSync();

        uint2 p = dispatchID.xy;
        if (p.x >= pc.width || p.y >= pc.height) return;

        uint32_t oh = pc.out_handle     & OPTICS_GFX_BINDLESS_SLOT_MASK;
        float2 inv_size = 1.0f / float2(float(pc.width), float(pc.height));
        float2 base_uv  = (float2(p) + 0.5f) * inv_size;

        if (pc.radius == 0) {
            float4 c = optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle, base_uv,
                                                       0.0f);
            optics_gfx_bindless_storage[oh][int2(p)] = c;
            return;
        }

        /* Bilinear tap-pairing: halves texture fetches per pixel per pass. */
        float2 step_uv = (pc.mode == 0u) ? float2(inv_size.x, 0.0f) : float2(0.0f, inv_size.y);
        float  w0 = kernel_weights[0];
        float  weight_sum = w0;
        float4 colour_sum =
            optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle, base_uv, 0.0f) * w0;

        int32_t i = 1;
        for (; i + 1 <= pc.radius; i += 2) {
            float  wa = kernel_weights[i];
            float  wb = kernel_weights[i + 1];
            float  w_pair = wa + wb;
            float  t = (w_pair > 0.0f) ? (float(i) + wb / w_pair) : float(i);
            float2 off = step_uv * t;
            colour_sum += optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle,
                                                           base_uv + off, 0.0f) *
                          w_pair;
            colour_sum += optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle,
                                                           base_uv - off, 0.0f) *
                          w_pair;
            weight_sum += 2.0f * w_pair;
        }
        if (i <= pc.radius) {
            float  w = kernel_weights[i];
            float2 off = step_uv * float(i);
            colour_sum += optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle,
                                                           base_uv + off, 0.0f) *
                          w;
            colour_sum += optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle,
                                                           base_uv - off, 0.0f) *
                          w;
            weight_sum += 2.0f * w;
        }
        float4 result = colour_sum / weight_sum;
        optics_gfx_bindless_storage[oh][int2(p)] = result;
        return;
    }

    // mode 2: combine
    uint2 p = dispatchID.xy;
    if (p.x >= pc.width || p.y >= pc.height) return;

    uint32_t oh = pc.out_handle     & OPTICS_GFX_BINDLESS_SLOT_MASK;
    float2 inv_size = 1.0f / float2(float(pc.width), float(pc.height));
    float2 base_uv  = (float2(p) + 0.5f) * inv_size;
    float2 offset_uv = float2(pc.offset_x, pc.offset_y) * inv_size;

    float m = optics_gfx_bindless_sample_level(pc.in_handle, pc.sampler_handle,
                                              base_uv - offset_uv, 0.0f).a;
    float4 tinted = float4(pc.tint_r, pc.tint_g, pc.tint_b, m * pc.alpha);
    optics_gfx_bindless_storage[oh][int2(p)] = float4(tinted.rgb * tinted.a, tinted.a);
}
