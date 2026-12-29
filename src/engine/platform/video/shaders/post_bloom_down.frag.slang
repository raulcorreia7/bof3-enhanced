import post_common;
import light_coverage;
import color_space;

// Jimenez SIGGRAPH 2014 13-tap Karis-weighted downsample (params.x > 0.5)
// and Dual Kawase half-pixel 5-tap downsample for subsequent bloom mip levels.
float3 sampleThresholded(PostBounds b, float2 offset, float threshold)
{
    float3 c = max(SampleClamped(b, offset), float3(0.0, 0.0, 0.0));
    // Float HDR extracts light in the linear domain used by the display encoder.
    if (params.w > 0.5)
        c = pow(c, float3(2.2, 2.2, 2.2));
    if (threshold <= 0.0)
        return c;
    float peak = max3(c);
    float knee = threshold * 0.25;
    float soft = clamp(peak - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(peak - threshold, soft) / max(peak, 1e-5);
    // A bright costume can share a bilinear sample with a dark floor. Reject
    // that footprint before the pyramid spreads its tint across the room.
    if (params.z > 0.0 && contrib > 0.0)
    {
        float2 uv = clamp(b.pos + offset, b.minTexel, b.maxTexel) * b.invTexSize;
        float4 alpha = texSrc.GatherAlpha(uv);
        if (any(abs(min(alpha, 1.0 - alpha) - kActorSample) <= kAlphaTolerance))
            return 0.0;
    }
    return c * saturate(contrib);
}

void accumKarisGroup(float3 a, float3 b, float3 c, float3 d, float groupWeight, inout float3 colorSum,
                     inout float weightSum)
{
    float3 avg = (a + b + c + d) * 0.25;
    float w = karisWeight(avg) * groupWeight;
    colorSum += avg * w;
    weightSum += w;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    bool firstPass = params.x > 0.5;
    float threshold = firstPass ? (params.y > 0.0 ? params.y : 0.80) : 0.0;

    if (firstPass)
    {
        float3 a = sampleThresholded(b, float2(-2.0, -2.0), threshold);
        float3 c0 = sampleThresholded(b, float2(0.0, -2.0), threshold);
        float3 c1 = sampleThresholded(b, float2(2.0, -2.0), threshold);
        float3 d = sampleThresholded(b, float2(-2.0, 0.0), threshold);
        float3 e = sampleThresholded(b, float2(0.0, 0.0), threshold);
        float3 f = sampleThresholded(b, float2(2.0, 0.0), threshold);
        float3 g = sampleThresholded(b, float2(-2.0, 2.0), threshold);
        float3 h = sampleThresholded(b, float2(0.0, 2.0), threshold);
        float3 i = sampleThresholded(b, float2(2.0, 2.0), threshold);
        float3 j = sampleThresholded(b, float2(-1.0, -1.0), threshold);
        float3 k = sampleThresholded(b, float2(1.0, -1.0), threshold);
        float3 l = sampleThresholded(b, float2(-1.0, 1.0), threshold);
        float3 m = sampleThresholded(b, float2(1.0, 1.0), threshold);

        float3 colorSum = float3(0.0, 0.0, 0.0);
        float weightSum = 0.0;
        accumKarisGroup(j, k, l, m, 0.50, colorSum, weightSum);
        accumKarisGroup(a, c0, d, e, 0.125, colorSum, weightSum);
        accumKarisGroup(c0, c1, e, f, 0.125, colorSum, weightSum);
        accumKarisGroup(d, e, g, h, 0.125, colorSum, weightSum);
        accumKarisGroup(e, f, h, i, 0.125, colorSum, weightSum);
        return float4(colorSum / max(weightSum, 1e-5), 1.0);
    }

    float3 sum = SampleClamped(b, float2(0.0, 0.0)) * 4.0;
    sum += SampleClamped(b, float2(-1.0, -1.0));
    sum += SampleClamped(b, float2(1.0, -1.0));
    sum += SampleClamped(b, float2(-1.0, 1.0));
    sum += SampleClamped(b, float2(1.0, 1.0));
    return float4(sum * 0.125, 1.0);
}
