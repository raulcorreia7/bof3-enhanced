import post_common;
import scene_surface;
import material_crystal_lava;
import color_space;

[[vk::binding(1, 2)]]
Sampler2D texBloom;

// Dual Kawase 4-tap bilinear half-texel tent upsample composited over base scene (params.x = bloom intensity).
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    // The full-resolution scene and its ownership marker must come from
    // one texel. Linear sampling can tint the next pixel at a sprite edge.
    float4 paint = params.z > 0.0
        ? texSrc.Load(int3(int2(clamp(b.pos, b.minTexel, b.maxTexel)), 0))
        : float4(SampleClamped(b, float2(0.0, 0.0)), 1.0);
    float3 base = paint.rgb;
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
        base = pow(max(base, zero), gamma);
    if (params.z > 0.0)
    {
        if (!matchesSceneSample(paint.a, false))
            return float4(base, paint.a);
        // SDR bloom follows the lighting shoulder. Limit only the added light
        // by the brightest channel's remaining range so the hue stays stable.
        static const float kSdrProtection = 2.0;
        if (params.z == kSdrProtection)
        {
            float room = saturate(1.0 - max3(base));
            static const float kMinRange = 1e-5;
            glow *= room / max(room + max3(glow), kMinRange);
        }
    }
    if (params.w > 1.5)
        return float4(base + glow, 1.0);
    float3 color = params.w > 0.5 ? pow(pow(max(base, zero), gamma) + glow, 1.0 / gamma)
                                  : max(base + glow, zero);
    if (paint.a < 0.0)
        return float4(base, paint.a * facetGain(sceneRgb(base), sceneRgb(color)));
    return float4(color, 1.0);
}
