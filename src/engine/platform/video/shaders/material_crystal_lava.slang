module material_crystal_lava;

import color_space;

// Tier 3 specialized material helpers for hue-locked crystal emission (Dragon Genes)
// and restrained dual-layer molten lava convection. Zero hardcoded cyan/orange hue overrides.

public float3 evalHueLockedCrystalEmission(float3 pigment, float minPeak, float maxPeak,
                                           float chromaMin, float gain, float time, bool breathe,
                                           out bool matched)
{
    matched = false;
    float peak = max3(pigment);
    float chroma = peak - min(pigment.r, min(pigment.g, pigment.b));
    float w = smoothstep(minPeak, maxPeak, peak) *
              smoothstep(chromaMin, chromaMin + 0.18, chroma);
    if (w <= 0.01)
        return float3(0.0, 0.0, 0.0);

    matched = true;
    // Preserve original linear/sRGB pigment hue without cyan or blue recoloring.
    float3 hueLocked = pigment / max(peak, 1e-4);
    float pulse = 1.0;
    if (breathe && time > 0.0)
    {
        // Slow organic 0.30 Hz breathing (< 10% modulation, XAG 118 safe).
        pulse = 0.94 + 0.06 * sin(time * (0.30 / 60.0) * kTwoPi);
    }
    return hueLocked * min(gain * w * pulse, 0.72);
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
