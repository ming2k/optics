/*
 * canvas_image_common.slang — shared bindless texture/sampler bindings and
 * colour-management decode helpers for canvas image and vector fragment shaders.
 */

#ifndef CANVAS_IMAGE_COMMON_SLANG
#define CANVAS_IMAGE_COMMON_SLANG

#include "canvas_color.slang"
#include "canvas_image_flags.h"
#include "optics_gfx_bindless.slang"

float4 optics_gfx_canvas_ycbcr(float y, float2 cbcr, uint32_t kind) {
    /* Reconstruct code values before removing the digital pedestal.
     * P010 stores each ten-bit sample in the high bits of a UNORM16. */
    bool p010 = (kind & OPTICS_GFX_CANVAS_PUSH_YCBCR_P010) != 0u;
    bool full = (kind & OPTICS_GFX_CANVAS_PUSH_YCBCR_FULL) != 0u;
    float scale = p010 ? (65535.0f / 64.0f) : 255.0f;
    float stepSize = p010 ? 4.0f : 1.0f;
    float peak = p010 ? 1023.0f : 255.0f;
    float yy = (y * scale - (full ? 0.0f : 16.0f * stepSize))
               / (full ? peak : 219.0f * stepSize);
    float2 uvCode = (cbcr * scale - 128.0f * stepSize) / (full ? peak : 224.0f * stepSize);
    float cb = uvCode.x;
    float cr = uvCode.y;
    float3 rgb;
    if ((kind & OPTICS_GFX_CANVAS_PUSH_YCBCR_BT2020) != 0u)
        rgb = float3(yy + 1.4746f * cr, yy - 0.164553f * cb - 0.571353f * cr, yy + 1.8814f * cb);
    else if ((kind & OPTICS_GFX_CANVAS_PUSH_YCBCR_BT601) != 0u)
        rgb = float3(yy + 1.402f * cr, yy - 0.344136f * cb - 0.714136f * cr, yy + 1.772f * cb);
    else
        rgb = float3(yy + 1.5748f * cr, yy - 0.187324f * cb - 0.468124f * cr, yy + 1.8556f * cb);
    return float4(saturate(rgb), 1.0f);
}

struct ColorParams {
    float4   primaries[3];
    uint32_t transfer;
    float    gamma;
    uint32_t lut_handle;
    uint32_t lut_size;
};

float3 optics_gfx_canvas_sample_lut3d(uint32_t ih, uint32_t sh, float n, float3 e) {
    float3 c = clamp(e, 0.0f, 1.0f) * (n - 1.0f);
    float b0 = floor(c.b);
    float b1 = min(b0 + 1.0f, n - 1.0f);
    float2 uv0 = float2((b0 * n + c.r + 0.5f) / (n * n), (c.g + 0.5f) / n);
    float2 uv1 = float2((b1 * n + c.r + 0.5f) / (n * n), (c.g + 0.5f) / n);
    float3 s0 = optics_gfx_bindless_sampled[optics_gfx_bindless_slot(ih)]
                    .SampleLevel(optics_gfx_bindless_samplers[optics_gfx_bindless_slot(sh)], uv0,
                                 0.0f)
                    .rgb;
    float3 s1 = optics_gfx_bindless_sampled[optics_gfx_bindless_slot(ih)]
                    .SampleLevel(optics_gfx_bindless_samplers[optics_gfx_bindless_slot(sh)], uv1,
                                 0.0f)
                    .rgb;
    return lerp(s0, s1, c.b - b0);
}

float4 optics_gfx_canvas_decode_texel(float4 texel, uint32_t kind, uint32_t sh,
                                      OpticsBufRef color_params) {
    if ((kind & OPTICS_GFX_CANVAS_PUSH_HAS_COLOR_PARAMS) != 0u) {
        ColorParams cp = optics_gfx_buf_load<ColorParams>(color_params, 0u);
        float a = texel.a;
        float3 straight = a > 0.0f ? texel.rgb / a : float3(0.0f, 0.0f, 0.0f);
        if (cp.lut_handle != 0xFFFFFFFFu) {
            straight = optics_gfx_canvas_sample_lut3d(cp.lut_handle, sh, float(cp.lut_size), straight);
        } else {
            float3 dec = optics_gfx_decode_to_working(int(cp.transfer), cp.gamma, straight);
            straight = cp.primaries[0].xyz * dec.x + cp.primaries[1].xyz * dec.y +
                       cp.primaries[2].xyz * dec.z;
        }
        return float4(straight * a, a);
    }
    if ((kind & OPTICS_GFX_CANVAS_PUSH_DECODE_SRGB) != 0u)
        return optics_gfx_decode_premul_texel_srgb(texel);
    return texel;
}

#endif /* CANVAS_IMAGE_COMMON_SLANG */
