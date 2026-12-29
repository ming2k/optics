struct PushConstants {
    float4 columns[4];
    float4 tint;
    float4 uvRect;
#if defined(DEPTH_ONLY) || defined(MATERIAL)
    float4 depthFromClip[4];
#endif
};

[[vk::push_constant]]
PushConstants pc;

struct VertexInput {
    [[vk::location(0)]] float4 position : POSITION0;
#ifndef DEPTH_ONLY
    [[vk::location(1)]] float4 color : COLOR0;
#endif
    [[vk::location(2)]] float2 uv : TEXCOORD0;
#ifdef MATERIAL
    [[vk::location(3)]] float3 normal : NORMAL0;
    [[vk::location(4)]] float4 tangent : TANGENT0;
    // Per-instance attributes, supplied by the transient buffer.
    [[vk::location(5)]] float4 n0 : TEXCOORD1;
    [[vk::location(6)]] float4 n1 : TEXCOORD2;
    [[vk::location(7)]] float4 n2 : TEXCOORD3;
    [[vk::location(8)]] float4 params0 : TEXCOORD4;
    [[vk::location(9)]] float4 params1 : TEXCOORD5;
#endif
};

struct VertexOutput {
    float4 position : SV_Position;
#ifndef DEPTH_ONLY
    [[vk::location(0)]] float4 color : COLOR0;
#endif
    [[vk::location(1)]] float2 uv : TEXCOORD0;
#ifdef MATERIAL
    [[vk::location(2)]] float3 normal : NORMAL0;
    [[vk::location(3)]] float4 tangent : TANGENT0;
    [[vk::location(4)]] float4 params0 : TEXCOORD1;
    [[vk::location(5)]] float4 params1 : TEXCOORD2;
    [[vk::location(6)]] float4 depthPosition : TEXCOORD3;
#endif
};

[shader("vertex")]
VertexOutput main(VertexInput input)
{
    VertexOutput output;
    float4 v = input.position;
    float4 clip = pc.columns[0] * v.x + pc.columns[1] * v.y +
                  pc.columns[2] * v.z + pc.columns[3] * v.w;
#if defined(DEPTH_ONLY) || defined(MATERIAL)
    float4 depth = pc.depthFromClip[0] * clip.x + pc.depthFromClip[1] * clip.y +
                   pc.depthFromClip[2] * clip.z + pc.depthFromClip[3] * clip.w;
#endif
#ifdef DEPTH_ONLY
    output.position = depth;
#else
    output.position = clip;
    output.color = input.color * pc.tint;
#endif
#ifdef MATERIAL
    float3 x = input.n0.xyz;
    float3 y = input.n1.xyz;
    float3 z = input.n2.xyz;
    float3 n = x * input.normal.x + y * input.normal.y + z * input.normal.z;
    // Cofactors give the direction of the inverse transpose without
    // dividing by a possibly singular determinant. Preserve handedness.
    float3 tx = cross(y, z);
    float determinant = dot(x, tx);
    float orientation = isfinite(determinant) ? sign(determinant) : 0.0f;
    float3 t = tx * input.tangent.x + cross(z, x) * input.tangent.y +
               cross(x, y) * input.tangent.z;
    float4 tangent = float4(t, input.tangent.w) * orientation;
    output.normal = all(isfinite(n)) ? n : float3(0.0f);
    output.tangent = all(isfinite(tangent)) ? tangent : float4(0.0f);
    output.params0 = input.params0;
    output.params1 = input.params1;
    output.depthPosition = depth;
#endif
#if !defined(OPTICS_GFX_TARGET_DXIL) && !defined(OPTICS_GFX_TARGET_METAL)
    // The public clip space is Y-up. Vulkan uses a positive-height viewport.
    output.position.y = -output.position.y;
#endif
    output.uv = pc.uvRect.z == 0.0f ? input.uv : pc.uvRect.xy + input.uv * pc.uvRect.zw;
    return output;
}
