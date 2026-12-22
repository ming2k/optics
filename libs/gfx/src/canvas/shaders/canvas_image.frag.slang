/*
 * canvas_image.frag.slang — Canvas image fragment shader in Slang.
 * Bindless textures + sampler.
 */

#include "canvas_image_common.slang"
#include "optics_gfx_sdf.slang"

struct GradStop {
    float    t;
    uint32_t color;
};

struct PushConstants {
    uint2        verts;
    float2       inv_window_size;
    OpticsBufRef color_params;
    uint32_t     kind;
    uint32_t     num_stops;
    float2       grad_from;
    float2       grad_to;
    float        grad_radius;
    uint32_t     chroma_handle;
    GradStop     stops[8];
    uint32_t     image_handle;
    uint32_t     sampler_handle;
    float4       image_dst;
    float4       image_src;
};

[[vk::push_constant]]
PushConstants pc;

struct FragmentInput {
    [[vk::location(0)]] float4 v_color : COLOR0;
    [[vk::location(1)]] float2 v_pos   : POSITION0;
    [[vk::location(2)]] float2 v_uv    : TEXCOORD0;
};

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target {
    float2 uv = pc.image_src.xy + input.v_uv * pc.image_src.zw;
    uint32_t kind = pc.kind & 0xFFu;
    uint32_t ih = pc.image_handle & OPTICS_GFX_BINDLESS_SLOT_MASK;
    uint32_t sh = pc.sampler_handle & OPTICS_GFX_BINDLESS_SLOT_MASK;

    float4 texel;
    if ((pc.kind & OPTICS_GFX_CANVAS_PUSH_YCBCR) != 0u) {
        /* Limited-range (studio swing) Y'CbCr -> R'G'B'. A P010 plane view is
         * R16/R16G16_UNORM, which normalises the upper ten bits to the same
         * [0, 1] scale as an 8-bit NV12 plane. */
        float y = optics_gfx_bindless_sample(pc.image_handle, pc.sampler_handle, uv).r;
        float2 cbcr = optics_gfx_bindless_sample(pc.chroma_handle, pc.sampler_handle, uv).rg;
        float yy = (y - (16.0f / 255.0f)) * (255.0f / 219.0f);
        float cb = (cbcr.x - (128.0f / 255.0f)) * (255.0f / 224.0f);
        float cr = (cbcr.y - (128.0f / 255.0f)) * (255.0f / 224.0f);
        float3 rgb;
        if ((pc.kind & OPTICS_GFX_CANVAS_PUSH_YCBCR_BT2020) != 0u)
            rgb = float3(yy + 1.4746f * cr, yy - 0.164553f * cb - 0.571353f * cr, yy + 1.8814f * cb);
        else
            rgb = float3(yy + 1.5748f * cr, yy - 0.187324f * cb - 0.468124f * cr, yy + 1.8556f * cb);
        texel = float4(saturate(rgb), 1.0f);
    } else {
        texel = optics_gfx_bindless_sample(pc.image_handle, pc.sampler_handle, uv);
    }

    if (kind == 6u)
        texel.a = 1.0f;

    texel = optics_gfx_canvas_decode_texel(texel, pc.kind, sh, pc.color_params);

    if (kind == 4u) {
        return input.v_color * texel.r;
    } else {
        float4 out_col = texel * input.v_color;
        if (kind == 6u)
            out_col.a = 1.0f;
        // Matching rounded image clips reuse the gradient radius slot in pixels.
        if (pc.grad_radius > 0.0f) {
            float distance = optics_gfx_sdf_rrect(input.v_pos - pc.image_dst.xy,
                                                   pc.image_dst.zw, pc.grad_radius.xxxx, 0.0f);
            out_col *= saturate(0.5f - distance);
        }
        // The image push layout reserves the gradient endpoints for a
        // premultiplied linear overlay. Both are zero on an ordinary draw.
        if (pc.grad_to.y > 0.0f)
            out_col = float4(pc.grad_from, pc.grad_to) + out_col * (1.0f - pc.grad_to.y);
        return out_col;
    }
}
