import post_common;
import color_space;
import material_crystal_lava;
import scene_surface;

// Compare displayed RGB against authored palette keys. Anti-aliased edges fade
// smoothly out of the selected range. No extra texture, pass or readback.
float colorMask(float3 c)
{
    float nearest = 3.0;
    for (int i = 0; i < 4 && params[i] >= 0.0; ++i)
    {
        float3 key = unpackUnorm4x8Bits(uint(params[i])).bgr;
        float3 delta = c - key;
        nearest = min(nearest, dot(delta, delta));
    }
    return 1.0 - smoothstep(0.0064, 0.0625, nearest);
}

// High-threshold (>= 0.80) energy-conserving quadratic soft-knee highlight extraction in linear space.
float3 softKneeExtract(float3 cSrgb)
{
    float luma = luma709(cSrgb);
    static const float threshold = 0.80;
    static const float knee = 0.16;
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(luma - threshold, soft) / max(luma, 1e-5);
    return sceneLinear(cSrgb) * clamp(contrib, 0.0, 1.0);
}

float3 highlight(PostBounds b, float2 offset, bool keyed)
{
    float3 c = SampleClamped(b, offset);
    if (texSize.z > 0.5)
        c = sceneRgb(c);
    float3 light = keyed ? (sceneLinear(c) * colorMask(c)) : softKneeExtract(c);
    if (max3(light) > 0.0 && ActorFootprint(b, offset))
        return 0.0;
    return light;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float4 paint = SamplePaint(b);
    if (!matchesSceneSample(paint.a, false))
        return paint;
    float3 source = paint.rgb;
    bool linearIn = texSize.z > 0.5;
    float3 baseSrgb = linearIn ? sceneRgb(source) : source;

    float radius = max(1.0, srcRect.w / 240.0);
    bool keyed = params.x >= 0.0;

    // Isotropic 8-tap Gaussian ring in linear light space (no diagonal starburst artifacts).
    static const float2 cardinal[4] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0)
    };
    static const float2 diagonal[4] = {
        float2(0.7071, 0.7071), float2(-0.7071, 0.7071),
        float2(0.7071, -0.7071), float2(-0.7071, -0.7071)
    };

    float3 haloLin = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 4; ++i)
    {
        haloLin += 0.16 * highlight(b, cardinal[i] * radius, keyed);
        haloLin += 0.09 * highlight(b, diagonal[i] * (radius * 2.1), keyed);
    }

    // Gentle, hue-preserving linear soft-knee bloom (tighter on pure black to prevent hazy halos).
    float3 rawGlow = haloLin * float3(0.055, 0.052, 0.048);
    float peak = max3(rawGlow);
    if (peak <= 1e-5)
    {
        return paint;
    }
    float3 baseLin = linearIn ? source : srgbToLinear(baseSrgb);
    float baseLuma = luma709(baseSrgb);
    float ceiling = lerp(0.0105, 0.055, baseLuma);
    float softPeak = (peak * ceiling) / (peak + ceiling);
    float3 glowLin = rawGlow * (softPeak / peak);
    if (linearIn)
    {
        float3 color = baseLin + max(1.0 - baseLin, 0.0) * glowLin;
        if (paint.a < 0.0)
            return float4(source, paint.a * facetGain(baseSrgb, sceneRgb(color)));
        return float4(color, 1.0);
    }
    // Clamp strictly >= baseSrgb so rounding in linear->sRGB never darkens any channel.
    float3 outSrgb = max(baseSrgb, linearToSrgb(baseLin + (1.0 - baseLin) * glowLin));
    return float4(outSrgb, 1.0);
}
