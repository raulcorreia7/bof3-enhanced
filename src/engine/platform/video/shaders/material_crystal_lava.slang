module material_crystal_lava;

import color_space;

// Tier 3 specialized material helpers for hue-locked crystal emission (Dragon Genes)
// and restrained dual-layer molten lava convection. Zero hardcoded cyan/orange hue overrides.

// The 244..330 degree HSV sector, without dividing by the chroma.
public bool isVioletPigment(float3 pigment)
{
    float red = pigment.r - pigment.g;
    float blue = pigment.b - pigment.g;
    return blue > 0.0 && red * 15.0 >= blue && blue * 2.0 >= red;
}

// Work on the actual RGB8 lattice. A shared integer offset preserves both
// channel differences exactly when a small gain cannot be rounded proportionally.
public float3 liftVioletFacet(float3 rgb, float weight)
{
    float3 code = round(rgb * 255.0);
    // A reduced-precision store may move a channel across a half-code boundary.
    // Leave those samples alone when the baseline cannot be rounded reliably.
    if (any(abs(rgb * 255.0 - code) + rgb * (255.0 / 1024.0) >= 0.5))
        return rgb;
    float peak = max3(code);
    float gain = min(0.15, 0.42 * weight);
    float lift = min(round(gain * peak), 255.0 - peak);
    if (lift <= 0.0 || !isVioletPigment(code) || any(code > 255.0))
        return rgb;
    float3 lit = round(code * (1.0 + lift / peak));
    float2 before = code.rb - code.g;
    float2 after = lit.rb - lit.g;
    float error = abs(before.x * after.y - after.x * before.y);
    float span = max(before.x, before.y) * max(after.x, after.y);
    if (60.0 * error > span || !isVioletPigment(lit))
        lit = code + round(lift * 0.6);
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
