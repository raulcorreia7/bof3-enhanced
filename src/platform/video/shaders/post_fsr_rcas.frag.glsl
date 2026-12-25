#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

float RcasLuma(vec3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

void main()
{
    PostBounds b = ComputePostBounds();

    vec3 e  = SampleClamped(b, vec2( 0.0,  0.0));
    vec3 n  = SampleClamped(b, vec2( 0.0, -1.0));
    vec3 d  = SampleClamped(b, vec2(-1.0,  0.0));
    vec3 f  = SampleClamped(b, vec2( 1.0,  0.0));
    vec3 h  = SampleClamped(b, vec2( 0.0,  1.0));

    float ln = RcasLuma(n);
    float ld = RcasLuma(d);
    float le = RcasLuma(e);
    float lf = RcasLuma(f);
    float lh = RcasLuma(h);

    float nz = 0.25 * (ln + ld + lf + lh) - le;
    float lRange = max(max(max(ln, ld), max(le, lf)), lh) - min(min(min(ln, ld), min(le, lf)), lh);
    nz = -0.5 * clamp(abs(nz) / max(lRange, 1e-4), 0.0, 1.0) + 1.0;

    vec3 mn4 = min(min(n, d), min(f, h));
    vec3 mx4 = max(max(n, d), max(f, h));

    float peak = max(1.0, max3(max(mx4, e)));
    vec3 hitMin = min(mn4, e) / max(4.0 * mx4, vec3(1e-4));
    vec3 hitMax = (peak - max(mx4, e)) / min(4.0 * mn4 - 4.0 * peak, vec3(-1e-4));
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max3(lobeRGB), 0.0)) * (0.85 * nz);

    vec3 outCol = (lobe * (n + d + f + h) + e) / (4.0 * lobe + 1.0);
    FragColor = vec4(max(outCol, vec3(0.0)), 1.0);
}
