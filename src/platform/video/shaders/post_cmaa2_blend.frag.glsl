#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

layout(set = 2, binding = 1) uniform sampler2D texEdges;

// Intel CMAA2-inspired Z/L/U-shape aware anti-aliasing blend pass.
void main()
{
    PostBounds b = ComputePostBounds();
    vec3 c = SampleClamped(b, vec2(0.0));
    vec2 edgeSize = max(vec2(textureSize(texEdges, 0)), vec2(1.0));
    vec2 invEdge = 1.0 / edgeSize;
    vec2 uvMin = 0.5 * invEdge;
    vec2 uvMax = 1.0 - uvMin;

    vec3 eC = textureLod(texEdges, clamp(vUv, uvMin, uvMax), 0.0).rgb;
    vec3 eL = textureLod(texEdges, clamp(vUv + vec2(-invEdge.x, 0.0), uvMin, uvMax), 0.0).rgb;
    vec3 eT = textureLod(texEdges, clamp(vUv + vec2(0.0, -invEdge.y), uvMin, uvMax), 0.0).rgb;

    float hEdge = eC.x + eL.x;
    float vEdge = eC.y + eT.y;
    if (hEdge + vEdge <= 0.01)
    {
        FragColor = vec4(c, 1.0);
        return;
    }

    vec3 eR = textureLod(texEdges, clamp(vUv + vec2(invEdge.x, 0.0), uvMin, uvMax), 0.0).rgb;
    vec3 eB = textureLod(texEdges, clamp(vUv + vec2(0.0, invEdge.y), uvMin, uvMax), 0.0).rgb;

    // Identify Z/L-shape corners where perpendicular edges meet for extra diagonal smoothing.
    float zShape = (eR.y + eB.x + eT.x + eL.y) > 1.5 ? 0.35 : 0.22;
    vec3 blend = c;
    if (hEdge > vEdge)
    {
        vec3 sL = SampleClamped(b, vec2(-1.0, 0.0));
        vec3 sR = SampleClamped(b, vec2(1.0, 0.0));
        float w = clamp(hEdge * zShape, 0.0, 0.45);
        blend = mix(c, (sL + sR) * 0.5, w);
    }
    else
    {
        vec3 sT = SampleClamped(b, vec2(0.0, -1.0));
        vec3 sB = SampleClamped(b, vec2(0.0, 1.0));
        float w = clamp(vEdge * zShape, 0.0, 0.45);
        blend = mix(c, (sT + sB) * 0.5, w);
    }
    FragColor = vec4(blend, 1.0);
}
