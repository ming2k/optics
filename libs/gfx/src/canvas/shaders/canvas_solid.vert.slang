/*
 * canvas_solid.vert.slang — Canvas vertex shader in Slang.
 *
 * Vertex pulling via buffer device address: push constants carry the
 * GPU pointer to the per-frame vertex slice, and the shader indexes
 * it by SV_VertexID. No vertex input layout configured.
 */

#include "canvas_color.slang"
#include "optics_gfx_bindless.slang"

struct Vertex {
    float2   pos;
    uint32_t color;
    uint32_t _pad;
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
    [[vk::location(1)]] float2 v_pos   : POSITION0;
    [[vk::location(2)]] float2 v_uv    : TEXCOORD0;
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
    output.v_pos = v.pos;
    output.v_uv = float2(float(v._pad & 0xFFFFu), float(v._pad >> 16)) / 65535.0f;
    return output;
}
