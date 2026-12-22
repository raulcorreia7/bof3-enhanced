#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

// Jimenez SIGGRAPH 2014 13-tap Karis-weighted downsample (params.x > 0.5)
// and Dual Kawase half-pixel 5-tap downsample for subsequent bloom mip levels.
vec3 sampleThresholded(PostBounds b, vec2 offset, float threshold)
{
    vec3 c = max(SampleClamped(b, offset), vec3(0.0));
    if (threshold <= 0.0)
        return c;
    float peak = max3(c);
    float knee = threshold * 0.25;
    float soft = clamp(peak - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(peak - threshold, soft) / max(peak, 1e-5);
    return c * saturate(contrib);
}

vec3 karisGroup(vec3 a, vec3 b, vec3 c, vec3 d)
{
    vec3 avg = (a + b + c + d) * 0.25;
    return avg * karisWeight(avg);
}

void main()
{
    PostBounds b = ComputePostBounds();
    bool firstPass = params.x > 0.5;
    float threshold = firstPass ? (params.y > 0.0 ? params.y : 0.80) : 0.0;

    if (firstPass)
    {
        vec3 a = sampleThresholded(b, vec2(-2.0, -2.0), threshold);
        vec3 c0 = sampleThresholded(b, vec2(0.0, -2.0), threshold);
        vec3 c1 = sampleThresholded(b, vec2(2.0, -2.0), threshold);
        vec3 d = sampleThresholded(b, vec2(-2.0, 0.0), threshold);
        vec3 e = sampleThresholded(b, vec2(0.0, 0.0), threshold);
        vec3 f = sampleThresholded(b, vec2(2.0, 0.0), threshold);
        vec3 g = sampleThresholded(b, vec2(-2.0, 2.0), threshold);
        vec3 h = sampleThresholded(b, vec2(0.0, 2.0), threshold);
        vec3 i = sampleThresholded(b, vec2(2.0, 2.0), threshold);
        vec3 j = sampleThresholded(b, vec2(-1.0, -1.0), threshold);
        vec3 k = sampleThresholded(b, vec2(1.0, -1.0), threshold);
        vec3 l = sampleThresholded(b, vec2(-1.0, 1.0), threshold);
        vec3 m = sampleThresholded(b, vec2(1.0, 1.0), threshold);

        vec3 g0 = karisGroup(j, k, l, m) * 0.50;
        vec3 g1 = karisGroup(a, c0, d, e) * 0.125;
        vec3 g2 = karisGroup(c0, c1, e, f) * 0.125;
        vec3 g3 = karisGroup(d, e, g, h) * 0.125;
        vec3 g4 = karisGroup(e, f, h, i) * 0.125;
        vec3 wSum = vec3(karisWeight((j + k + l + m) * 0.25) * 0.50 +
                         karisWeight((a + c0 + d + e) * 0.25) * 0.125 +
                         karisWeight((c0 + c1 + e + f) * 0.25) * 0.125 +
                         karisWeight((d + e + g + h) * 0.25) * 0.125 +
                         karisWeight((e + f + h + i) * 0.25) * 0.125);
        FragColor = vec4((g0 + g1 + g2 + g3 + g4) / max(wSum, vec3(1e-5)), 1.0);
        return;
    }

    vec3 sum = SampleClamped(b, vec2(0.0)) * 4.0;
    sum += SampleClamped(b, vec2(-1.0, -1.0));
    sum += SampleClamped(b, vec2(1.0, -1.0));
    sum += SampleClamped(b, vec2(-1.0, 1.0));
    sum += SampleClamped(b, vec2(1.0, 1.0));
    FragColor = vec4(sum * 0.125, 1.0);
}
