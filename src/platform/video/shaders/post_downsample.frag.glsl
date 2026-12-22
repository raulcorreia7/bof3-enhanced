#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

void main()
{
    PostBounds b = ComputePostBounds();
    // Sample the centres of the four quadrants of this output pixel.
    vec2 halfStep = 0.25 * (srcRect.zw / max(texSize.zw, vec2(1.0)));

    vec3 c00 = SampleClamped(b, vec2(-halfStep.x, -halfStep.y));
    vec3 c10 = SampleClamped(b, vec2( halfStep.x, -halfStep.y));
    vec3 c01 = SampleClamped(b, vec2(-halfStep.x,  halfStep.y));
    vec3 c11 = SampleClamped(b, vec2( halfStep.x,  halfStep.y));

    FragColor = vec4(0.25 * (c00 + c10 + c01 + c11), 1.0);
}
