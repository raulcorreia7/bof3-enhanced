import post_common;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 3)]]
cbuffer PresentHdrUbo
{
    float4 hdrParams; // x=swapchain_mode (0=SDR,1=scRGB,2=PQ), y=tonemap (0..4), z=paper_nits, w=peak_nits
    uint facetAlpha;
};

// Emit SPIR-V 1.0 core OpFwidth on SPIR-V; use portable fwidth() on WGSL/Metal/DXIL.
float2 fwidthSpv10(float2 v)
{
    __target_switch
    {
    case spirv:
        return spirv_asm {
            result:$$float2 = OpFwidth $v;
        };
    default:
        return fwidth(v);
    }
}

float3 SampleSharpBilinear(PostBounds b)
{
    float2 p = b.pos - 0.5;
    float2 fl = floor(p);
    float2 fr = p - fl;
    float2 aa;
    if (params.w > 0.5)
    {
        // Integer nearest prescale followed by one bilinear residual. Pixel Art AA
        // instead integrates a continuous derivative-sized footprint at each seam.
        float2 prescale = max(floor(texSize.zw / max(srcRect.zw, 1.0)), 1.0);
        aa = saturate((fr - 0.5) * prescale + 0.5);
    }
    else
    {
        float2 fw = max(fwidthSpv10(b.pos), float2(1.0 / 64.0, 1.0 / 64.0));
        aa = clamp((fr - 0.5) / fw + 0.5, 0.0, 1.0);
    }
    return SampleClampedPos(b, fl + 0.5 + aa);
}

float3 SampleNearest(PostBounds b)
{
    return SampleClampedPos(b, floor(b.pos) + 0.5);
}

float3 SampleBilinear(PostBounds b)
{
    return SampleClamped(b, float2(0.0, 0.0));
}

float3 SamplePixelArtAA(PostBounds b)
{
    float2 dudv = max(fwidthSpv10(b.pos), float2(1.0 / 64.0, 1.0 / 64.0));
    float2 seam = floor(b.pos + 0.5);
    float2 adj = seam + clamp((b.pos - seam) / dudv, float2(-0.5, -0.5), float2(0.5, 0.5));
    return SampleClampedPos(b, adj);
}

float3 SamplePixelArtSmooth(PostBounds b)
{
    float3 c = SamplePixelArtAA(b);
    float2 scale = texSize.zw / max(srcRect.zw, 1.0);
    float magnification = min(scale.x, scale.y);
    bool details = params.w > 0.5;
    float2 sub = frac(b.pos);
    float2 edge = min(sub, 1.0 - sub);
    float distance = edge.x + edge.y;
    if (details && (magnification <= 1.0 || distance >= 0.7))
        return c;

    float2 center = details ? floor(b.pos) + 0.5 : b.pos;
    float2 stepPx = details ? float2(1.0, 1.0) : max(srcRect.zw / max(texSize.zw, 1.0), 0.5);
    float3 n = SampleClampedPos(b, center - float2(0.0, stepPx.y));
    float3 s = SampleClampedPos(b, center + float2(0.0, stepPx.y));
    float3 w = SampleClampedPos(b, center - float2(stepPx.x, 0.0));
    float3 e = SampleClampedPos(b, center + float2(stepPx.x, 0.0));
    const float3 channelWeight = float3(0.3333, 0.3333, 0.3333);
    float3 pair;
    float minD;
    float strength = 0.42;
    if (details)
    {
        // Only the facing corner may contribute. Require continuation on
        // both opposite axes to protect isolated dots and one-pixel ink.
        float3 x = sub.x < 0.5 ? w : e;
        float3 y = sub.y < 0.5 ? n : s;
        float3 backX = sub.x < 0.5 ? e : w;
        float3 backY = sub.y < 0.5 ? s : n;
        float support = max(dot(abs(backX - c), channelWeight), dot(abs(backY - c), channelWeight));
        strength *= (1.0 - smoothstep(0.05, 0.14, support)) * (1.0 - smoothstep(0.3, 0.7, distance)) *
                    smoothstep(1.0, 2.0, magnification);
        pair = x + y;
        minD = dot(abs(x - y), channelWeight);
    }
    else
    {
        float wn = dot(abs(w - n), channelWeight);
        float en = dot(abs(e - n), channelWeight);
        float ws = dot(abs(w - s), channelWeight);
        float es = dot(abs(e - s), channelWeight);
        minD = min(min(wn, en), min(ws, es));
        pair = wn == minD ? (w + n) : (en == minD ? (e + n) : (ws == minD ? (w + s) : (e + s)));
    }
    if (minD >= 0.14)
        return c;
    pair *= 0.5;
    float edgeC = dot(abs(c - pair), channelWeight);
    float blend = smoothstep(0.06, 0.22, edgeC) * (1.0 - smoothstep(0.05, 0.14, minD)) * strength;
    return lerp(c, pair, blend);
}

