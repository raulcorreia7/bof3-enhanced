import psx_texel;

#ifdef PSX_MSAA_DST
// SDL binds the read-only multisample image after both combined samplers.
[[vk::binding(1, 2)]] Sampler2D texUpscaled;
[[vk::binding(2, 2)]] Texture2DMS<float4> texDst;
#else
[[vk::binding(1, 2)]] Sampler2D texDst;
[[vk::binding(2, 2)]] Sampler2D texUpscaled;
#endif

static const int kDitherMatrix[4][4] = {
    { -4,  0, -3,  1 },
    {  2, -2,  3, -1 },
    { -3,  1, -4,  0 },
    {  3, -1,  2, -2 }
};

float4 fetchTexelAt(PsxVertOut v, int2 coord)
{
    return fetchResolvedTexel(v, int2(resolveTexelAt(v, coord)));
}

struct UpClampBounds
{
    int2 minUp;
    int2 maxUp;
    int2 pageMin;
    int2 pageMax;
    int2 maxTex;
};

UpClampBounds makeUpClampBounds(PsxVertOut v, int2 refUp, int scale)
{
    UpClampBounds b;
    b.minUp = v.uvBounds.xy * scale;
    b.maxUp = (v.uvBounds.zw + int2(1, 1)) * scale - int2(1, 1);
    int pageSpan = 256 * scale;
    b.pageMin = max(b.minUp, refUp & ~(pageSpan - 1));
    b.pageMax = min(b.maxUp, (refUp & ~(pageSpan - 1)) + int2(pageSpan - 1, pageSpan - 1));
    b.maxTex = fragUbo.texScaleRect.zw * scale - int2(1, 1);
    return b;
}

float4 fetchUpscaledClamped(PsxVertOut v, int2 clamped, int scale, int shift, int2 maxTex,
                            bool brightmap, out float3 emissive)
{
    int2 coarse = clamped >> shift;
    int2 sub = clamped & (scale - 1);
    int2 resolved = int2(((uint2(coarse) & 255u) & v.texWindow.xy) | v.texWindow.zw);
    int2 pos = clamp((resolved - fragUbo.texScaleRect.xy) * scale + sub, int2(0, 0), maxTex);
    float4 color = texUpscaled.Load(int3(pos, 0));
    emissive = float3(0.0, 0.0, 0.0);
    if ((fragUbo.fragCtrl.z & 65536u) != 0u)
    {
        if (brightmap)
            emissive = color.rgb * maskIntensity(color.a);
        color.a = color.a >= 0.5 ? 1.0 : 0.0;
    }
    else if (brightmap)
    {
        int2 original = fragUbo.texScaleRect.xy + (pos >> shift);
        uint word = rgb5551ToU16(fetchResolvedTexel(v, original));
        if (word != 0u && any(int4(int(word & 0x7fffu)) == fragUbo.brightmapKeys))
        {
            emissive = color.rgb;
        }
    }
    return color;
}

int2 clampUpTapToPage(PsxVertOut v, int2 tap, int2 refUp, int scale)
{
    int2 minUp = v.uvBounds.xy * scale;
    int2 maxUp = (v.uvBounds.zw + int2(1, 1)) * scale - int2(1, 1);
    int2 clamped = clamp(tap, minUp, maxUp);
    int pageSpan = 256 * scale;
    int2 pageOrigin = refUp & ~(pageSpan - 1);
    return clamp(clamped, pageOrigin, pageOrigin + int2(pageSpan - 1, pageSpan - 1));
}

float4 fetchUpscaledTexelAt(PsxVertOut v, int2 upCoord, int scale, int shift, bool brightmap,
                            out float3 emissive)
{
    int2 minUp = v.uvBounds.xy * scale;
    int2 maxUp = (v.uvBounds.zw + int2(1, 1)) * scale - int2(1, 1);
    int2 maxTex = fragUbo.texScaleRect.zw * scale - int2(1, 1);
    return fetchUpscaledClamped(v, clamp(upCoord, minUp, maxUp), scale, shift, maxTex, brightmap,
                                emissive);
}

float4 maskedBilinearWeights(float4 c00, float4 c10, float4 c01, float4 c11, float2 f,
                             bool filterStp, bool wantStp)
{
    float4 raw = float4((1.0 - f.x) * (1.0 - f.y),
                        f.x * (1.0 - f.y),
                        (1.0 - f.x) * f.y,
                        f.x * f.y);
    bool4 opaque = bool4(isTexelOpaque(c00), isTexelOpaque(c10),
                         isTexelOpaque(c01), isTexelOpaque(c11));
    if (filterStp)
    {
        bool4 stpMatch = bool4((c00.a >= 0.5) == wantStp, (c10.a >= 0.5) == wantStp,
                               (c01.a >= 0.5) == wantStp, (c11.a >= 0.5) == wantStp);
        opaque = bool4(opaque.x && stpMatch.x, opaque.y && stpMatch.y,
                       opaque.z && stpMatch.z, opaque.w && stpMatch.w);
    }
    return select(opaque, raw, float4(0.0, 0.0, 0.0, 0.0));
}

