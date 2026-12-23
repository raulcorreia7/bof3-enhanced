#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

layout(set = 3, binding = 1) uniform PresentHdrUbo
{
    vec4 hdrParams; // x=swapchain_mode (0=SDR,1=scRGB,2=PQ), y=tonemap (0..3), z=paper_nits, w=peak_nits
};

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

vec3 SamplePixelArtSmooth(PostBounds b)
{
    vec2 stepPx = max(srcRect.zw / max(texSize.zw, vec2(1.0)), vec2(0.5));
    vec3 c = SamplePixelArtAA(b);
    vec3 n = SampleClamped(b, vec2(0.0, -stepPx.y));
    vec3 s = SampleClamped(b, vec2(0.0, stepPx.y));
    vec3 w = SampleClamped(b, vec2(-stepPx.x, 0.0));
    vec3 e = SampleClamped(b, vec2(stepPx.x, 0.0));
    float wn = dot(abs(w - n), vec3(0.3333));
    float en = dot(abs(e - n), vec3(0.3333));
    float ws = dot(abs(w - s), vec3(0.3333));
    float es = dot(abs(e - s), vec3(0.3333));
    float minD = min(min(wn, en), min(ws, es));
    if (minD >= 0.14)
        return c;
    vec3 pair = wn == minD ? (w + n) : (en == minD ? (e + n) : (ws == minD ? (w + s) : (e + s)));
    pair *= 0.5;
    float edgeC = dot(abs(c - pair), vec3(0.3333));
    float blend = smoothstep(0.06, 0.22, edgeC) * (1.0 - smoothstep(0.05, 0.14, minD)) * 0.42;
    return mix(c, pair, blend);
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
    return max(sum, vec3(0.0));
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
    const float peak = params.y > 0.0 ? mix(-1.0 / 8.0, -1.0 / 5.0, clamp(params.y, 0.0, 1.0))
                                      : (-1.0 / 5.5);
    vec3 w = amp * peak;
    vec3 num = (top + left + right + bottom) * w + e;
    vec3 den = 1.0 + 4.0 * w;
    return max(num / max(den, vec3(1e-4)), vec3(0.0));
}

vec3 LinearToPq(vec3 nitsNorm)
{
    vec3 y = clamp(nitsNorm, 0.0, 1.0);
    vec3 ym1 = pow(y, vec3(0.1593017578125));
    vec3 num = vec3(0.8359375) + 18.8515625 * ym1;
    vec3 den = vec3(1.0) + 18.6875 * ym1;
    return pow(num / den, vec3(78.84375));
}

vec3 Rec709ToRec2020(vec3 c)
{
    return vec3(
        dot(c, vec3(0.6274039, 0.3292830, 0.0433131)),
        dot(c, vec3(0.0690973, 0.9195404, 0.0113623)),
        dot(c, vec3(0.0163914, 0.0880133, 0.8955953)));
}

vec3 TonemapReinhard(vec3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float wp = h * 2.0;
    float wp2 = wp * wp;
    vec3 v = max(rgb, vec3(0.0));
    return min((v * (1.0 + v / wp2)) / (1.0 + v), vec3(h));
}

vec3 TonemapAces(vec3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    vec3 v = max(rgb, vec3(0.0)) / h;
    vec3 num = v * (2.51 * v + 0.03);
    vec3 den = v * (2.43 * v + 0.59) + 0.14;
    return clamp(num / max(den, vec3(1e-6)), 0.0, 1.0) * h;
}

vec3 AgxContrastApprox(vec3 x)
{
    vec3 v = clamp(x, 0.0, 1.0);
    vec3 x2 = v * v;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * v + 31.96 * x4 - 6.868 * x2 * v + 0.4298 * x2 +
           0.1191 * v - 0.00232;
}

vec3 TonemapAgx(vec3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    vec3 scaled = max(rgb, vec3(0.0)) / h;
    vec3 inset = vec3(
        dot(scaled, vec3(0.842479, 0.0784336, 0.0792237)),
        dot(scaled, vec3(0.0423282, 0.8784686, 0.0791661)),
        dot(scaled, vec3(0.0423756, 0.0784336, 0.8791430)));
    vec3 ev = clamp(log2(max(inset, vec3(1e-6))), -12.47393, 4.026069);
    vec3 curved = max(AgxContrastApprox((ev - (-12.47393)) / (4.026069 - (-12.47393))), vec3(0.0));
    vec3 outset = vec3(
        dot(curved, vec3(1.1968790, -0.0980208, -0.0990297)),
        dot(curved, vec3(-0.0528968, 1.1519031, -0.0989611)),
        dot(curved, vec3(-0.0529716, -0.0980434, 1.1510736)));
    return clamp(pow(max(outset, vec3(0.0)), vec3(2.2)), 0.0, 1.0) * h;
}

// Khronos PBR Neutral tonemapper (preserves base albedo hues and rolls highlights cleanly).
vec3 TonemapKhronosPbrNeutral(vec3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    vec3 color = max(rgb, vec3(0.0)) / h;
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? (x - 6.25 * x * x) : 0.04;
    color -= offset;
    float peak = max3(color);
    if (peak < startCompression)
        return clamp(color, 0.0, 1.0) * h;
    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / max(peak, 1e-6);
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return clamp(mix(color, vec3(newPeak), g), 0.0, 1.0) * h;
}

vec3 ApplyTonemapAndEncode(vec3 color)
{
    int swapMode = int(hdrParams.x + 0.5);
    int toneMode = int(hdrParams.y + 0.5);
    if (swapMode == 0 && toneMode == 0)
        return clamp(color, 0.0, 1.0);
    float paperNits = clamp(hdrParams.z > 0.0 ? hdrParams.z : 200.0, 80.0, 500.0);
    float peakNits = clamp(hdrParams.w > 0.0 ? hdrParams.w : 1000.0, 200.0, 4000.0);
    float headroom = swapMode == 0 ? 1.0 : max(1.0, peakNits / paperNits);
    vec3 lin = pow(max(color, vec3(0.0)), vec3(2.2));
    if (toneMode == 1)
    {
        lin = TonemapReinhard(lin, headroom);
        if (swapMode == 0)
            lin /= max(TonemapReinhard(vec3(1.0), 1.0), vec3(1e-4));
    }
    else if (toneMode == 2)
    {
        lin = TonemapAces(lin, headroom);
        if (swapMode == 0)
            lin /= max(TonemapAces(vec3(1.0), 1.0), vec3(1e-4));
    }
    else if (toneMode == 3)
    {
        lin = TonemapAgx(lin, headroom);
        if (swapMode == 0)
            lin /= max(TonemapAgx(vec3(1.0), 1.0), vec3(1e-4));
    }
    else if (toneMode == 4)
    {
        lin = TonemapKhronosPbrNeutral(lin, headroom);
        if (swapMode == 0)
            lin /= max(TonemapKhronosPbrNeutral(vec3(1.0), 1.0), vec3(1e-4));
    }
    else
    {
        lin = clamp(lin, 0.0, headroom);
    }
    if (swapMode == 1)
        return lin * (paperNits / 80.0);
    if (swapMode == 2)
        return LinearToPq(max(Rec709ToRec2020(lin), vec3(0.0)) * (paperNits / 10000.0));
    return pow(clamp(lin, 0.0, 1.0), vec3(1.0 / 2.2));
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
    else if (filterMode == 8)
        color = SamplePixelArtSmooth(b);
    else
        color = SampleSharpBilinear(b);

    FragColor = vec4(ApplyTonemapAndEncode(color), 1.0);
}
