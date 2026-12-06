/*
 * shader_window.vert.slang — a full-screen triangle.
 *
 * No vertex buffer and no vertex inputs: the three vertices are derived from
 * SV_VertexID, which keeps the example focused on the fragment shader. The
 * triangle is oversized so its visible part covers the whole viewport; the
 * redundant corners are clipped, which is the standard "big triangle" trick and
 * costs one triangle per frame.
 *
 * The push block is declared here only to mirror the fragment stage's extent:
 * a gfx graphics pipeline has one layout for both stages, and
 * `optics_gfx_graphics_pipeline_create` rejects a pair that disagrees. The fields
 * are declared (not just reserved) so the reflection emits real offsets and the
 * example reads like the fragment shader beside it.
 */

struct Push {
    float2 resolution;
    float  aspect;
    float  time;
    float2 pointer;
};

[[vk::push_constant]] Push pc;

struct VertexOutput {
    float4 sv_position : SV_Position;
    /* Normalised [0,1] across the viewport, y down. The fragment shader works
     * in this space so the aspect correction is one multiply, not a per-pixel
     * division by resolution. */
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput main(uint vertex_id : SV_VertexID)
{
    /* (0,0) (2,0) (0,2) in uv space -> a triangle covering the whole [0,1]^2
     * square once clipped. */
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);

    VertexOutput output;
    output.sv_position = float4(uv * 2.0f - 1.0f, 0.0f, 1.0f);
    output.uv = float2(uv.x, 1.0f - uv.y); /* flip so v grows downward on screen */
    return output;
}
