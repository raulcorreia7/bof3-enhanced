import post_common;
import scene_surface;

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
            return texSrc.Load(int3(int2(clamp(b.pos, b.minTexel, b.maxTexel)), 0));
    }
    // Sample the centres of the four quadrants of this output pixel.
    float2 halfStep = 0.25 * (srcRect.zw / max(texSize.zw, float2(1.0, 1.0)));

    float4 c00 = SamplePaint(b, float2(-halfStep.x, -halfStep.y));
    float4 c10 = SamplePaint(b, float2( halfStep.x, -halfStep.y));
    float4 c01 = SamplePaint(b, float2(-halfStep.x,  halfStep.y));
    float4 c11 = SamplePaint(b, float2( halfStep.x,  halfStep.y));

    // Never interpolate two ownership codes into an unrelated third one.
    float4 coverage = float4(c00.a, c10.a, c01.a, c11.a);
    float alpha = ContainsActor(coverage) ? kActorSample : 1.0;
    if (all(coverage < 0.0))
        alpha = dot(coverage, float4(0.25));
    return float4(0.25 * (c00.rgb + c10.rgb + c01.rgb + c11.rgb), alpha);
}
