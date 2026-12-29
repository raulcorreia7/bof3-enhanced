import post_common;
import color_space;
import light_coverage;
import shader_noise;

[[vk::binding(1, 2)]]
Sampler2D texDepth;

[[vk::binding(2, 2)]]
Sampler2D texMask;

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

// Depth and LightMask share the logical page and overscan coordinates.
// Only 255 (terrain) and 254 (terrain with authored emission) can defocus.
float terrainDepth(float2 uv, int2 depthMax, int2 maskMax)
{
    float2 local = clamp(uv * depthRect.zw, 0.0, depthRect.zw - 1.0);
    int2 p = clamp(int2(depthRect.xy + local), int2(0, 0), depthMax);
    float z = texDepth.Load(int3(p, 0)).r;
    if (z <= 0.0 || texMask.Load(int3(min(p, maskMax), 0)).a < 253.5 / 255.0)
        return 0.0;
    return z;
}

float probeAutoFocusDepth(float2 at, int2 depthMax, int2 maskMax)
{
    // The median ground depth rejects isolated posts crossing the leader's feet.
    float2 stepX = float2(8.0 / max(depthRect.z, 1.0), 0.0);
    float c = terrainDepth(at, depthMax, maskMax);
    float l = terrainDepth(at - stepX, depthMax, maskMax);
    float r = terrainDepth(at + stepX, depthMax, maskMax);
    return groundDepth(l, c, r);
}

float computeCoc(float z, float focusDepth, float band)
{
    return smoothstep(band, band * 2.0, abs(z - focusDepth) / focusDepth);
}

// params.xy = leader or target anchor, z = relative focus band, w = radius in source pixels.
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float4 paint = SamplePaint(b);
    float3 center = paint.rgb;
    int2 depthMax = texSize2D(texDepth) - 1;
    int2 maskMax = texSize2D(texMask) - 1;
    float zC = terrainDepth(vUv, depthMax, maskMax);
    if (zC <= 0.0 || !matchesSceneSample(paint.a, false))
        return paint;

    float focusDepth = probeAutoFocusDepth(params.xy, depthMax, maskMax);
    if (focusDepth <= 0.0)
        return paint;

    float band = max(params.z, 0.02);
    float coc = computeCoc(zC, focusDepth, band);
    float radius = coc * params.w;
    if (radius <= 0.5)
        return paint;

    float3 acc = center;
    float wSum = 1.0;
    float2 invSrcSpan = 1.0 / max(srcRect.zw, 1.0);
    float angleOff = interleavedGradientNoise(fragCoord.xy) * 6.2831853;
    float ca = cos(angleOff);
    float sa = sin(angleOff);
    float2x2 rot = float2x2(ca, -sa, sa, ca);
    for (int i = 0; i < 12; ++i)
    {
        // Test the same texel we read. A bilinear footprint can pull in an adjacent eye or glyph.
        float2 off = mul(rot, kVogelDisk[i]) * radius;
        int2 tap = int2(clamp(b.pos + off, b.minTexel, b.maxTexel));
        float2 tapUv = (float2(tap) + 0.5 - srcRect.xy) * invSrcSpan;
        float zS = terrainDepth(tapUv, depthMax, maskMax);
        if (zS <= 0.0 || abs(zS - zC) > zC * 0.06)
            continue;
        float coverage = saturate(computeCoc(zS, focusDepth, band) / coc);
        float3 s = texSrc.Load(int3(tap, 0)).rgb;
        float w = coverage * (0.85 + 0.25 * luma709(s));
        acc += s * w;
        wSum += w;
    }
    return float4(lerp(center, acc / wSum, smoothstep(0.5, 1.0, radius)), paint.a);
}
