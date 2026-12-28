import post_common;
import color_space;

float3 RgbToYCbCr(float3 c)
{
    float y = luma601(c);
    return float3(y, (c.b - y) * 0.564334, (c.r - y) * 0.713267);
}

float3 YCbCrToRgb(float3 ycc)
{
    return clamp(float3(
        ycc.x + 1.402 * ycc.z,
        ycc.x - 0.344136 * ycc.y - 0.714136 * ycc.z,
        ycc.x + 1.772 * ycc.y), 0.0, 1.0);
}

float3 SampleYcc(PostBounds b, float2 offset)
{
    return RgbToYCbCr(SampleClamped(b, offset));
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    float3 cM = SampleYcc(b, float2(0.0, 0.0));
    float2 chromaSum = cM.yz * 4.0;
    float weightSum = 4.0;

    static const float2 offsets[8] = {
        float2(-1.0,  0.0), float2( 1.0,  0.0),
        float2( 0.0, -1.0), float2( 0.0,  1.0),
        float2(-2.0,  0.0), float2( 2.0,  0.0),
        float2(-1.0, -1.0), float2( 1.0,  1.0)
    };
    static const float baseWeights[8] = { 2.5, 2.5, 1.5, 1.5, 1.0, 1.0, 0.75, 0.75 };

    static const float kLumaScale = -10.0 * kLog2E;
    static const float kChromaScale = -6.0 * kLog2E;
    for (int i = 0; i < 8; ++i)
    {
        float3 s = SampleYcc(b, offsets[i]);
        float dl = abs(s.x - cM.x);
        float dc = length(s.yz - cM.yz);
        float w = baseWeights[i] * exp2(dl * kLumaScale + dc * kChromaScale);
        chromaSum += s.yz * w;
        weightSum += w;
    }

    return float4(YCbCrToRgb(float3(cM.x, chromaSum / weightSum)), 1.0);
}
