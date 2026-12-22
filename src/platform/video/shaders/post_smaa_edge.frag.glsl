#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

void main()
{
    PostBounds b = ComputePostBounds();

    const float threshold = 0.08;
    const float localContrastFactor = 2.0;

    float lC = luma709(SampleClamped(b, vec2(0.0)));
    float lL = luma709(SampleClamped(b, vec2(-1.0,  0.0)));
    float lT = luma709(SampleClamped(b, vec2( 0.0, -1.0)));

    float dL = abs(lC - lL);
    float dT = abs(lC - lT);
    vec2 edges = step(vec2(threshold), vec2(dL, dT));
    if (edges.x + edges.y == 0.0)
    {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float lR  = luma709(SampleClamped(b, vec2( 1.0,  0.0)));
    float lB  = luma709(SampleClamped(b, vec2( 0.0,  1.0)));
    float lLL = luma709(SampleClamped(b, vec2(-2.0,  0.0)));
    float lTT = luma709(SampleClamped(b, vec2( 0.0, -2.0)));

    float maxDelta = max(max(dL, dT), max(abs(lC - lR), abs(lC - lB)));
    maxDelta = max(maxDelta, max(abs(lL - lLL), abs(lT - lTT)));

    edges *= step(vec2(maxDelta), localContrastFactor * vec2(dL, dT));
    FragColor = vec4(edges, 0.0, 1.0);
}
