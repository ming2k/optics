/*
 * canvas_output.frag.slang — Canvas output-transform fragment shader in Slang (ADR-0069).
 */

#include "canvas_color.slang"
#include "optics_gfx_bindless.slang"

#define OPTICS_GFX_OUTPUT_F_DECODE             0x1u
#define OPTICS_GFX_OUTPUT_F_NO_DITHER          0x2u
#define OPTICS_GFX_OUTPUT_F_IDENTITY_PRIMARIES 0x4u

struct PushConstants {
    float4   primaries_rows[3];
    uint32_t image_handle;
    uint32_t sampler_handle;
    uint32_t transfer;
    uint32_t flags;
    float    gamma;
    float    dither_levels;
    float    sdr_white_nits;
    float    uv_scale_u;
    float    uv_scale_v;
};

[[vk::push_constant]]
PushConstants pc;

struct FragmentInput {
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float2 v_uv : TEXCOORD0;
};

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target
{
    uint32_t ih = pc.image_handle & OPTICS_GFX_BINDLESS_SLOT_MASK;
    float4 c = optics_gfx_bindless_fetch(ih, int2(input.sv_position.xy));

    float a = c.a;
    float3 straight = (a == 1.0f) ? c.rgb : (a > 0.0f ? c.rgb / a : float3(0.0f, 0.0f, 0.0f));

    float sdr_white = pc.sdr_white_nits > 0.0f ? pc.sdr_white_nits : OPTICS_GFX_SDR_WHITE_NITS_DEFAULT;
    if ((pc.flags & OPTICS_GFX_OUTPUT_F_DECODE) != 0u) {
        float3 lin = optics_gfx_tf_decode3(int(pc.transfer), pc.gamma, straight);
        if (pc.transfer == OPTICS_GFX_TF_PQ)
            lin *= (10000.0f / sdr_white);
        else if (pc.transfer == OPTICS_GFX_TF_HLG)
            lin *= (1000.0f / sdr_white);
        float3 dec_lin = ((pc.flags & OPTICS_GFX_OUTPUT_F_IDENTITY_PRIMARIES) != 0u)
                             ? lin
                             : (pc.primaries_rows[0].xyz * lin.x +
                                pc.primaries_rows[1].xyz * lin.y +
                                pc.primaries_rows[2].xyz * lin.z);
        return float4((a == 1.0f) ? dec_lin : dec_lin * a, a);
    }

    float3 linear_col = ((pc.flags & OPTICS_GFX_OUTPUT_F_IDENTITY_PRIMARIES) != 0u)
                            ? straight
                            : (pc.primaries_rows[0].xyz * straight.x +
                               pc.primaries_rows[1].xyz * straight.y +
                               pc.primaries_rows[2].xyz * straight.z);
    float3 encoded;
    if (pc.transfer == OPTICS_GFX_TF_SRGB) {
        linear_col = optics_gfx_tonemap_shoulder(linear_col);
        float3 l = saturate(linear_col);
        float3 lo = l * 12.92f;
        float3 hi = 1.055f * pow(max(l, float3(0.0031308f)), float3(1.0f / 2.4f)) - 0.055f;
        encoded = select(l <= 0.0031308f, lo, hi);
    } else {
        if (pc.transfer == OPTICS_GFX_TF_PQ) {
            float3 nits = linear_col * sdr_white;
            float3 rolled = optics_gfx_tonemap_bt2390_shoulder(nits, 1000.0f, 10000.0f);
            linear_col = clamp(rolled / 10000.0f, 0.0f, 1.0f);
        } else if (pc.transfer == OPTICS_GFX_TF_HLG) {
            float3 nits = linear_col * sdr_white;
            float3 rolled = optics_gfx_tonemap_bt2390_shoulder(nits, 300.0f, 1000.0f);
            linear_col = clamp(rolled / 1000.0f, 0.0f, 1.0f);
        } else if (pc.transfer != OPTICS_GFX_TF_LINEAR) {
            linear_col = optics_gfx_tonemap_shoulder(linear_col);
        }
        encoded = optics_gfx_tf_encode3(int(pc.transfer), pc.gamma, linear_col);
    }
    float3 rgb = (a == 1.0f) ? encoded : encoded * a;
    if ((pc.flags & OPTICS_GFX_OUTPUT_F_NO_DITHER) == 0u)
        rgb += optics_gfx_dither_tpdf(input.sv_position.xy, pc.dither_levels);
    return float4(rgb, a);
}
