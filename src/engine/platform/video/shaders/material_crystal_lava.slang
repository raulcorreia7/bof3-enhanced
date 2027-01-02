module material_crystal_lava;

import color_space;

// Tier 3 specialized material helpers for hue-locked crystal emission (Dragon Genes)
// and restrained dual-layer molten lava convection. Zero hardcoded cyan/orange hue overrides.

// The authored 244..330 degree sector remains strict for emission.
// Filtered samples can straddle the blue axis by four degrees.
public bool isVioletPigment(float3 pigment, bool filtered = false)
{
    float red = pigment.r - pigment.g;
    float blue = pigment.b - pigment.g;
    bool low = filtered ? red * 14.0 >= -blue : red * 15.0 >= blue;
    return blue > 0.0 && low && blue * 2.0 >= red;
}

// Deband and CMAA2 use the same painted RGB8 values on linear and UNORM targets.
public float3 paintedRgb(float3 rgb)
{
    // Expand UNORM8 without the one-ULP error of a rounded reciprocal.
    precise float3 code = round(saturate(rgb) * 255.0) / 256.0;
    precise float3 normal = code + code / 255.0;
    return normal;
}

// Decode before interpolating, as on the original RGB8 target.
public float3 sampleFacet(Sampler2D scene, float2 pos, float2 low, float2 high)
{
    float2 center = clamp(pos, low, high) - 0.5;
    int2 a = int2(center);
    int2 b = min(a + 1, int2(high));
    static const float kSubtexelSteps = 256.0;
    float2 w = round(frac(center) * kSubtexelSteps) / kSubtexelSteps;
    float3 tl = paintedRgb(sceneRgb(scene.Load(int3(a, 0)).rgb));
    float3 tr = paintedRgb(sceneRgb(scene.Load(int3(b.x, a.y, 0)).rgb));
    float3 bl = paintedRgb(sceneRgb(scene.Load(int3(a.x, b.y, 0)).rgb));
    float3 br = paintedRgb(sceneRgb(scene.Load(int3(b, 0)).rgb));
    return lerp(lerp(tl, tr, w.x), lerp(bl, br, w.x), w.y);
}

// Bounce light, reflections and haze change a facet's value without tinting its pigment.
public float facetGain(float3 pigment, float3 shaded)
{
    float luma = luma709(pigment);
    if (luma < 1e-5)
        return 1.0;
    return clamp(luma709(shaded) / luma, 1e-5, 1.0 / max3(pigment));
}

public float3 shadeCrystalFacet(float3 pigment, float3 shaded)
{
    return pigment * facetGain(pigment, shaded);
}

// Work on RGB8 after scaling. A common offset preserves both differences
// exactly when rounding the proportional gain would change the hue.
public float3 liftVioletFacet(float3 rgb, float weight)
{
    float3 code = round(rgb * 255.0);
    float peak = max3(code);
    float lift = min(round(weight * peak), 255.0 - peak);
    if (lift == 0.0 || !isVioletPigment(code, true) || peak > 255.0)
        return rgb;
    float3 lit = round(code * (1.0 + lift / peak));
    float2 before = code.rb - code.g;
    float2 after = lit.rb - lit.g;
    float error = abs(before.x * after.y - after.x * before.y);
    float span = max(before.x, before.y) * max(after.x, after.y);
    static const float kHueBudgetDegrees = 0.5;
    static const float kSectorDegrees = 60.0;
    // FP16 world filtering and direct UNORM sampling can differ by one RGB8
    // code before the lift. Reserve that angular error for low-chroma facets.
    static const float kTotalHueDegrees = 2.0;
    float samplingError = max(after.x, after.y);
    if (kSectorDegrees * error > kHueBudgetDegrees * span ||
        kSectorDegrees * (error + samplingError) > kTotalHueDegrees * span ||
        !isVioletPigment(lit, true))
        lit = code + max(-min(code.r, code.g), round(lift * 0.6));
    return lit / 255.0;
}

public float3 evalHueLockedCrystalEmission(float3 pigment, float minPeak, float maxPeak,
                                           float chromaMin, float gain, float time, bool breathe,
                                           float violetOnly, out bool matched)
{
    matched = false;
    float peak = max3(pigment);
    float chroma = peak - min(pigment.r, min(pigment.g, pigment.b));
    float w = smoothstep(minPeak, maxPeak, peak) *
              smoothstep(chromaMin, chromaMin + (violetOnly > 0.5 ? 0.09 : 0.18), chroma);
    if (violetOnly > 0.5)
    {
        if (!isVioletPigment(pigment))
            return float3(0.0);
        w *= smoothstep(0.015, 0.09, pigment.b - pigment.g);
    }
    if (w <= 0.01)
        return float3(0.0, 0.0, 0.0);

    matched = true;
    // Scale all channels together. Saturated facets still illuminate neighbouring receivers.
    float3 hueLocked = pigment / max(peak, 1e-4);
    float headroom = violetOnly > 0.5 ? lerp(1.0, 0.76, smoothstep(0.74, 1.0, peak)) : 1.0;
    float pulse = 1.0;
    if (breathe && time > 0.0)
    {
        // Slow organic 0.30 Hz breathing (< 10% modulation, XAG 118 safe).
        pulse = 0.94 + 0.06 * sin(time * (0.30 / 60.0) * kTwoPi);
    }
    return hueLocked * min(gain * w * pulse * headroom, violetOnly > 0.5 ? 0.56 : 0.72);
}

public float3 evalSubtleMoltenEmission(float3 pigment, float minPeak, float maxPeak,
                                       float chromaMin, float gain, float time, out bool matched)
{
    matched = false;
    float red = pigment.r - max(pigment.b, 0.55 * pigment.g);
    float fire = smoothstep(chromaMin, chromaMin + 0.22, red) *
                 smoothstep(minPeak, maxPeak, pigment.r);
    if (fire <= 0.01)
        return float3(0.0, 0.0, 0.0);

    matched = true;
    // Keep cooled basalt crust dark and retain the original crimson-to-amber ramp.
    float3 baseHue = pigment / max(pigment.r, 1e-4);
    float convect = time > 0.0 ? (0.93 + 0.07 * sin(time * (0.45 / 60.0) * kTwoPi)) : 1.0;
    return baseHue * min(gain * fire * convect, 0.78);
}
