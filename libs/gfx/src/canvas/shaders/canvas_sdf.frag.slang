/*
 * canvas_sdf.frag.slang — Signed-distance-field fragment shader in Slang
 * (ADR-0118, ADR-0148, ADR-0175).
 */

#include "optics_gfx_sdf.slang"

struct SdfInstance {
    float4 sdf_inv;    /* inverse linear: a, b, c, d (row-major) */
    float4 sdf_radii;  /* corner radii: tl, tr, br, bl */
    float4 sdf_box;    /* cx, cy, hx, hy */
    float4 sdf_param;  /* stroke_hw, curvature, aa, _pad */
    float4 sdf_shadow; /* blur, spread, offset_x, offset_y (blur <= 0: shape mode) */
};

struct PushConstants {
    /* The SDF instance table starts at byte 32 of the shared canvas block.
     * Spell the padding as fields instead of [[vk::offset]]: Slang's reflection
     * reports explicit offsets as zero for pointer fields, while the SPIR-V
     * carries the real offset — explicit padding is the one spelling both
     * reflection and the emitted bytecode agree on (ADR-0199). */
    uint2 _pad0;
    uint2 _pad1;
    uint2 _pad2;
    uint2 _pad3;
    SdfInstance* sdf_instances; /* offset 32 */
};

[[vk::push_constant]]
PushConstants pc;

struct FragmentInput {
    [[vk::location(0)]] float4 v_color : COLOR0;
    float4 sv_position : SV_Position;
    [[vk::location(1)]] nointerpolation uint32_t v_sdf_idx : TEXCOORD0;
};

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target
{
    SdfInstance inst = pc.sdf_instances[input.v_sdf_idx];
    // The canvas viewport spans the framebuffer. Sample at the pixel
    // center independently of how the outer bands were triangulated.
    float2 rel = input.sv_position.xy - inst.sdf_box.xy;
    float2 p   = float2(inst.sdf_inv.x * rel.x + inst.sdf_inv.y * rel.y,
                        inst.sdf_inv.z * rel.x + inst.sdf_inv.w * rel.y);

    float d_caster = optics_gfx_sdf_rrect(p, inst.sdf_box.zw, inst.sdf_radii, inst.sdf_param.y);
    float aa = max(inst.sdf_param.z, 1e-4f);
    float cov;
    if (inst.sdf_shadow.x > 0.0f) {
        /* Analytic outer-only Gaussian drop shadow: strictly transparent inside
         * the caster silhouette (`d_caster <= -0.5 * aa`), smooth Gaussian tail
         * outside the shifted & spread shadow silhouette. */
        float outer_mask = clamp(0.5f + d_caster / aa, 0.0f, 1.0f);
        float2 p_sh = p - inst.sdf_shadow.zw;
        float d_sh = optics_gfx_sdf_rrect(p_sh, inst.sdf_box.zw, inst.sdf_radii, inst.sdf_param.y)
                     - inst.sdf_shadow.y;
        float sigma = max(inst.sdf_shadow.x * 0.5f, 1e-4f);
        float u = max(d_sh, 0.0f) / sigma;
        cov = exp(-0.5f * u * u) * outer_mask;
    } else {
        float d = optics_gfx_sdf_ring(d_caster, inst.sdf_param.x);
        cov = clamp(0.5f - d / aa, 0.0f, 1.0f);
    }

    return input.v_color * cov;
}
