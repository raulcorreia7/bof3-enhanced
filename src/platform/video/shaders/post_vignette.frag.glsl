#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

void main()
{
    PostBounds b = ComputePostBounds();
    vec3 color = SampleClamped(b, vec2(0.0));
    float strength = clamp(params.x, 0.0, 1.5);
    if (strength <= 0.001)
    {
        FragColor = vec4(color, 1.0);
        return;
    }

    // Gentle filmic micro-contrast S-curve with restrained highlight warmth.
    vec3 lin = srgbToLinear(clamp(color, vec3(0.0), vec3(1.0)));
    float luma = luma709(lin);
    float sCurve = luma * luma * (3.0 - 2.0 * luma);
    float contrastMix = 0.055 * strength;
    vec3 graded = mix(lin, lin * (sCurve / max(luma, 1e-4)), contrastMix);
    float warmMask = smoothstep(0.45, 0.92, luma);
    graded *= mix(vec3(1.0), vec3(1.020, 1.004, 0.980), warmMask * 0.35 * strength);

    // Subtle optical radial vignette weighted softly toward corners (<= 0.18 max darkening).
    vec2 centered = (vUv - vec2(0.5)) * vec2(1.08, 1.04);
    float r2 = dot(centered, centered);
    float vig = 1.0 - smoothstep(0.28, 0.92, r2) * min(0.12 * strength, 0.18);
    graded = max(graded * vig, vec3(0.0));

    FragColor = vec4(clamp(linearToSrgb(graded), 0.0, 1.0), 1.0);
}
