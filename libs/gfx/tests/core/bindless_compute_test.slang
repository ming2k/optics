#ifndef OPTICS_GFX_BUFFER_WRITES
#define OPTICS_GFX_BUFFER_WRITES
#endif
#ifndef OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
#define OPTICS_GFX_BINDLESS_STORAGE_RGBA16F
#endif
#include "optics_gfx_bindless.slang"

struct ProbePush {
    uint32_t pass;
    uint32_t input_h;
    uint32_t lut_h;
    uint32_t sampler_h;
    uint32_t params_h;
    uint32_t mid_h;
    uint32_t out_h;
    uint32_t width;
    uint32_t height;
};

[[vk::push_constant]] ProbePush pc;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    if (pc.pass == 0u) {
        float2 uv = (float2(id.xy) + 0.5f) / float2(pc.width, pc.height);
        float4 src = optics_gfx_bindless_sample_level(pc.input_h, pc.sampler_h, uv, 0.0f);
        float4 lut = optics_gfx_bindless_fetch(pc.lut_h, int2(0, 0));
        OpticsBufRef params = { pc.params_h, 0u };
        float gain = optics_gfx_buf_load<float>(params, 0u);
        float4 out_px = float4(saturate(src.rgb * gain + lut.rgb), 1.0f);
        optics_gfx_bindless_store(pc.mid_h, int2(id.xy), out_px);
    } else {
        float2 uv = (float2(id.xy) + 0.5f) / float2(pc.width, pc.height);
        float4 mid = optics_gfx_bindless_sample_level(pc.mid_h, pc.sampler_h, uv, 0.0f);
        uint32_t r = (uint32_t)round(saturate(mid.r) * 255.0f);
        uint32_t g = (uint32_t)round(saturate(mid.g) * 255.0f);
        uint32_t b = (uint32_t)round(saturate(mid.b) * 255.0f);
        uint32_t a = (uint32_t)round(saturate(mid.a) * 255.0f);
        uint32_t packed = r | (g << 8) | (b << 16) | (a << 24);
        OpticsBufRef out_ref = { pc.out_h, 0u };
        optics_gfx_buf_store_u32(out_ref, (id.y * pc.width + id.x) * 4u, packed);
    }
}