bool pickWantStp(float4 c00, float4 c10, float4 c01, float4 c11, float4 opaqueW)
{
    float4 stp1Mask = float4(c00.a >= 0.5 ? 1.0 : 0.0,
                             c10.a >= 0.5 ? 1.0 : 0.0,
                             c01.a >= 0.5 ? 1.0 : 0.0,
                             c11.a >= 0.5 ? 1.0 : 0.0);
    float stp1W = dot(opaqueW, stp1Mask);
    float stp0W = dot(opaqueW, 1.0 - stp1Mask);
    return stp1W >= stp0W;
}

bool blendFilteredTaps(float4 c00, float4 c10, float4 c01, float4 c11, float2 f, bool isSemiTrans,
                       inout float4 texColor, out float4 weights)
{
    weights = float4(0.0, 0.0, 0.0, 0.0);
    float4 opaqueW = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(opaqueW, float4(1.0, 1.0, 1.0, 1.0));
    if (totalOpaqueW < 0.5)
    {
        return false;
    }
    float4 w = opaqueW;
    float totalW = totalOpaqueW;
    float outAlpha = texColor.a;
    if (isSemiTrans)
    {
        bool wantStp = isTexelOpaque(texColor)
                           ? (texColor.a >= 0.5)
                           : pickWantStp(c00, c10, c01, c11, opaqueW);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        totalW = dot(w, float4(1.0, 1.0, 1.0, 1.0));
        if (totalW <= 1e-4)
        {
            return false;
        }
        outAlpha = wantStp ? 1.0 : 0.0;
    }
    else if (!isTexelOpaque(texColor))
    {
        float bestW = w.x;
        outAlpha = c00.a;
        if (w.y > bestW) { bestW = w.y; outAlpha = c10.a; }
        if (w.z > bestW) { bestW = w.z; outAlpha = c01.a; }
        if (w.w > bestW) { outAlpha = c11.a; }
    }
    float3 blended = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / totalW;
    texColor = float4(blended, outAlpha);
    weights = w / totalW;
    return true;
}

float2 ComputeFilterFrac(float2 p, float2 base, uint texFilter, float2 dudv)
{
    float2 f = clamp(p - base, float2(0.0, 0.0), float2(1.0, 1.0));
    if (texFilter == 2u)
    {
        float2 footprint = max(dudv, float2(1.0 / 64.0, 1.0 / 64.0));
        float2 sharpness = clamp(float2(0.5, 0.5) / footprint, float2(1.0, 1.0), float2(16.0, 16.0));
        return clamp((f - 0.5) * sharpness + 0.5, float2(0.0, 0.0), float2(1.0, 1.0));
    }
    if (texFilter == 3u)
    {
        float2 seam = base + float2(0.5, 0.5);
        return clamp((p - seam) / max(dudv, float2(1.0 / 64.0, 1.0 / 64.0)) + float2(0.5, 0.5),
                     float2(0.0, 0.0), float2(1.0, 1.0));
    }
    return f;
}

float3 applySmartCas(float3 e, float4 b, float4 d, float4 f, float4 h)
{
    float3 nb = isTexelOpaque(b) ? b.rgb : e;
    float3 nd = isTexelOpaque(d) ? d.rgb : e;
    float3 nf = isTexelOpaque(f) ? f.rgb : e;
    float3 nh = isTexelOpaque(h) ? h.rgb : e;
    float3 mn = min(min(min(nd, e), min(nf, nb)), nh);
    float3 mx = max(max(max(nd, e), max(nf, nb)), nh);
    float3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, float3(1e-4, 1e-4, 1e-4)),
                            float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)));
    static const float peak = -1.0 / 6.5;
    float3 w = amp * peak;
    return clamp(((nb + nd + nf + nh) * w + e) / (1.0 + 4.0 * w),
                 float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
}

bool sampleVramBilinear(PsxVertOut v, float2 uv, int2 refCoord, bool isSemiTrans,
                        out float4 outColor, out float outCov)
{
    int2 baseUV = int2(floor(uv));
    float2 f = clamp(uv - float2(baseUV), float2(0.0, 0.0), float2(1.0, 1.0));
    float4 c00 = fetchTexelAt(v, clampTapToPage(v, baseUV, refCoord));
    float4 c10 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(1, 0), refCoord));
    float4 c01 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(0, 1), refCoord));
    float4 c11 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(1, 1), refCoord));
    float4 w = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(w, float4(1.0, 1.0, 1.0, 1.0));
    if (totalOpaqueW <= 1e-4)
    {
        outCov = 0.0;
        outColor = float4(0.0, 0.0, 0.0, 0.0);
        return false;
    }
    float stp;
    if (isSemiTrans)
    {
        bool wantStp = pickWantStp(c00, c10, c01, c11, w);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        outCov = dot(w, float4(1.0, 1.0, 1.0, 1.0));
        if (outCov <= 1e-4)
        {
            outColor = float4(0.0, 0.0, 0.0, 0.0);
            return false;
        }
        stp = wantStp ? 1.0 : 0.0;
    }
    else
    {
        outCov = totalOpaqueW;
        stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    }
    float3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = float4(rgb, stp);
    return true;
}

