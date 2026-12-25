#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"
#include "shader_noise.glsl"

layout(set = 2, binding = 1) uniform sampler2D texDepth;
layout(set = 3, binding = 1) uniform DepthRectUbo
{
    vec4 depthRect;
};

const float kGoldenAngle = 2.399963229728653;

float sampleDepth(vec2 normUv)
{
    ivec2 sz = textureSize(texDepth, 0);
    vec2 px = depthRect.xy + clamp(normUv, vec2(0.0), vec2(1.0)) * depthRect.zw;
    ivec2 c = clamp(ivec2(px), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

float probeAutoFocusDepth()
{
    const vec2 offsets[5] = vec2[5](
        vec2(0.0, 0.0), vec2(-0.05, 0.0), vec2(0.05, 0.0),
        vec2(0.0, -0.05), vec2(0.0, 0.05));
    float nearest = 0.0;
    for (int i = 0; i < 5; ++i)
    {
        float d = sampleDepth(vec2(0.50, 0.54) + offsets[i]);
        if (d > 0.0 && (nearest <= 0.0 || d < nearest))
            nearest = d;
    }
    return nearest;
}

float computeCoc(float z, float focusDepth, float band, float uvY)
{
    if (focusDepth > 0.0)
        return smoothstep(band * 0.5, band * 2.0, abs(z - focusDepth) / max(focusDepth, 1e-3));
    float tiltDist = abs(uvY - 0.52);
    return smoothstep(band * 0.5, band * 2.2, tiltDist);
}

// HD-2D auto-focus tilt-shift & IGN-jittered Vogel-disk bokeh DoF (guarded for depth > 0.0).
// params.x = strength, params.y = focus depth (0 => 5-tap center auto-focus / tilt-shift fallback),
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

    vec2 invSrcSpan = 1.0 / max(srcRect.zw, vec2(1.0));
    vec2 normUv = (b.pos - srcRect.xy) * invSrcSpan;
    float zC = sampleDepth(normUv);
    if (zC <= 0.0)
    {
        FragColor = vec4(center, 1.0);
        return;
    }

    float focusDepth = params.y > 0.0 ? params.y : probeAutoFocusDepth();
    float band = max(params.z > 0.0 ? params.z : 0.18, 0.02);
    float coc = computeCoc(zC, focusDepth, band, normUv.y);
    float radius = coc * strength * (params.w > 0.0 ? params.w : 2.0);
    if (radius <= 0.1)
    {
        FragColor = vec4(center, 1.0);
        return;
    }

    vec3 acc = center;
    float wSum = 1.0;
    float angleOff = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;
    const int kTaps = 12;
    for (int i = 0; i < kTaps; ++i)
    {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / float(kTaps)) * radius;
        float theta = fi * kGoldenAngle + angleOff;
        vec2 off = vec2(cos(theta), sin(theta)) * r;
        vec2 samplePos = clamp(b.pos + off, b.minTexel, b.maxTexel);
        vec2 sampleNormUv = (samplePos - srcRect.xy) * invSrcSpan;
        float zS = sampleDepth(sampleNormUv);
        if (zS <= 0.0)
            continue;
        float sampleCoc = computeCoc(zS, focusDepth, band, sampleNormUv.y);
        // Jimenez-style CoC-weighted bleed guard keeps sharp foreground actors crisp over blurred bg.
        float bgGuard = zS >= zC - 0.015 ? 1.0 : clamp(sampleCoc * 1.35, 0.08, 1.0);
        vec3 s = SampleClamped(b, off);
        float w = bgGuard * (0.85 + 0.25 * luma709(s));
        acc += s * w;
        wSum += w;
    }
    FragColor = vec4(acc / wSum, 1.0);
}
