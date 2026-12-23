#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

void main()
{
    PostBounds b = ComputePostBounds();
    vec3 color = SampleClamped(b, vec2(0.0));

    float dispH = max(params.y, 1.0);
    float scanPhase = fract(vUv.y * dispH) - 0.5;
    float luma = luma601(color);
    float beamWidth = mix(0.24, 0.42, luma);
    float scanWeight = exp2(-(scanPhase * scanPhase) * (kLog2E / (beamWidth * beamWidth)));
    float scanFactor = mix(0.76, 1.18, scanWeight);

    int triad = int(gl_FragCoord.x) % 3;
    vec3 grille = mix(vec3(0.96), vec3(1.08), vec3(equal(ivec3(triad), ivec3(0, 1, 2))));

    vec2 centered = vUv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.08, 0.85, 1.0);
    FragColor = vec4(clamp(color * scanFactor * grille * vignette, 0.0, 1.0), 1.0);
}
