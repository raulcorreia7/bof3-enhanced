import post_common;

[[vk::binding(1, 2)]]
Sampler2D texCoverage;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    if (params.w > 0.0)
    {
        int2 px = clamp(int2(vUv * params.zw), int2(0), int2(params.zw) - 1);
        // A sprite or text pixel owns its full console dot, including the ink at its boundary.
        if (texCoverage.Load(int3(int2(params.xy) + px, 0)).a < 253.5 / 255.0)
            return float4(texSrc.Load(int3(int2(clamp(b.pos, b.minTexel, b.maxTexel)), 0)).rgb, 1.0);
    }
    // Sample the centres of the four quadrants of this output pixel.
    float2 halfStep = 0.25 * (srcRect.zw / max(texSize.zw, float2(1.0, 1.0)));

    float3 c00 = SampleClamped(b, float2(-halfStep.x, -halfStep.y));
    float3 c10 = SampleClamped(b, float2( halfStep.x, -halfStep.y));
    float3 c01 = SampleClamped(b, float2(-halfStep.x,  halfStep.y));
    float3 c11 = SampleClamped(b, float2( halfStep.x,  halfStep.y));

    return float4(0.25 * (c00 + c10 + c01 + c11), 1.0);
}
