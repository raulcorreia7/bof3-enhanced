#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

// Compare displayed RGB against authored palette keys. Anti-aliased edges fade
// smoothly out of the selected range. No extra texture, pass or readback.
float colorMask(vec3 c)
{
    float nearest = 3.0;
    for (int i = 0; i < 4 && params[i] >= 0.0; ++i)
    {
        vec3 key = unpackUnorm4x8(uint(params[i])).bgr;
        vec3 delta = c - key;
        nearest = min(nearest, dot(delta, delta));
    }
    return 1.0 - smoothstep(0.0064, 0.0625, nearest);
}

// High-threshold (>= 0.80) energy-conserving quadratic soft-knee highlight extraction in linear space.
vec3 softKneeExtract(vec3 cSrgb)
{
    float luma = luma709(cSrgb);
    const float threshold = 0.80;
    const float knee = 0.16;
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(luma - threshold, soft) / max(luma, 1e-5);
    return srgbToLinear(cSrgb) * clamp(contrib, 0.0, 1.0);
}

vec3 highlight(PostBounds b, vec2 offset, bool keyed)
{
    vec3 c = SampleClamped(b, offset);
    return keyed ? (srgbToLinear(c) * colorMask(c)) : softKneeExtract(c);
}

void main()
{
    PostBounds b = ComputePostBounds();
    vec3 baseSrgb = SampleClamped(b, vec2(0.0));

    float radius = max(1.0, srcRect.w / 240.0);
    bool keyed = params.x >= 0.0;

    // Isotropic 8-tap Gaussian ring in linear light space (no diagonal starburst artifacts).
    const vec2 cardinal[4] = vec2[4](vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
    const vec2 diagonal[4] = vec2[4](vec2(0.7071, 0.7071), vec2(-0.7071, 0.7071),
                                     vec2(0.7071, -0.7071), vec2(-0.7071, -0.7071));

    vec3 haloLin = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        haloLin += 0.16 * highlight(b, cardinal[i] * radius, keyed);
        haloLin += 0.09 * highlight(b, diagonal[i] * (radius * 2.1), keyed);
    }

    // Gentle, hue-preserving linear soft-knee bloom (tighter on pure black to prevent hazy halos).
    vec3 rawGlow = haloLin * vec3(0.055, 0.052, 0.048);
    float peak = max3(rawGlow);
    if (peak <= 1e-5)
    {
        FragColor = vec4(baseSrgb, 1.0);
        return;
    }
    vec3 baseLin = srgbToLinear(baseSrgb);
    float baseLuma = luma709(baseSrgb);
    float ceiling = mix(0.0105, 0.055, baseLuma);
    float softPeak = (peak * ceiling) / (peak + ceiling);
    vec3 glowLin = rawGlow * (softPeak / peak);
    // Clamp strictly >= baseSrgb so rounding in linear->sRGB never darkens any channel.
    vec3 outSrgb = max(baseSrgb, linearToSrgb(baseLin + (1.0 - baseLin) * glowLin));
    FragColor = vec4(outSrgb, 1.0);
}
