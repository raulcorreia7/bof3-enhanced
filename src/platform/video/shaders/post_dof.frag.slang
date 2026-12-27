import post_common;
import color_space;
import shader_noise;

[[vk::binding(1, 2)]]
Sampler2D texDepth;

[[vk::binding(1, 3)]]
cbuffer DepthRectUbo
{
    float4 depthRect;
};

static const float2 kVogelDisk[12] = {
    float2(0.0739695, 0.1902503), float2(-0.3170606, -0.1564371),
    float2(0.4382440, -0.1275754), float2(-0.2803885, 0.4615722),
    float2(-0.1191017, -0.6006786), float2(0.5456671, 0.4007253),
    float2(-0.7316759, 0.0794794), float2(0.5218624, -0.5938515),
    float2(0.0173908, 0.8414457), float2(-0.6144503, -0.6435196),
    float2(0.9333236, 0.0625071), float2(-0.7644180, 0.6115542)
};

float sampleDepth(float2 normUv, int2 depthMax)
{
    float2 px = depthRect.xy + clamp(normUv * depthRect.zw, float2(0.0, 0.0), depthRect.zw - 1.0);
    int2 c = clamp(int2(px), int2(0, 0), depthMax);
    return texDepth.Load(int3(c, 0)).r;
}

float probeAutoFocusDepth(float2 at, int2 depthMax)
{
    // The median ground depth rejects isolated posts crossing the leader's feet.
    float2 stepX = float2(8.0 / max(depthRect.z, 1.0), 0.0);
    float c = sampleDepth(at, depthMax);
    float l = sampleDepth(at - stepX, depthMax);
    float r = sampleDepth(at + stepX, depthMax);
    return groundDepth(l, c, r);
}

float computeCoc(float z, float focusDepth, float band, float uvY)
{
    if (focusDepth > 0.0)
        return smoothstep(band * 0.5, band * 2.0, abs(z - focusDepth) / max(focusDepth, 1e-3));
    float tiltDist = abs(uvY - 0.52);
    return smoothstep(band * 0.5, band * 2.2, tiltDist);
}

// params.xy = leader or target anchor, z = relative focus band, w = radius in source pixels.
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float3 center = SampleClamped(b, float2(0.0, 0.0));
    int2 depthMax = max(texSize2D(texDepth) - int2(1, 1), int2(0, 0));
    float2 invSrcSpan = 1.0 / max(srcRect.zw, float2(1.0, 1.0));
    float2 normUv = (b.pos - srcRect.xy) * invSrcSpan;
    float zC = sampleDepth(normUv, depthMax);
    if (zC <= 0.0)
    {
        return float4(center, 1.0);
    }

    float focusDepth = probeAutoFocusDepth(params.xy, depthMax);
    if (focusDepth <= 0.0)
        focusDepth = sampleDepth(float2(0.50, 0.54), depthMax);
    float band = max(params.z, 0.02);
    float coc = computeCoc(zC, focusDepth, band, normUv.y);
    float radius = coc * params.w;
    if (radius <= 0.1)
    {
        return float4(center, 1.0);
    }

    float3 acc = center;
    float wSum = 1.0;
    float angleOff = interleavedGradientNoise(fragCoord.xy) * 6.2831853;
    float ca = cos(angleOff);
    float sa = sin(angleOff);
    float2x2 rot = float2x2(ca, -sa, sa, ca);
    for (int i = 0; i < 12; ++i)
    {
        float2 off = mul(rot, kVogelDisk[i]) * radius;
        float2 samplePos = clamp(b.pos + off, b.minTexel, b.maxTexel);
        float2 sampleNormUv = (samplePos - srcRect.xy) * invSrcSpan;
        float zS = sampleDepth(sampleNormUv, depthMax);
        if (zS <= 0.0 || abs(zS - zC) > zC * 0.06)
            continue;
        float3 s = SampleClampedPos(b, samplePos);
        float w = 0.85 + 0.25 * luma709(s);
        acc += s * w;
        wSum += w;
    }
    return float4(acc / wSum, 1.0);
}
