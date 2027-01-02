import post_common;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 2)]]
Sampler2D texWeights;
[[vk::binding(2, 2)]]
Sampler2D texCoverage;

float4 SampleWeight(float2 pos, float2 minW, float2 maxW, float2 invSrcSize)
{
    return texWeights.SampleLevel(clamp(pos, minW, maxW) * invSrcSize, 0.0);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float2 wSize = max(float2(texSize2D(texWeights)), float2(1.0, 1.0));
    float2 invWSize = 1.0 / wSize;

    float2 wPos = vUv * wSize;
    float2 minW = float2(0.5, 0.5);
    float2 maxW = max(wSize - 0.5, float2(0.5, 0.5));

    float4 wCenter = SampleWeight(wPos, minW, maxW, invWSize);
    float wRight = SampleWeight(wPos + float2(1.0, 0.0), minW, maxW, invWSize).b;
    float wBottom = SampleWeight(wPos + float2(0.0, 1.0), minW, maxW, invWSize).r;

    float4 center = SamplePaint(b);
    float4 a = float4(wRight, wBottom, wCenter.a, wCenter.g);
    if (dot(a, float4(1.0, 1.0, 1.0, 1.0)) < 1e-4)
        return center;
    if (center.a >= 0.0 && !terrainFootprint(texCoverage, vUv))
        return center;

    bool horiz = max(a.x, a.z) > max(a.y, a.w);
    float2 blendingWeight = horiz ? float2(a.x, a.z) : float2(a.y, a.w);
    blendingWeight /= max(blendingWeight.x + blendingWeight.y, 1e-4);

    float2 offset1 = horiz ? float2( a.x, 0.0) : float2(0.0,  a.y);
    float2 offset2 = horiz ? float2(-a.z, 0.0) : float2(0.0, -a.w);

    if (center.a < 0.0)
    {
        float3 a1 = sampleFacet(texSrc, b.pos + offset1, b.minTexel, b.maxTexel);
        float3 a2 = sampleFacet(texSrc, b.pos + offset2, b.minTexel, b.maxTexel);
        float3 rgb = paintedRgb(blendingWeight.x * a1 + blendingWeight.y * a2);
        return float4(sceneLinear(rgb), center.a);
    }
    float3 c1 = SampleClamped(b, offset1);
    float3 c2 = SampleClamped(b, offset2);
    return float4(max(blendingWeight.x * c1 + blendingWeight.y * c2, float3(0.0, 0.0, 0.0)), 1.0);
}
