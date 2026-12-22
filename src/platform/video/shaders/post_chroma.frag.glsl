#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

vec3 RgbToYCbCr(vec3 c)
{
    float y = luma601(c);
    return vec3(y, (c.b - y) * 0.564334, (c.r - y) * 0.713267);
}

vec3 YCbCrToRgb(vec3 ycc)
{
    return clamp(vec3(
        ycc.x + 1.402 * ycc.z,
        ycc.x - 0.344136 * ycc.y - 0.714136 * ycc.z,
        ycc.x + 1.772 * ycc.y), 0.0, 1.0);
}

vec3 SampleYcc(PostBounds b, vec2 offset)
{
    return RgbToYCbCr(SampleClamped(b, offset));
}

void main()
{
    PostBounds b = ComputePostBounds();

    vec3 cM = SampleYcc(b, vec2(0.0));
    vec2 chromaSum = cM.yz * 4.0;
    float weightSum = 4.0;

    const vec2 offsets[8] = vec2[8](
        vec2(-1.0,  0.0), vec2( 1.0,  0.0),
        vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2(-2.0,  0.0), vec2( 2.0,  0.0),
        vec2(-1.0, -1.0), vec2( 1.0,  1.0));
    const float baseWeights[8] = float[8](2.5, 2.5, 1.5, 1.5, 1.0, 1.0, 0.75, 0.75);

    for (int i = 0; i < 8; ++i)
    {
        vec3 s = SampleYcc(b, offsets[i]);
        float dl = abs(s.x - cM.x);
        float dc = length(s.yz - cM.yz);
        float w = baseWeights[i] * exp2(-(dl * 10.0 + dc * 6.0) * kLog2E);
        chromaSum += s.yz * w;
        weightSum += w;
    }

    FragColor = vec4(YCbCrToRgb(vec3(cM.x, chromaSum / weightSum)), 1.0);
}
