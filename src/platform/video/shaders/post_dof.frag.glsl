#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

layout(set = 2, binding = 1) uniform sampler2D texDepth;

const float kGoldenAngle = 2.399963229728653;

float sampleDepth(vec2 uv)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(uv * vec2(sz)), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

// HD-2D tilt-shift and Vogel-disk bokeh Depth of Field (strictly guarded for depth > 0.0).
// params.x = strength, params.y = focus depth (0 => tilt-shift vertical focus),
// params.z = focus band width, params.w = max bokeh radius in pixels.
void main()
{
    PostBounds b = ComputePostBounds();
    vec3 center = SampleClamped(b, vec2(0.0));
    float strength = clamp(params.x, 0.0, 1.0);
    if (strength <= 0.001)
    {
        FragColor = vec4(center, 1.0);
        return;
    }

    float zC = sampleDepth(vUv);
    if (zC <= 0.0)
    {
        FragColor = vec4(center, 1.0);
        return;
    }

    float band = max(params.z > 0.0 ? params.z : 0.18, 0.02);
    float coc = 0.0;
    if (params.y > 0.0)
    {
        coc = smoothstep(band * 0.5, band * 2.0, abs(zC - params.y) / max(params.y, 1e-3));
    }
    else
    {
        float tiltDist = abs(vUv.y - 0.52);
        coc = smoothstep(band * 0.5, band * 2.2, tiltDist);
    }

    float radius = coc * strength * (params.w > 0.0 ? params.w : 2.0);
    if (radius <= 0.1)
    {
        FragColor = vec4(center, 1.0);
        return;
    }

    vec3 acc = center;
    float wSum = 1.0;
    const int kTaps = 12;
    for (int i = 0; i < kTaps; ++i)
    {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / float(kTaps)) * radius;
        float theta = fi * kGoldenAngle;
        vec2 off = vec2(cos(theta), sin(theta)) * r;
        vec2 sampleUv = clamp(b.pos + off, b.minTexel, b.maxTexel) * b.invTexSize;
        float zS = sampleDepth(sampleUv);
        if (zS <= 0.0)
            continue;
        float foregroundGuard = zS + 0.03 < zC ? 0.15 : 1.0;
        vec3 s = SampleClamped(b, off);
        float w = foregroundGuard * (0.85 + 0.25 * luma709(s));
        acc += s * w;
        wSum += w;
    }
    FragColor = vec4(acc / wSum, 1.0);
}
