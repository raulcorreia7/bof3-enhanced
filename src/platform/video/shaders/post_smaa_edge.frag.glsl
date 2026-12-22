#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

layout(set = 2, binding = 1) uniform sampler2D texDepth;

float sampleDepth(vec2 uv)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(uv * vec2(sz)), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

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
    vec2 depthEdges = vec2(0.0);

    // Depth-aware edge detection (guarded strictly for valid PGXP depth > 0.0).
    vec2 uvC = b.pos * b.invTexSize;
    float zC = sampleDepth(uvC);
    if (zC > 0.0)
    {
        float zL = sampleDepth(clamp(b.pos + vec2(-1.0, 0.0), b.minTexel, b.maxTexel) * b.invTexSize);
        float zT = sampleDepth(clamp(b.pos + vec2(0.0, -1.0), b.minTexel, b.maxTexel) * b.invTexSize);
        float zThresh = max(zC * 0.06, 1e-3);
        if (zL > 0.0 && abs(zC - zL) > zThresh)
            depthEdges.x = 1.0;
        if (zT > 0.0 && abs(zC - zT) > zThresh)
            depthEdges.y = 1.0;
    }

    if (edges.x + edges.y + depthEdges.x + depthEdges.y == 0.0)
    {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    if (edges.x + edges.y > 0.0)
    {
        float lR  = luma709(SampleClamped(b, vec2( 1.0,  0.0)));
        float lB  = luma709(SampleClamped(b, vec2( 0.0,  1.0)));
        float lLL = luma709(SampleClamped(b, vec2(-2.0,  0.0)));
        float lTT = luma709(SampleClamped(b, vec2( 0.0, -2.0)));

        float maxDelta = max(max(dL, dT), max(abs(lC - lR), abs(lC - lB)));
        maxDelta = max(maxDelta, max(abs(lL - lLL), abs(lT - lTT)));
        edges *= step(vec2(maxDelta), localContrastFactor * vec2(dL, dT));
    }
    FragColor = vec4(max(edges, depthEdges), 0.0, 1.0);
}
