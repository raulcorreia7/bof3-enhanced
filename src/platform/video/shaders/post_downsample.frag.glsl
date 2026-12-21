#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 center = srcRect.xy + vUv * srcRect.zw;
    // Sample the centres of the four quadrants of this output pixel.
    vec2 halfStep = 0.25 * (srcRect.zw / max(texSize.zw, vec2(1.0)));

    vec3 c00 = SampleClamped(center + vec2(-halfStep.x, -halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c10 = SampleClamped(center + vec2( halfStep.x, -halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c01 = SampleClamped(center + vec2(-halfStep.x,  halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c11 = SampleClamped(center + vec2( halfStep.x,  halfStep.y), minTexel, maxTexel, invTexSize);

    FragColor = vec4(0.25 * (c00 + c10 + c01 + c11), 1.0);
}