bool sampleUpscaledBilinear(PsxVertOut v, float2 upUv, UpClampBounds ub, int upScale, int upShift,
                            bool brightmap, bool isSemiTrans, out float4 outColor,
                            out float3 outEmissive, out float outCov)
{
    int2 baseUp = int2(floor(upUv));
    float2 f = clamp(upUv - float2(baseUp), float2(0.0, 0.0), float2(1.0, 1.0));
    float3 e00, e10, e01, e11;
    float4 c00 = fetchUpscaledClamped(v, clamp(baseUp, ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e00);
    float4 c10 = fetchUpscaledClamped(v, clamp(baseUp + int2(1, 0), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e10);
    float4 c01 = fetchUpscaledClamped(v, clamp(baseUp + int2(0, 1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e01);
    float4 c11 = fetchUpscaledClamped(v, clamp(baseUp + int2(1, 1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e11);
    float4 w = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(w, float4(1.0, 1.0, 1.0, 1.0));
    if (totalOpaqueW <= 1e-4)
    {
        outCov = 0.0;
        outColor = float4(0.0, 0.0, 0.0, 0.0);
        outEmissive = float3(0.0, 0.0, 0.0);
        return false;
    }
    float stp;
    if (isSemiTrans)
    {
        bool wantStp = pickWantStp(c00, c10, c01, c11, w);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        outCov = dot(w, float4(1.0, 1.0, 1.0, 1.0));
        if (outCov <= 1e-4)
        {
            outColor = float4(0.0, 0.0, 0.0, 0.0);
            outEmissive = float3(0.0, 0.0, 0.0);
            return false;
        }
        stp = wantStp ? 1.0 : 0.0;
    }
    else
    {
        outCov = totalOpaqueW;
        stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    }
    float3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = float4(rgb, stp);
    outEmissive = brightmap ? ((e00 * w.x + e10 * w.y + e01 * w.z + e11 * w.w) / outCov) : float3(0.0, 0.0, 0.0);
    return true;
}

void computeAnisoAxis(float2 dx, float2 dy, float maxFootprint, out float2 major, out int taps)
{
    float len2X = dot(dx, dx);
    float len2Y = dot(dy, dy);
    bool xMajor = len2X >= len2Y;
    major = xMajor ? dx : dy;
    float majorLen = sqrt(xMajor ? len2X : len2Y);
    float minorLen = sqrt(xMajor ? len2Y : len2X);
    if (majorLen > maxFootprint)
    {
        major *= maxFootprint / majorLen;
        majorLen = maxFootprint;
    }
    float ratio = majorLen > 0.25 ? clamp(majorLen / max(minorLen, 0.25), 1.0, 8.0) : 1.0;
    taps = clamp(int(ceil(ratio)), 1, 8);
}

static const float kCornerInvScale = 0.3333333;
static const float kCornerPairMax = 0.16 / kCornerInvScale;
static const float kCornerPairMaxSq = kCornerPairMax * kCornerPairMax;
static const float kCornerSim = 0.12 / kCornerInvScale;
static const float kCornerSimSq = kCornerSim * kCornerSim;
static const float kCornerEdgeGap = 0.06 / kCornerInvScale;
static const float kCornerEdgeGapSq = kCornerEdgeGap * kCornerEdgeGap;

float perceptualColorDistSq(float3 a, float3 b)
{
    float3 d = a - b;
    float rm = 0.5 * (a.r + b.r);
    return max((2.0 + rm) * d.r * d.r + 4.0 * d.g * d.g + (3.0 - rm) * d.b * d.b, 0.0);
}

float pixelSmoothRadius(uint level)
{
    if (level == 1u)
        return 0.36;
    if (level == 2u)
        return 0.45;
    if (level >= 3u)
        return 0.52;
    return 0.0;
}

bool cornerPairValid(float4 cE, bool centerOpaque, float4 cA, float4 cB, float dEASq, bool isSemiTrans)
{
    if (!isTexelOpaque(cB))
        return false;
    if (isSemiTrans && ((cA.a >= 0.5) != (cB.a >= 0.5)))
        return false;
    if (!centerOpaque)
    {
        return perceptualColorDistSq(cA.rgb, cB.rgb) < kCornerPairMaxSq;
    }
    float dEBSq = perceptualColorDistSq(cE.rgb, cB.rgb);
    if (dEBSq <= kCornerEdgeGapSq)
        return false;
    float dABSq = perceptualColorDistSq(cA.rgb, cB.rgb);
    if (dABSq >= kCornerPairMaxSq)
        return false;
    if (dABSq > 0.0)
    {
        float lim = sqrt(dABSq) + kCornerEdgeGap;
        if (min(dEASq, dEBSq) <= lim * lim)
            return false;
    }
    return true;
}

// Return the neighbor coverage so authored light follows the same contour as the color.
float applyCornerBlend(inout float4 cE, bool centerOpaque, float4 cA, float4 cB, float dCorner,
                       float radius, float aa)
{
    float3 midRgb = 0.5 * (cA.rgb + cB.rgb);
    if (!centerOpaque)
    {
        cE = float4(midRgb, cA.a >= 0.5 ? 1.0 : 0.0);
        return 1.0;
    }
    float weight = 1.0 - smoothstep(radius - aa, radius + aa, dCorner);
    cE.rgb = lerp(cE.rgb, midRgb, weight);
    return weight;
}

bool samplePixelArtSmoothVram(PsxVertOut v, int2 refCoord, float2 subUv, float2 uvFwidth,
                              uint level, bool isSemiTrans, inout float4 texColor)
{
    float radius = pixelSmoothRadius(level);
    float aa = clamp(max(uvFwidth.x, uvFwidth.y) * 0.65, 0.02, 0.22);
    float2 cornerUv = float2(subUv.x < 0.5 ? subUv.x : 1.0 - subUv.x,
                             subUv.y < 0.5 ? subUv.y : 1.0 - subUv.y);
    float dCorner = cornerUv.x + cornerUv.y;
    bool centerOpaque = isTexelOpaque(texColor);
    if (dCorner >= (centerOpaque ? radius + aa : radius - aa))
        return centerOpaque;

    int sx = subUv.x < 0.5 ? -1 : 1;
    int sy = subUv.y < 0.5 ? -1 : 1;
    float4 cA = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(sx, 0), refCoord));
    if (!isTexelOpaque(cA))
        return centerOpaque;
    float dEASq = 0.0;
    if (centerOpaque)
    {
        if (isSemiTrans && ((cA.a >= 0.5) != (texColor.a >= 0.5)))
            return true;
        dEASq = perceptualColorDistSq(texColor.rgb, cA.rgb);
        if (dEASq <= kCornerEdgeGapSq)
            return true;
    }

    float4 cB = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(0, sy), refCoord));
    if (!cornerPairValid(texColor, centerOpaque, cA, cB, dEASq, isSemiTrans))
        return centerOpaque;

    float4 cDiag = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(sx, sy), refCoord));
    if (!centerOpaque)
    {
        if (isTexelOpaque(cDiag))
            return false;
    }
    else if (isTexelOpaque(cDiag) && perceptualColorDistSq(texColor.rgb, cDiag.rgb) < kCornerSimSq)
    {
        float4 cOppDiag = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(-sx, -sy), refCoord));
        if (isTexelOpaque(cOppDiag) &&
            perceptualColorDistSq(texColor.rgb, cOppDiag.rgb) < kCornerSimSq)
            return true;
    }
    applyCornerBlend(texColor, centerOpaque, cA, cB, dCorner, radius, aa);
    return true;
}

