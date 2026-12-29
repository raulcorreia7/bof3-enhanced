import post_common;
import color_space;

// Interleaved Gradient Noise (Jorge Jimenez, 2014) mapped to a triangular PDF [-1, 1].
float ignHash(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float ignDitherTriangular(float2 fragCoord)
{
    float u0 = ignHash(fragCoord);
    float u1 = ignHash(fragCoord + float2(17.0, 59.0));
    return (u0 + u1) - 1.0;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    float2 stepPx = float2(max(params.x, 1.0), max(params.x, 1.0));
    // Compare the original five-bit steps in game RGB, including on linear targets.
    bool linearIn = params.w > 0.5;
    float4 paint = SamplePaint(b);
    float3 center = paint.rgb;
    if (linearIn)
        center = sceneRgb(center);

    static const float threshold = 11.0 / 255.0;
    // 4-tap cardinal cross smooths 5-bit banding with nearly half the texture bandwidth of 3x3.
    static const float2 offsets[4] = {
        float2(-1.0,  0.0), float2( 1.0,  0.0), float2( 0.0, -1.0), float2( 0.0,  1.0)
    };

    float3 acc = center * 2.0;
    float wSum = 2.0;

    for (int i = 0; i < 4; ++i)
    {
        float3 s = SampleClamped(b, offsets[i] * stepPx);
        if (linearIn)
            s = sceneRgb(s);
        if (max3(abs(s - center)) <= threshold)
        {
            acc += s;
            wSum += 1.0;
        }
    }

    float3 outColor = acc / wSum;
    // Opt-in triangular-PDF IGN dithering guarded by params.y to avoid affecting classic output.
    if (params.y > 0.5)
    {
        float d = ignDitherTriangular(fragCoord.xy) / 255.0;
        outColor += float3(d, d, d);
    }

    return float4(linearIn ? sceneLinear(outColor) : max(outColor, 0.0), paint.a);
}