float4 CatmullRomWeights(float t)
{
    float t2 = t * t;
    float t3 = t2 * t;
    return float4(
        -0.5 * t3 + t2 - 0.5 * t,
        1.5 * t3 - 2.5 * t2 + 1.0,
        -1.5 * t3 + 2.0 * t2 + 0.5 * t,
        0.5 * t3 - 0.5 * t2);
}

// 9-tap bilinear Catmull-Rom: merges the two positive central weights along X and Y.
float3 SampleBicubic(PostBounds b)
{
    float2 p = b.pos - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    float4 wx = CatmullRomWeights(f.x);
    float4 wy = CatmullRomWeights(f.y);
    float wx12 = wx.y + wx.z;
    float wy12 = wy.y + wy.z;
    float3 wx3 = float3(wx.x, wx12, wx.w);
    float3 wy3 = float3(wy.x, wy12, wy.w);
    float3 sx = clamp(float3(base.x - 0.5, base.x + 0.5 + wx.z / wx12, base.x + 2.5),
                      b.minTexel.x, b.maxTexel.x) * b.invTexSize.x;
    float3 sy = clamp(float3(base.y - 0.5, base.y + 0.5 + wy.z / wy12, base.y + 2.5),
                      b.minTexel.y, b.maxTexel.y) * b.invTexSize.y;

    float3 sum = float3(0.0, 0.0, 0.0);
    for (int j = 0; j < 3; ++j)
    {
        float y = sy[j];
        float3 row = texSrc.SampleLevel(float2(sx.x, y), 0.0).rgb * wx3.x
                   + texSrc.SampleLevel(float2(sx.y, y), 0.0).rgb * wx3.y
                   + texSrc.SampleLevel(float2(sx.z, y), 0.0).rgb * wx3.z;
        sum += row * wy3[j];
    }
    return max(sum, float3(0.0, 0.0, 0.0));
}

float4 Lanczos2Weight(float4 x)
{
    float4 ax = abs(x);
    float4 h = (0.5 * kPi) * max(ax, float4(1e-4, 1e-4, 1e-4, 1e-4));
    float4 s = sin(h);
    float4 c = cos(h);
    float4 w = (s * s * c) / (h * h);
    w = select(ax < float4(1e-4, 1e-4, 1e-4, 1e-4), float4(1.0, 1.0, 1.0, 1.0), w);
    return select(ax >= float4(2.0, 2.0, 2.0, 2.0), float4(0.0, 0.0, 0.0, 0.0), w);
}

float3 SampleLanczos2(PostBounds b)
{
    float2 p = b.pos - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    float4 wx = Lanczos2Weight(float4(f.x + 1.0, f.x, 1.0 - f.x, 2.0 - f.x));
    float4 wy = Lanczos2Weight(float4(f.y + 1.0, f.y, 1.0 - f.y, 2.0 - f.y));
    wx /= max(dot(wx, float4(1.0, 1.0, 1.0, 1.0)), 1e-5);
    wy /= max(dot(wy, float4(1.0, 1.0, 1.0, 1.0)), 1e-5);

    float4 sx = clamp(base.x + float4(-0.5, 0.5, 1.5, 2.5), b.minTexel.x, b.maxTexel.x) * b.invTexSize.x;
    float4 sy = clamp(base.y + float4(-0.5, 0.5, 1.5, 2.5), b.minTexel.y, b.maxTexel.y) * b.invTexSize.y;

    float3 sum = float3(0.0, 0.0, 0.0);
    float3 lo = float3(1e9, 1e9, 1e9);
    float3 hi = float3(0.0, 0.0, 0.0);
    for (int j = 0; j < 4; ++j)
    {
        float y = sy[j];
        float3 c0 = texSrc.SampleLevel(float2(sx.x, y), 0.0).rgb;
        float3 c1 = texSrc.SampleLevel(float2(sx.y, y), 0.0).rgb;
        float3 c2 = texSrc.SampleLevel(float2(sx.z, y), 0.0).rgb;
        float3 c3 = texSrc.SampleLevel(float2(sx.w, y), 0.0).rgb;
        if (j == 1 || j == 2)
        {
            lo = min(lo, min(c1, c2));
            hi = max(hi, max(c1, c2));
        }
        sum += (c0 * wx.x + c1 * wx.y + c2 * wx.z + c3 * wx.w) * wy[j];
    }
    return clamp(sum, lo, hi);
}

