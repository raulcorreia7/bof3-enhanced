#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
layout(set = 2, binding = 1) uniform sampler2D texWeights;

vec4 SampleWeight(vec2 pos, vec2 minW, vec2 maxW, vec2 invSrcSize)
{
    return textureLod(texWeights, clamp(pos, minW, maxW) * invSrcSize, 0.0);
}

void main()
{
    PostBounds b = ComputePostBounds();
    vec2 invSrcSize = 1.0 / max(srcRect.zw, vec2(1.0));

    vec2 wPos = vUv * srcRect.zw;
    vec2 minW = vec2(0.5);
    vec2 maxW = max(srcRect.zw - 0.5, vec2(0.5));

    vec4 wCenter = SampleWeight(wPos, minW, maxW, invSrcSize);
    float wRight = SampleWeight(wPos + vec2(1.0, 0.0), minW, maxW, invSrcSize).b;
    float wBottom = SampleWeight(wPos + vec2(0.0, 1.0), minW, maxW, invSrcSize).r;

    vec4 a = vec4(wRight, wBottom, wCenter.g, wCenter.a);
    if (dot(a, vec4(1.0)) < 1e-4)
    {
        FragColor = vec4(SampleClamped(b, vec2(0.0)), 1.0);
        return;
    }

    bool horiz = max(a.x, a.z) > max(a.y, a.w);
    vec2 blendingWeight = horiz ? vec2(a.x, a.z) : vec2(a.y, a.w);
    blendingWeight /= max(blendingWeight.x + blendingWeight.y, 1e-4);

    vec2 offset1 = horiz ? vec2( a.x, 0.0) : vec2(0.0,  a.y);
    vec2 offset2 = horiz ? vec2(-a.z, 0.0) : vec2(0.0, -a.w);

    vec3 c1 = SampleClamped(b, offset1);
    vec3 c2 = SampleClamped(b, offset2);
    FragColor = vec4(clamp(blendingWeight.x * c1 + blendingWeight.y * c2, 0.0, 1.0), 1.0);
}
