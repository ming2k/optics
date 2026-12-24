/*
 * canvas_sdf.vert.slang — Batched SDF vertex shader in Slang.
 *
 * Pulls per-vertex position, straight sRGB colour, and per-shape SDF
 * instance index (`_pad`) from the frame's transient ring via OpticsBufRef. Passing the
 * shape index as a flat (nointerpolation) integer lets consecutive rounded
 * rects, circles, rings, and shadows coalesce into a single vkCmdDraw.
 */

#include "canvas_color.slang"
#include "optics_gfx_bindless.slang"

struct Vertex {
    float2   pos;
    uint32_t color;
    uint32_t sdf_idx;
};

struct PushConstants {
    OpticsBufRef verts;
    float2       inv_window_size;
    float2       _pad0;
};

[[vk::push_constant]]
PushConstants pc;

struct VertexOutput {
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float4 v_color : COLOR0;
    [[vk::location(1)]] nointerpolation uint32_t v_sdf_idx : TEXCOORD0;
};

[shader("vertex")]
VertexOutput main(uint vertexIndex : SV_VertexID)
{
    VertexOutput output;
    Vertex v = optics_gfx_buf_load<Vertex>(pc.verts, vertexIndex * 16u);
    float2 ndc = v.pos * pc.inv_window_size - float2(1.0f, 1.0f);
#if defined(OPTICS_GFX_TARGET_DXIL) || defined(OPTICS_GFX_TARGET_METAL)
    ndc.y = -ndc.y;
#endif
    output.sv_position = float4(ndc, 0.0f, 1.0f);

    output.v_color = optics_gfx_unpack_color(v.color);
    output.v_sdf_idx = v.sdf_idx;
    return output;
}
