/*
 * triangle_attr4.vert.slang — a four-component vertex input, used to prove that
 * a pipeline may bind a packed four-component format (RGBA8_UNORM) for a float4
 * input while still matching the shader's component count (ADR-0199).
 */

struct VertexInput {
    [[vk::location(0)]] float4 in_color : COLOR0;
};

struct VertexOutput {
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float3 v_color : COLOR0;
};

[shader("vertex")]
VertexOutput main(VertexInput input) {
    VertexOutput output;
    output.sv_position = float4(0.0f, 0.0f, 0.0f, 1.0f);
    output.v_color = input.in_color.rgb;
    return output;
}
