#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float vKind;
layout(location = 3) flat in float vEmissive;

layout(location = 0) out vec4 FragColor;

#include "color_space.glsl"
#include "light_coverage.glsl"
#include "yoshikawa_stylize.glsl"
#include "particle_sdf.glsl"

void main()
{
    vec2 p = vUv * 2.0 - 1.0;
    float mask = evalParticleKindMask(int(vKind + 0.5), p);
    float a = mask * vColor.a;
    if (a < 0.004)
    {
        discard;
    }
    float boost = 1.0 + vEmissive * 0.45;
    FragColor = vec4(vColor.rgb * boost * a, a);
}