float3 SampleCas(PostBounds b)
{
    float2 stepPx = max(srcRect.zw / max(texSize.zw, float2(1.0, 1.0)), float2(0.5, 0.5));
    float3 e = SampleClamped(b, float2(0.0, 0.0));
    float3 top = SampleClamped(b, float2(0.0, -stepPx.y));
    float3 left = SampleClamped(b, float2(-stepPx.x, 0.0));
    float3 right = SampleClamped(b, float2(stepPx.x, 0.0));
    float3 bottom = SampleClamped(b, float2(0.0, stepPx.y));

    float3 mn = min(min(min(left, e), min(right, top)), bottom);
    float3 mx = max(max(max(left, e), max(right, top)), bottom);
    float hdrPeak = max(1.0, max3(mx));
    float3 amp = sqrt(clamp(min(mn, hdrPeak - mx) / max(mx, float3(1e-4, 1e-4, 1e-4)), 0.0, 1.0));
    float peak = params.y > 0.0 ? lerp(-1.0 / 8.0, -1.0 / 5.0, clamp(params.y, 0.0, 1.0))
                                : (-1.0 / 5.5);
    float3 w = amp * peak;
    float3 num = (top + left + right + bottom) * w + e;
    float3 den = 1.0 + 4.0 * w;
    float3 sharpened = max(num / max(den, float3(1e-4, 1e-4, 1e-4)), float3(0.0, 0.0, 0.0));
    if (params.w < 0.5)
        return sharpened;
    // Bound overshoot at high-contrast ink lines and back off during minification.
    float2 scale = texSize.zw / max(srcRect.zw, 1.0);
    float3 allowance = min(0.035, (mx - mn) * 0.12);
    return lerp(e, clamp(sharpened, mn - allowance, mx + allowance),
                smoothstep(0.35, 1.0, min(scale.x, scale.y)));
}

float3 LinearToPq(float3 nitsNorm)
{
    float3 y = clamp(nitsNorm, 0.0, 1.0);
    float3 ym1 = pow(y, float3(0.1593017578125, 0.1593017578125, 0.1593017578125));
    float3 num = float3(0.8359375, 0.8359375, 0.8359375) + 18.8515625 * ym1;
    float3 den = float3(1.0, 1.0, 1.0) + 18.6875 * ym1;
    return pow(num / den, float3(78.84375, 78.84375, 78.84375));
}

float3 Rec709ToRec2020(float3 c)
{
    return float3(
        dot(c, float3(0.6274039, 0.3292830, 0.0433131)),
        dot(c, float3(0.0690973, 0.9195404, 0.0113623)),
        dot(c, float3(0.0163914, 0.0880133, 0.8955953)));
}

float3 ApplyTonemapAndEncode(float3 color)
{
    int swapMode = int(hdrParams.x + 0.5);
    int toneMode = int(hdrParams.y + 0.5);
    bool linearIn = params.w > 2.5;
    if (swapMode == 0 && toneMode == 0 && !linearIn)
        return clamp(color, 0.0, 1.0);
    float paperNits = clamp(hdrParams.z > 0.0 ? hdrParams.z : 200.0, 80.0, 500.0);
    float peakNits = clamp(hdrParams.w > 0.0 ? hdrParams.w : 1000.0, 200.0, 4000.0);
    float headroom = swapMode == 0 ? 1.0 : max(1.0, peakNits / paperNits);
    float3 lin = linearIn ? max(color, 0.0) : sceneLinear(color);
    lin = sceneTone(lin, toneMode, headroom, swapMode == 0);
    if (swapMode == 1)
        return lin * (paperNits / 80.0);
    if (swapMode == 2)
        return LinearToPq(max(Rec709ToRec2020(lin), float3(0.0, 0.0, 0.0)) * (paperNits / 10000.0));
    return linearToSrgb(lin);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    int filterMode = int(params.x + 0.5);

    float3 color;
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

    float3 display = params.w == 2.0 ? max(color, 0.0) : ApplyTonemapAndEncode(color);
    if (facetAlpha != 0u && isVioletPigment(display, true))
    {
        static const uint kFacetAttenuation = 2u;
        float alpha = texSrc.Load(int3(int2(b.pos), 0)).a;
        float weight = facetAlpha == kFacetAttenuation ? alpha - 1.0 : 1.0 - alpha;
        if (weight != 0.0)
            display = liftVioletFacet(display, weight);
    }
    return float4(display, 1.0);
}