bool samplePixelArtSmoothUpscaled(PsxVertOut v, int2 refUp, int upScale, int upShift, float2 subUv,
                                  float2 uvFwidth, uint level, bool isSemiTrans,
                                  bool brightmap, inout float4 texColor, inout float3 emissive)
{
    float radius = pixelSmoothRadius(level);
    float aa = clamp(max(uvFwidth.x, uvFwidth.y) * 0.65, 0.02, 0.22);
    float2 cornerUv = float2(subUv.x < 0.5 ? subUv.x : 1.0 - subUv.x,
                             subUv.y < 0.5 ? subUv.y : 1.0 - subUv.y);
    float dCorner = cornerUv.x + cornerUv.y;
    bool centerOpaque = isTexelOpaque(texColor);
    if (dCorner >= (centerOpaque ? radius + aa : radius - aa))
        return centerOpaque;

    int sx = subUv.x < 0.5 ? -1 : 1;
    int sy = subUv.y < 0.5 ? -1 : 1;
    float3 emA, emB, dummy;
    float4 cA = fetchUpscaledTexelAt(v, clampUpTapToPage(v, refUp + int2(sx, 0), refUp, upScale),
                                     upScale, upShift, brightmap, emA);
    if (!isTexelOpaque(cA))
        return centerOpaque;
    float dEASq = 0.0;
    if (centerOpaque)
    {
        if (isSemiTrans && ((cA.a >= 0.5) != (texColor.a >= 0.5)))
            return true;
        dEASq = perceptualColorDistSq(texColor.rgb, cA.rgb);
        if (dEASq <= kCornerEdgeGapSq)
            return true;
    }

    float4 cB = fetchUpscaledTexelAt(v, clampUpTapToPage(v, refUp + int2(0, sy), refUp, upScale),
                                     upScale, upShift, brightmap, emB);
    if (!cornerPairValid(texColor, centerOpaque, cA, cB, dEASq, isSemiTrans))
        return centerOpaque;

    float4 cDiag = fetchUpscaledTexelAt(v, clampUpTapToPage(v, refUp + int2(sx, sy), refUp, upScale),
                                        upScale, upShift, false, dummy);
    if (!centerOpaque)
    {
        if (isTexelOpaque(cDiag))
            return false;
    }
    else if (isTexelOpaque(cDiag) && perceptualColorDistSq(texColor.rgb, cDiag.rgb) < kCornerSimSq)
    {
        float4 cOppDiag = fetchUpscaledTexelAt(
            v, clampUpTapToPage(v, refUp + int2(-sx, -sy), refUp, upScale), upScale, upShift, false,
            dummy);
        if (isTexelOpaque(cOppDiag) &&
            perceptualColorDistSq(texColor.rgb, cOppDiag.rgb) < kCornerSimSq)
            return true;
    }
    float weight = applyCornerBlend(texColor, centerOpaque, cA, cB, dCorner, radius, aa);
    if (brightmap)
        emissive = lerp(emissive, 0.5 * (emA + emB), weight);
    return true;
}

