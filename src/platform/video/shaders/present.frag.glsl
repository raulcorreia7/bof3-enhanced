#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

vec3 SampleSharpBilinear(PostBounds b)
{
    vec2 scale = max(texSize.zw / max(srcRect.zw, vec2(1.0)), vec2(1.0));
    vec2 p = b.pos - 0.5;
    vec2 fl = floor(p);
    vec2 fr = p - fl;
    vec2 aa = clamp((fr - 0.5) * scale + 0.5, 0.0, 1.0);
    return SampleClampedPos(b, fl + 0.5 + aa);
}

vec3 SampleNearest(PostBounds b)
{
    return SampleClampedPos(b, floor(b.pos) + 0.5);
}

vec3 SampleBilinear(PostBounds b)
{
    return SampleClamped(b, vec2(0.0));
}

vec3 SamplePixelArtAA(PostBounds b)
{
    vec2 dudv = max(fwidth(b.pos), vec2(1.0 / 64.0));
    vec2 seam = floor(b.pos + 0.5);
    vec2 adj = seam + clamp((b.pos - seam) / dudv, vec2(-0.5), vec2(0.5));
    return SampleClampedPos(b, adj);
}

vec4 CatmullRomWeights(float t)
{
    float t2 = t * t;
    float t3 = t2 * t;
    return vec4(
        -0.5 * t3 + t2 - 0.5 * t,
        1.5 * t3 - 2.5 * t2 + 1.0,
        -1.5 * t3 + 2.0 * t2 + 0.5 * t,
        0.5 * t3 - 0.5 * t2);
}

// 9-tap bilinear Catmull-Rom: merges the two positive central weights along X and Y.
vec3 SampleBicubic(PostBounds b)
{
    vec2 p = b.pos - 0.5;
    vec2 base = floor(p);
    vec2 frac = p - base;
    vec4 wx = CatmullRomWeights(frac.x);
    vec4 wy = CatmullRomWeights(frac.y);
    float wx12 = wx.y + wx.z;
    float wy12 = wy.y + wy.z;
    vec3 wx3 = vec3(wx.x, wx12, wx.w);
    vec3 wy3 = vec3(wy.x, wy12, wy.w);
    vec3 sx = clamp(vec3(base.x - 0.5, base.x + 0.5 + wx.z / wx12, base.x + 2.5),
                    b.minTexel.x, b.maxTexel.x) * b.invTexSize.x;
    vec3 sy = clamp(vec3(base.y - 0.5, base.y + 0.5 + wy.z / wy12, base.y + 2.5),
                    b.minTexel.y, b.maxTexel.y) * b.invTexSize.y;

    vec3 sum = vec3(0.0);
    for (int j = 0; j < 3; ++j)
    {
        float y = sy[j];
        vec3 row = textureLod(texSrc, vec2(sx.x, y), 0.0).rgb * wx3.x
                 + textureLod(texSrc, vec2(sx.y, y), 0.0).rgb * wx3.y
                 + textureLod(texSrc, vec2(sx.z, y), 0.0).rgb * wx3.z;
        sum += row * wy3[j];
    }
    return clamp(sum, 0.0, 1.0);
}

vec4 Lanczos2Weight(vec4 x)
{
    vec4 ax = abs(x);
    vec4 px = kPi * max(ax, vec4(1e-4));
    vec4 w = (sin(px) / px) * (sin(px * 0.5) / (px * 0.5));
    w = mix(w, vec4(1.0), lessThan(ax, vec4(1e-4)));
    return mix(w, vec4(0.0), greaterThanEqual(ax, vec4(2.0)));
}

vec3 SampleLanczos2(PostBounds b)
{
    vec2 p = b.pos - 0.5;
    vec2 base = floor(p);
    vec2 frac = p - base;
    vec4 wx = Lanczos2Weight(vec4(frac.x + 1.0, frac.x, 1.0 - frac.x, 2.0 - frac.x));
    vec4 wy = Lanczos2Weight(vec4(frac.y + 1.0, frac.y, 1.0 - frac.y, 2.0 - frac.y));
    wx /= max(dot(wx, vec4(1.0)), 1e-5);
    wy /= max(dot(wy, vec4(1.0)), 1e-5);

    vec4 sx = clamp(base.x + vec4(-0.5, 0.5, 1.5, 2.5), b.minTexel.x, b.maxTexel.x) * b.invTexSize.x;
    vec4 sy = clamp(base.y + vec4(-0.5, 0.5, 1.5, 2.5), b.minTexel.y, b.maxTexel.y) * b.invTexSize.y;

    vec3 sum = vec3(0.0);
    vec3 lo = vec3(1.0);
    vec3 hi = vec3(0.0);
    for (int j = 0; j < 4; ++j)
    {
        float y = sy[j];
        vec3 c0 = textureLod(texSrc, vec2(sx.x, y), 0.0).rgb;
        vec3 c1 = textureLod(texSrc, vec2(sx.y, y), 0.0).rgb;
        vec3 c2 = textureLod(texSrc, vec2(sx.z, y), 0.0).rgb;
        vec3 c3 = textureLod(texSrc, vec2(sx.w, y), 0.0).rgb;
        if (j == 1 || j == 2)
        {
            lo = min(lo, min(c1, c2));
            hi = max(hi, max(c1, c2));
        }
        sum += (c0 * wx.x + c1 * wx.y + c2 * wx.z + c3 * wx.w) * wy[j];
    }
    return clamp(sum, lo, hi);
}

vec3 SampleCas(PostBounds b)
{
    vec2 stepPx = max(srcRect.zw / max(texSize.zw, vec2(1.0)), vec2(0.5));
    vec3 e = SampleClamped(b, vec2(0.0));
    vec3 top = SampleClamped(b, vec2(0.0, -stepPx.y));
    vec3 left = SampleClamped(b, vec2(-stepPx.x, 0.0));
    vec3 right = SampleClamped(b, vec2(stepPx.x, 0.0));
    vec3 bottom = SampleClamped(b, vec2(0.0, stepPx.y));

    vec3 mn = min(min(min(left, e), min(right, top)), bottom);
    vec3 mx = max(max(max(left, e), max(right, top)), bottom);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
    const float peak = -1.0 / 5.5;
    vec3 w = amp * peak;
    vec3 num = (top + left + right + bottom) * w + e;
    vec3 den = 1.0 + 4.0 * w;
    return clamp(num / max(den, vec3(1e-4)), 0.0, 1.0);
}

void main()
{
    PostBounds b = ComputePostBounds();
    int filterMode = int(params.x + 0.5);

    vec3 color;
    if (filterMode == 1)
        color = SampleNearest(b);
    else if (filterMode == 2)
        color = SampleBilinear(b);
    else if (filterMode == 3)
        color = SampleBicubic(b);
    else if (filterMode == 4)
        color = SamplePixelArtAA(b);
    else if (filterMode == 5)
        color = SampleLanczos2(b);
    else if (filterMode == 6)
        color = SampleCas(b);
    else
        color = SampleSharpBilinear(b);

    FragColor = vec4(color, 1.0);
}
