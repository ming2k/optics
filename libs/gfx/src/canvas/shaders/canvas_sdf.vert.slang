/*
 * canvas_sdf.vert.slang — Batched SDF vertex shader in Slang.
 *
 * Pulls per-vertex position, premultiplied sRGB colour, and per-shape SDF
 * instance index (`_pad`) from the frame's transient ring via BDA. Passing the
 * shape index as a flat (nointerpolation) integer lets consecutive rounded
 * rects, circles, rings, and shadows coalesce into a single vkCmdDraw.
 */

#include "canvas_color.slang"

struct Vertex {
    float2   pos;
    uint32_t color;
    uint32_t sdf_idx;
};

struct PushConstants {
    Vertex*  verts;
    float2   inv_window_size;
    float2   _pad0;
};

[[vk::push_constant]]
PushConstants pc;

struct VertexOutput {
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float4 v_color : COLOR0;
    [[vk::location(1)]] float2 v_pos   : POSITION0;
    [[vk::location(2)]] nointerpolation uint32_t v_sdf_idx : TEXCOORD0;
};

[shader("vertex")]
VertexOutput main(uint vertexIndex : SV_VertexID)
{
    VertexOutput output;
    Vertex v = pc.verts[vertexIndex];
    float2 ndc = v.pos * pc.inv_window_size - float2(1.0f, 1.0f);
    output.sv_position = float4(ndc, 0.0f, 1.0f);

    uint32_t c = v.color;
    float4 packed_srgb = float4(
        float((c >> 16) & 0xFFu),
        float((c >>  8) & 0xFFu),
        float((c >>  0) & 0xFFu),
        float((c >> 24) & 0xFFu)
    ) / 255.0f;
    output.v_color = optics_gfx_decode_premul_srgb(packed_srgb);
    output.v_pos = v.pos;
    output.v_sdf_idx = v.sdf_idx;
    return output;
}
