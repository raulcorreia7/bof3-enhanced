import post_common;
import color_space;

[[vk::binding(1, 2)]]
Sampler2D texBloom;

// Dual Kawase 4-tap bilinear half-texel tent upsample composited over base scene (params.x = bloom intensity).
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float3 base = SampleClamped(b, float2(0.0, 0.0));
    float2 bloomSize = max(float2(texSize2D(texBloom)), float2(1.0, 1.0));
    float2 invBloom = 1.0 / bloomSize;
    float2 uvMin = 0.5 * invBloom;
    float2 uvMax = 1.0 - uvMin;
    float2 uv = vUv;
    float2 halfStep = (0.5 * (params.y > 0.0 ? params.y : 1.0)) * invBloom;

    float3 sum = texBloom.SampleLevel(clamp(uv + float2(-halfStep.x, -halfStep.y), uvMin, uvMax), 0.0).rgb;
    sum += texBloom.SampleLevel(clamp(uv + float2( halfStep.x, -halfStep.y), uvMin, uvMax), 0.0).rgb;
    sum += texBloom.SampleLevel(clamp(uv + float2(-halfStep.x,  halfStep.y), uvMin, uvMax), 0.0).rgb;
    sum += texBloom.SampleLevel(clamp(uv + float2( halfStep.x,  halfStep.y), uvMin, uvMax), 0.0).rgb;

    float strength = params.x > 0.0 ? params.x : 0.09;
    // w=0 keeps a shared domain, 1 bridges classic HDR, 2 decodes game RGB into FP16 light.
    float3 glow = (sum * 0.25) * strength;
    float3 zero = float3(0.0, 0.0, 0.0);
    float3 gamma = float3(2.2, 2.2, 2.2);
    if (params.w > 1.5)
        return float4(pow(max(base, zero), gamma) + glow, 1.0);
    float3 color = params.w > 0.5 ? pow(pow(max(base, zero), gamma) + glow, 1.0 / gamma)
                                  : max(base + glow, zero);
    return float4(color, 1.0);
}
