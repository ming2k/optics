// The probe writes raw values into the offscreen UNORM target. Magenta
// indicates mismatched attributes, parameters or projection coordinates.
[[vk::binding(0, 0)]] Texture2D<float4> albedo;
[[vk::binding(1, 0)]] SamplerState nearestClamp;
#ifdef PROJECTION
[[vk::binding(0, 1)]] Texture2D<float> depthMap;
#endif

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : COLOR0;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL0;
    [[vk::location(3)]] float4 tangent : TANGENT0;
    [[vk::location(4)]] float4 params0 : TEXCOORD1;
    [[vk::location(5)]] float4 params1 : TEXCOORD2;
    [[vk::location(6)]] float4 depthPosition : TEXCOORD3;
};

[shader("fragment")]
float4 shade(Input input) : SV_Target {
    float4 error = float4(1, 0, 1, 1);
    float4 texel = albedo.Sample(nearestClamp, input.uv);
    if (!all(isfinite(input.normal)) || !all(isfinite(input.tangent)))
        return error;
    if (input.params1.w > 0.0f &&
        (any(abs(input.normal - float3(0, 0, 2)) > 0.001f) ||
         any(abs(input.tangent - float4(-2, 0, 0, -1)) > 0.001f)))
        return error;
#ifdef PROJECTION
    float2 clip = input.position.xy / float2(32, -24) + float2(-1, 1);
    float4 expected = float4(clip * 0.5f + float2(0.25f, 0.125f), 0.78125f, 1);
    if (any(abs(expected - input.depthPosition) > 0.001f))
        return error;
    float2 uv = input.depthPosition.xy * float2(0.5f, -0.5f) + 0.5f;
    float depth = depthMap.Load(int3(int2(uv * 64), 0));
    return float4(depth, input.params0.x * input.color.r, texel.b * input.params1.x, 1);
#else
    if (abs(input.depthPosition.w - 1.0f) > 0.001f)
        return error;
    return float4(input.params0.x, input.color.g * texel.g, input.params1.x, 1);
#endif
}