[shader("fragment")]
float4 main(
    PsxVertOut v,
    float4 fragCoord : SV_Position
#ifdef PSX_MSAA_DST
    , uint sampleId : SV_SampleIndex
#endif
) : SV_Target0
{
    bool color24 = (fragUbo.fragCtrl.z & 1u) != 0u;
    uint texFilter = (fragUbo.fragCtrl.z >> 1u) & 3u;
    uint texScaleShift = (fragUbo.fragCtrl.z >> 3u) & 7u;
    uint ditherOverride = (fragUbo.fragCtrl.z >> 6u) & 3u;
    bool useMsaa = (fragUbo.fragCtrl.z & 256u) != 0u;
    int ditherOffX = int((fragUbo.fragCtrl.z >> 9u) & 3u);
    uint texPolicy = (fragUbo.fragCtrl.z >> 11u) & 3u;
    bool hwBlend = (fragUbo.fragCtrl.z & 8192u) != 0u;
    bool isOverlay = (fragUbo.fragCtrl.z & 32768u) != 0u;
    uint pixelSmooth = (fragUbo.fragCtrl.z >> 18u) & 3u;
    if ((fragUbo.fragCtrl.z & 16384u) != 0u)
    {
#ifdef PSX_MSAA_DST
        float4 dst = texDst.Load(int2(fragCoord.xy), int(sampleId));
#else
        float4 dst = texDst.Load(int3(int2(fragCoord.xy), 0));
#endif
        float3 snapped = floor(dst.rgb * 31.0 + 0.5) / 31.0;
        return float4(snapped, dst.a);
    }

    bool isSemiTrans = v.vertexColor.a < 0.75;
    float4 texColor = float4(1.0, 1.0, 1.0, 0.0);
    float3 emissive = float3(0.0, 0.0, 0.0);
    if (v.textureMode != 0u)
    {
        float2 uvDx = ddx(v.rawUV);
        float2 uvDy = ddy(v.rawUV);
        float2 uvFwidth = abs(uvDx) + abs(uvDy);

        bool isPoly = (v.tpage & 0x2000u) != 0u;
        bool isSpriteQuad = (v.tpage & 0x0400u) != 0u;
        bool isFontPage = (v.tpage & 0x1fu) == 0x0fu;
        bool isSmart = texPolicy == 3u;
        bool isSmartTerrain = isSmart && isPoly && !isSpriteQuad && !isFontPage && !isOverlay && !isSemiTrans;
        bool isSmartSprite = isSmart && !isSmartTerrain;
        uint effectiveFilter = isSmartSprite ? 3u : texFilter;
        bool policyMatch = (texPolicy == 0u) || (texPolicy == 1u && isPoly) ||
                           (texPolicy == 2u && !isPoly) || isSmart;
        bool useTexFilter = policyMatch && (effectiveFilter != 0u);
        bool usePixelSmooth = policyMatch && pixelSmooth > 0u && !isFontPage && !isOverlay;
        float rscale = float(max(fragUbo.fragCtrl.w, 1u));
        float uvBias = fragUbo.fragCtrl.w > 1u ? (1.0 / 4096.0) : (1.0 / 512.0);
        float2 stableUV = v.rawUV + float2(uvBias, uvBias);
        if ((v.tpage & 0x20000u) != 0u)
        {
            bool flippedU = (v.tpage & 0x0800u) != 0u;
            stableUV = v.rawUV + float2(flippedU ? (1.0 - 1.0 / 4096.0) : (1.0 / 4096.0), 1.0 / 4096.0);
        }
        else if ((v.tpage & 0x40000u) != 0u)
        {
            stableUV = v.rawUV + float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0);
        }
        else if (isPoly)
        {
            float extra = (v.tpage & 0x10000u) != 0u ? 0.0 : (useMsaa ? rscale : (rscale - 1.0));
            stableUV = v.rawUV + float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0) - 0.5 * extra * (uvDx + uvDy);
        }
        if (texScaleShift > 0u)
        {
            int upShift = int(texScaleShift);
            int upScale = 1 << upShift;
            float upScaleF = float(upScale);
            float2 upCenterUV = (isPoly || fragUbo.fragCtrl.w > 1u)
                ? stableUV
                : (v.rawUV + float2(0.5 / rscale + 1.0 / 512.0, 0.5 / rscale + 1.0 / 512.0));
            int2 nearestUp = int2(floor(upCenterUV * upScaleF));
            bool panel = (v.tpage & 0x1fu) == 0x1eu && v.clut == 0x7e81u;
            bool brightmap = (fragUbo.fragCtrl.z & 65536u) != 0u
                ? ((fragUbo.fragCtrl.z & 131072u) != 0u && !isFontPage && !panel)
                : fragUbo.brightmapKeys.x >= 0;
            bool centerEmission = brightmap && !isSmartTerrain && (!useTexFilter || usePixelSmooth);
            texColor = fetchUpscaledTexelAt(v, nearestUp, upScale, upShift, centerEmission, emissive);
            int2 minUp = v.uvBounds.xy * upScale;
            int2 maxUp = (v.uvBounds.zw + int2(1, 1)) * upScale - int2(1, 1);
            int2 refUp = clamp(nearestUp, minUp, maxUp);
            if (isSmartTerrain)
            {
                UpClampBounds ub = makeUpClampBounds(v, refUp, upScale);
                float2 upUv = upCenterUV * upScaleF - float2(0.5, 0.5);
                float2 major;
                int taps;
                computeAnisoAxis(uvDx * upScaleF, uvDy * upScaleF, 8.0 * upScaleF, major, taps);
                float3 accum = float3(0.0, 0.0, 0.0);
                float3 emAccum = float3(0.0, 0.0, 0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                if (taps == 1)
                {
                    float4 tapCol;
                    float3 tapEm;
                    float tapCov;
                    if (sampleUpscaledBilinear(v, upUv, ub, upScale, upShift,
                                               brightmap, isSemiTrans, tapCol, tapEm, tapCov))
                    {
                        accum = tapCol.rgb * tapCov;
                        emAccum = tapEm * tapCov;
                        stpAccum = tapCol.a * tapCov;
                        covSum = tapCov;
                    }
                }
                else
                {
                    float invTaps = 1.0 / float(taps);
                    for (int i = 0; i < taps; ++i)
                    {
                        float tFrac = (float(i) + 0.5) * invTaps - 0.5;
                        float4 tapCol;
                        float3 tapEm;
                        float tapCov;
                        if (sampleUpscaledBilinear(v, upUv + major * tFrac, ub, upScale, upShift,
                                                   brightmap, isSemiTrans, tapCol, tapEm, tapCov))
                        {
                            accum += tapCol.rgb * tapCov;
                            emAccum += tapEm * tapCov;
                            stpAccum += tapCol.a * tapCov;
                            covSum += tapCov;
                        }
                    }
                }
                if (covSum < 0.5 * float(taps))
                {
                    discard;
                }
                float3 filtered = accum / covSum;
                float outAlpha = !isTexelOpaque(texColor)
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                float3 dummy;
                float4 b = fetchUpscaledClamped(v, clamp(refUp + int2(0, -1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, false, dummy);
                float4 d = fetchUpscaledClamped(v, clamp(refUp + int2(-1, 0), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, false, dummy);
                float4 f = fetchUpscaledClamped(v, clamp(refUp + int2(1, 0), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, false, dummy);
                float4 h = fetchUpscaledClamped(v, clamp(refUp + int2(0, 1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, false, dummy);
                texColor = float4(applySmartCas(filtered, b, d, f, h), outAlpha);
                if (brightmap)
                {
                    emissive = emAccum / covSum;
                }
            }
            else if (usePixelSmooth)
            {
                float2 subUv = clamp(upCenterUV * upScaleF - float2(refUp), float2(0.0, 0.0), float2(1.0, 1.0));
                if (!samplePixelArtSmoothUpscaled(v, refUp, upScale, upShift, subUv, uvFwidth * upScaleF,
                                                  pixelSmooth, isSemiTrans, brightmap, texColor, emissive))
                {
                    discard;
                }
            }
            else if (useTexFilter)
            {
                float2 upFilterUV = upCenterUV * upScaleF - float2(0.5, 0.5);
                int2 baseUp = int2(floor(upFilterUV));
                float2 f = ComputeFilterFrac(upFilterUV, float2(baseUp), effectiveFilter, uvFwidth * upScaleF);
                if ((f.x <= 0.0 || f.x >= 1.0) && (f.y <= 0.0 || f.y >= 1.0))
                {
                    int2 singleTap = baseUp + int2(f.x >= 1.0 ? 1 : 0, f.y >= 1.0 ? 1 : 0);
                    if (any(singleTap != nearestUp) || brightmap)
                    {
                        UpClampBounds ub = makeUpClampBounds(v, refUp, upScale);
                        texColor = fetchUpscaledClamped(v, clamp(singleTap, ub.pageMin, ub.pageMax),
                                                        upScale, upShift, ub.maxTex, brightmap,
                                                        emissive);
                    }
                    if (!isTexelOpaque(texColor))
                    {
                        discard;
                    }
                }
                else
                {
                    UpClampBounds ub = makeUpClampBounds(v, refUp, upScale);
                    float3 e00, e10, e01, e11;
                    float4 c00 = fetchUpscaledClamped(v, clamp(baseUp, ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e00);
                    float4 c10 = fetchUpscaledClamped(v, clamp(baseUp + int2(1, 0), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e10);
                    float4 c01 = fetchUpscaledClamped(v, clamp(baseUp + int2(0, 1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e01);
                    float4 c11 = fetchUpscaledClamped(v, clamp(baseUp + int2(1, 1), ub.pageMin, ub.pageMax), upScale, upShift, ub.maxTex, brightmap, e11);
                    float4 weights;
                    if (!blendFilteredTaps(c00, c10, c01, c11, f, isSemiTrans, texColor, weights))
                    {
                        discard;
                    }
                    if (brightmap)
                    {
                        emissive = e00 * weights.x + e10 * weights.y + e01 * weights.z + e11 * weights.w;
                    }
                }
            }
            else if (!isTexelOpaque(texColor))
            {
                discard;
            }
        }
        else
        {
            int2 nearestCoord = int2(floor(stableUV));
            texColor = fetchTexelAt(v, nearestCoord);
            int2 refCoord = clamp(nearestCoord, v.uvBounds.xy, v.uvBounds.zw);
            if (isSmartTerrain)
            {
                float2 filterUV = stableUV - float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0);
                float2 major;
                int taps;
                computeAnisoAxis(uvDx, uvDy, 8.0, major, taps);
                float3 accum = float3(0.0, 0.0, 0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                if (taps == 1)
                {
                    float4 tapCol;
                    float tapCov;
                    if (sampleVramBilinear(v, filterUV, refCoord, isSemiTrans, tapCol, tapCov))
                    {
                        accum = tapCol.rgb * tapCov;
                        stpAccum = tapCol.a * tapCov;
                        covSum = tapCov;
                    }
                }
                else
                {
                    float invTaps = 1.0 / float(taps);
                    for (int i = 0; i < taps; ++i)
                    {
                        float tFrac = (float(i) + 0.5) * invTaps - 0.5;
                        float4 tapCol;
                        float tapCov;
                        if (sampleVramBilinear(v, filterUV + major * tFrac, refCoord, isSemiTrans, tapCol, tapCov))
                        {
                            accum += tapCol.rgb * tapCov;
                            stpAccum += tapCol.a * tapCov;
                            covSum += tapCov;
                        }
                    }
                }
                if (covSum < 0.5 * float(taps))
                {
                    discard;
                }
                float3 filtered = accum / covSum;
                float outAlpha = !isTexelOpaque(texColor)
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                float4 b = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(0, -1), refCoord));
                float4 d = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(-1, 0), refCoord));
                float4 f = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(1, 0), refCoord));
                float4 h = fetchTexelAt(v, clampTapToPage(v, refCoord + int2(0, 1), refCoord));
                texColor = float4(applySmartCas(filtered, b, d, f, h), outAlpha);
            }
            else if (usePixelSmooth)
            {
                float2 subUv = clamp(stableUV - float2(refCoord), float2(0.0, 0.0), float2(1.0, 1.0));
                if (!samplePixelArtSmoothVram(v, refCoord, subUv, uvFwidth, pixelSmooth, isSemiTrans,
                                              texColor))
                {
                    discard;
                }
            }
            else if (useTexFilter)
            {
                float2 filterUV = (isPoly || fragUbo.fragCtrl.w > 1u)
                    ? (stableUV - float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0))
                    : (v.rawUV + float2(0.5 / rscale - 0.5, 0.5 / rscale - 0.5));
                int2 baseUV = int2(floor(filterUV));
                float2 f = ComputeFilterFrac(filterUV, float2(baseUV), effectiveFilter, uvFwidth);
                if ((f.x <= 0.0 || f.x >= 1.0) && (f.y <= 0.0 || f.y >= 1.0))
                {
                    int2 singleTap = baseUV + int2(f.x >= 1.0 ? 1 : 0, f.y >= 1.0 ? 1 : 0);
                    if (any(singleTap != nearestCoord))
                    {
                        texColor = fetchTexelAt(v, clampTapToPage(v, singleTap, refCoord));
                    }
                    if (!isTexelOpaque(texColor))
                    {
                        discard;
                    }
                }
                else
                {
                    float4 c00 = fetchTexelAt(v, clampTapToPage(v, baseUV, refCoord));
                    float4 c10 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(1, 0), refCoord));
                    float4 c01 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(0, 1), refCoord));
                    float4 c11 = fetchTexelAt(v, clampTapToPage(v, baseUV + int2(1, 1), refCoord));
                    float4 weights;
                    if (!blendFilteredTaps(c00, c10, c01, c11, f, isSemiTrans, texColor, weights))
                    {
                        discard;
                    }
                }
            }
            else if (!isTexelOpaque(texColor))
            {
                discard;
            }
        }
    }

    int3 col8 = int3(floor(v.vertexColor.rgb * 255.0 + 0.5));
    int3 rgb8;
    if (v.textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        float3 lit = texColor.rgb * v.vertexColor.rgb * (255.0 * 255.0 / 128.0);
        lit += emissive * max(float3(0.0, 0.0, 0.0), 128.0 - v.vertexColor.rgb * 255.0) * (255.0 / 128.0);
        rgb8 = min(int3(floor(lit + 0.5)), int3(255, 255, 255));
    }
    else
    {
        int3 tex5 = int3(floor(texColor.rgb * 31.0 + 0.5));
        int3 emissive5 = int3(floor(emissive * 31.0 + 0.5));
        int3 light = tex5 * col8 + emissive5 * max(int3(0, 0, 0), 128 - col8);
        rgb8 = min(light >> 4, int3(255, 255, 255));
    }

    bool applyDither =
        (ditherOverride == 2u && (v.dither & 2u) != 0u) || (ditherOverride == 0u && (v.dither & 1u) != 0u);
    if (applyDither && !color24)
    {
        int scale = max(int(fragUbo.fragCtrl.w), 1);
        int dx = ((int(fragCoord.x) / scale) - ditherOffX) & 3;
        int dy = (int(fragCoord.y) / scale) & 3;
        rgb8 = clamp(rgb8 + int3(kDitherMatrix[dy][dx]), int3(0, 0, 0), int3(255, 255, 255));
    }
    int3 c5 = rgb8 >> 3;

    bool texStp = (v.textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((v.textureMode == 0u) || texStp);

#ifdef PSX_LAYER_PASS
    uint layerAbr = (v.tpage >> 5u) & 3u;
    float3 layerRgb = color24 ? (float3(rgb8) / 255.0) : (float3(c5) / 31.0);
    float layerAlpha = 1.0;
    if (doBlend)
    {
        if (layerAbr == 0u)
        {
            layerRgb *= 0.5;
            layerAlpha = 0.5;
        }
        else if (layerAbr == 1u || layerAbr == 2u)
        {
            layerAlpha = 0.0;
        }
        else
        {
            layerRgb *= 0.25;
            layerAlpha = 0.0;
        }
    }
    return float4(layerRgb, layerAlpha);
#else
    if (hwBlend)
    {
        uint abr = (v.tpage >> 5u) & 3u;
        if (doBlend && abr == 3u)
        {
            rgb8 = rgb8 >> 2;
            c5 = c5 >> 2;
        }
        else if (abr == 0u && v.textureMode != 0u)
        {
            float outStp = (fragUbo.fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
            float3 outRgb = color24 ? (float3(rgb8) / 255.0) : (float3(c5) / 31.0);
            return doBlend ? float4(outRgb * 0.5, 0.5) : float4(outRgb, outStp);
        }
    }
    else if (fragUbo.fragCtrl.y != 0u || doBlend)
    {
#ifdef PSX_MSAA_DST
        float4 dst = texDst.Load(int2(fragCoord.xy), int(sampleId));
#else
        float4 dst = texDst.Load(int3(int2(fragCoord.xy), 0));
#endif
        if (fragUbo.fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard;
        }
        if (doBlend)
        {
            uint abr = (v.tpage >> 5u) & 3u;
            if (color24)
            {
                int3 b8 = int3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(int3(255, 255, 255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(int3(0, 0, 0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(int3(255, 255, 255), b8 + (rgb8 >> 2));
                }
            }
            else
            {
                int3 b5 = int3(floor(dst.rgb * 31.0 + 0.5));
                if (abr == 0u)
                {
                    c5 = (b5 + c5) >> 1;
                }
                else if (abr == 1u)
                {
                    c5 = min(int3(31, 31, 31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(int3(0, 0, 0), b5 - c5);
                }
                else
                {
                    c5 = min(int3(31, 31, 31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fragUbo.fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    float3 outRgb = color24 ? (float3(rgb8) / 255.0) : (float3(c5) / 31.0);
    return float4(outRgb, outStp);
#endif
}
