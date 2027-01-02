import psx_texel;
import scene_surface;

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

// All taps, including replacement subtexels, stay in the source cell and
// the same 256-texel PSX page as the clamped nearest sample.
struct TexelBounds
{
    int2 center;
    int2 pageMin;
    int2 pageMax;
    int2 maxTex;
};

TexelBounds makeTexelBounds(PsxVertOut v, int2 nearest, int scale)
{
    TexelBounds b;
    int2 lo = v.uvBounds.xy * scale;
    int2 hi = (v.uvBounds.zw + 1) * scale - 1;
    b.center = clamp(nearest, lo, hi);
    int pageSpan = 256 * scale;
    int2 origin = b.center & ~(pageSpan - 1);
    b.pageMin = max(lo, origin);
    b.pageMax = min(hi, origin + pageSpan - 1);
    if (spriteArt())
    {
        b.pageMin = lo;
        b.pageMax = hi;
    }
    b.maxTex = fragUbo.texScaleRect.zw * scale - 1;
    return b;
}

float4 fetchUpscaledClamped(PsxVertOut v, int2 clamped, int scale, int shift, int2 maxTex,
                            bool brightmap, out float3 emissive, bool lookupKey = true)
{
    // The texture window acts on whole PSX texels. Retain the low bits
    // of the scaled coordinate unchanged inside each texel.
    uint2 keep = ((v.texWindow.xy & 255u) << shift) | uint(scale - 1);
    uint2 windowed = (uint2(clamped) & keep) | (v.texWindow.zw << shift);
    int2 pos = clamp(int2(windowed) - fragUbo.texScaleRect.xy * scale, int2(0, 0), maxTex);
    if (spriteArt()) pos = clamp(clamped, int2(0, 0), maxTex);
    float4 color = texUpscaled.Load(int3(pos, 0));
    emissive = float3(0.0, 0.0, 0.0);
    if ((fragUbo.fragCtrl.z & 65536u) != 0u)
    {
        if (brightmap)
        {
            float mask = spriteArt() ? spriteTexel(v, pos >> shift).a : color.a;
            emissive = color.rgb * maskIntensity(mask);
        }
        color.a = color.a >= 0.5 ? 1.0 : 0.0;
    }
    else if (lookupKey && brightmap)
    {
        int2 original = fragUbo.texScaleRect.xy + (pos >> shift);
        uint word = rgb5551ToU16(spriteArt() ? color : fetchResolvedTexel(v, original));
        if (word != 0u && any(int4(int(word & 0x7fffu)) == fragUbo.brightmapKeys))
        {
            emissive = color.rgb;
        }
    }
    return color;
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

float2 ComputeFilterFrac(float2 p, float2 base, uint texFilter, float2 dudv, bool spriteCell)
{
    // Opposite triangle windings can straddle the half-coverage threshold.
    // Quantize only the interpolation weight, leaving sample addresses intact.
    if (spriteCell)
        p = round(p * 4096.0) * (1.0 / 4096.0);
    float2 f = clamp(p - base, float2(0.0, 0.0), float2(1.0, 1.0));
    if (texFilter == 2u)
    {
        float2 footprint = max(dudv, float2(1.0 / 64.0, 1.0 / 64.0));
        float2 sharpness = clamp(float2(0.5, 0.5) / footprint, float2(1.0, 1.0), float2(16.0, 16.0));
        return clamp((f - 0.5) * sharpness + 0.5, float2(0.0, 0.0), float2(1.0, 1.0));
    }
    if (texFilter >= 3u)
    {
        float2 seam = base + float2(0.5, 0.5);
        float2 coverage = saturate((p - seam) / max(dudv, 1.0 / 64.0) + 0.5);
        // Ease into a moving edge without widening its footprint or mixing
        // neighboring colors on an aligned sprite.
        return texFilter == 4u ? smoothstep(0.0, 1.0, coverage) : coverage;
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

// Smart Terrain is restricted to opaque polygons. Preserve fractional coverage
// and STP for cutouts, without evaluating the translucent layer selector.
bool sampleVramBilinear(PsxVertOut v, float2 uv, int2 refCoord,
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
    outCov = totalOpaqueW;
    float stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    float3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = float4(rgb, stp);
    return true;
}

// Without a texture window or a filtered emission mask, each tap needs
// only a clamped position. The general path resolves each PSX texel.
float4 terrainTap<let direct : bool>(PsxVertOut v, TexelBounds ub, int2 uv, int2 origin,
                                     int scale, int shift, bool brightmap, out float3 emission,
                                     bool lookupKey = true)
{
    int2 clamped = clamp(uv, ub.pageMin, ub.pageMax);
    if (direct)
    {
        emission = 0.0;
        return texUpscaled.Load(int3(clamped - origin, 0));
    }
    return fetchUpscaledClamped(v, clamped, scale, shift, ub.maxTex, brightmap, emission, lookupKey);
}

bool sampleUpscaledBilinear<let direct : bool>(
    PsxVertOut v, float2 upUv, TexelBounds ub, int2 origin, int upScale, int upShift,
    bool brightmap, bool lookupKey, out float4 outColor, out float3 outEmissive, out float outCov)
{
    int2 baseUp = int2(floor(upUv));
    float2 f = clamp(upUv - float2(baseUp), float2(0.0, 0.0), float2(1.0, 1.0));
    float3 e00, e10, e01, e11;
    float4 c00 = terrainTap<direct>(v, ub, baseUp, origin, upScale, upShift, brightmap, e00, lookupKey);
    float4 c10 = terrainTap<direct>(v, ub, baseUp + int2(1, 0), origin, upScale, upShift, brightmap, e10, lookupKey);
    float4 c01 = terrainTap<direct>(v, ub, baseUp + int2(0, 1), origin, upScale, upShift, brightmap, e01, lookupKey);
    float4 c11 = terrainTap<direct>(v, ub, baseUp + int2(1, 1), origin, upScale, upShift, brightmap, e11, lookupKey);
    float4 w = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(w, float4(1.0, 1.0, 1.0, 1.0));
    if (totalOpaqueW <= 1e-4)
    {
        outCov = 0.0;
        outColor = float4(0.0, 0.0, 0.0, 0.0);
        outEmissive = float3(0.0, 0.0, 0.0);
        return false;
    }
    outCov = totalOpaqueW;
    float stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    float3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = float4(rgb, stp);
    outEmissive = brightmap ? ((e00 * w.x + e10 * w.y + e01 * w.z + e11 * w.w) / outCov) : float3(0.0, 0.0, 0.0);
    return true;
}

float4 scaledTerrain<let direct : bool>(
    PsxVertOut v, TexelBounds ub, int upScale, int upShift, float2 upUv, float2 major,
    int taps, bool details, bool filterEmission, float4 texColor, inout float3 emissive)
{
    // Page clipping in makeTexelBounds keeps every tap in the center's page.
    // Clamp both endpoints separately in case the atlas covers only part of it.
    int2 origin = (ub.center & ~(256 * upScale - 1)) + fragUbo.texScaleRect.xy * upScale;
    if (direct)
    {
        ub.pageMin = clamp(ub.pageMin, origin, ub.maxTex + origin);
        ub.pageMax = clamp(ub.pageMax, origin, ub.maxTex + origin);
    }
    float3 accum = float3(0.0, 0.0, 0.0);
    float3 emAccum = float3(0.0, 0.0, 0.0);
    float stpAccum = 0.0;
    float covSum = 0.0;
    float invTaps = 1.0 / float(taps);
    for (int i = 0; i < taps; ++i)
    {
        float tFrac = (float(i) + 0.5) * invTaps - 0.5;
        float4 tapCol;
        float3 tapEm;
        float tapCov;
        if (sampleUpscaledBilinear<direct>(v, upUv + major * tFrac, ub, origin, upScale, upShift,
                                           filterEmission, !details, tapCol, tapEm, tapCov))
        {
            accum += tapCol.rgb * tapCov;
            emAccum += tapEm * tapCov;
            stpAccum += tapCol.a * tapCov;
            covSum += tapCov;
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
    if (filterEmission)
        emissive = emAccum / covSum;
    float3 dummy;
    float4 b = terrainTap<direct>(v, ub, ub.center + int2(0, -1), origin, upScale, upShift, false, dummy);
    float4 d = terrainTap<direct>(v, ub, ub.center + int2(-1, 0), origin, upScale, upShift, false, dummy);
    float4 f = terrainTap<direct>(v, ub, ub.center + int2(1, 0), origin, upScale, upShift, false, dummy);
    float4 h = terrainTap<direct>(v, ub, ub.center + int2(0, 1), origin, upScale, upShift, false, dummy);
    return float4(applySmartCas(filtered, b, d, f, h), outAlpha);
}

void computeAnisoAxis(float2 dx, float2 dy, float maxFootprint,
                      out float2 major, out int taps)
{
    float len2X = dot(dx, dx);
    float len2Y = dot(dy, dy);
    bool xMajor = len2X >= len2Y;
    major = xMajor ? dx : dy;
    float majorLen = sqrt(xMajor ? len2X : len2Y);
    float minorLen = sqrt(xMajor ? len2Y : len2X);
    // Lighting must not move the underlying palette samples. Constrain the
    // span alongside the tap count on low-power devices to avoid gaps.
    bool lowPower = (fragUbo.fragCtrl.z & (1u << 21u)) != 0u;
    float maxTaps = lowPower ? 4.0 : 8.0;
    float width = max(minorLen, lowPower ? 1.0 : 0.25);
    float span = lowPower ? min(maxFootprint, maxTaps * width) : maxFootprint;
    if (majorLen > span)
    {
        major *= span / majorLen;
        majorLen = span;
    }
    taps = int(ceil(clamp(majorLen / width, 1.0, maxTaps)));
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

// Specialize the same corner test for CLUT and replacement textures.
// The native variant never accesses the replacement image.
float4 cornerTap<let hd : bool>(PsxVertOut v, TexelBounds bounds, int2 delta, int scale, int shift,
                                bool brightmap, out float3 emission)
{
    int2 tap = clamp(bounds.center + delta, bounds.pageMin, bounds.pageMax);
    if (!hd)
    {
        emission = 0.0;
        return fetchTexelAt(v, tap);
    }
    return fetchUpscaledClamped(v, tap, scale, shift, bounds.maxTex, brightmap, emission);
}

bool continuesInk(float4 a, float4 b)
{
    return (isTexelOpaque(a) == isTexelOpaque(b)) && ((a.a >= 0.5) == (b.a >= 0.5)) &&
           perceptualColorDistSq(a.rgb, b.rgb) < kCornerSimSq;
}

bool samplePixelArtSmooth<let hd : bool>(PsxVertOut v, TexelBounds bounds, int scale, int shift,
                                         float2 subUv, float2 footprint, uint level, bool isSemiTrans,
                                         bool brightmap, bool details, inout float4 texColor,
                                         inout float3 emissive, out bool reconstructed)
{
    reconstructed = false;
    float radius = pixelSmoothRadius(level);
    float aa = clamp(max(footprint.x, footprint.y) * 0.65, 0.02, 0.22);
    float2 cornerUv = min(subUv, 1.0 - subUv);
    float dCorner = cornerUv.x + cornerUv.y;
    bool centerOpaque = isTexelOpaque(texColor);
    if (dCorner >= (centerOpaque || details ? radius + aa : radius - aa))
        return centerOpaque;

    int2 dx = int2(subUv.x < 0.5 ? -1 : 1, 0);
    int2 dy = int2(0, subUv.y < 0.5 ? -1 : 1);
    // A clamped texel at the border of an atlas cell cannot establish a
    // continuous diagonal. Never round a join shared by two sprite pieces.
    if (details)
    {
        // A texture-window bit changing within this 3x3 footprint is a wrap.
        uint2 changes = uint2((bounds.center - 1) ^ (bounds.center + 1)) >> uint(shift);
        if (any(bounds.center <= bounds.pageMin) || any(bounds.center >= bounds.pageMax) ||
            any((changes & ~v.texWindow.xy & 255u) != 0u))
            return centerOpaque;
    }
    float3 emA, emB, dummy;
    float4 a = cornerTap<hd>(v, bounds, dx, scale, shift, brightmap, emA);
    bool nextOpaque = isTexelOpaque(a);
    bool silhouette = nextOpaque != centerOpaque;
    if (!nextOpaque && (!details || !centerOpaque))
        return centerOpaque;
    if (silhouette && details)
    {
        // A replacement may carry authored coverage without a brightmap.
        // Leave that contour and STP effects alone. Only one side owns a
        // sample exactly on the diagonal at integer magnifications.
        float cut = level == 1u ? 0.36 : 0.5;
        float tie = 1.0 / 1024.0;
        if (hd || isSemiTrans || dCorner >= cut + (centerOpaque ? tie : -tie))
            return centerOpaque;
    }

    float dEASq = 0.0;
    if (centerOpaque && nextOpaque)
    {
        if ((details || isSemiTrans) && ((a.a >= 0.5) != (texColor.a >= 0.5)))
            return true;
        dEASq = perceptualColorDistSq(texColor.rgb, a.rgb);
        if (dEASq <= kCornerEdgeGapSq)
            return true;
    }
    float4 b = cornerTap<hd>(v, bounds, dy, scale, shift, brightmap, emB);
    if (nextOpaque ? !cornerPairValid(texColor, centerOpaque, a, b, dEASq, isSemiTrans)
                   : isTexelOpaque(b))
        return centerOpaque;

    float4 diag = cornerTap<hd>(v, bounds, dx + dy, scale, shift, false, dummy);
    if (details)
    {
        // A two-sided run protects isolated eyes, one-pixel strokes, holes
        // and X junctions. Neither side may borrow a different blend flag.
        if (!continuesInk(a, diag) || !continuesInk(b, diag) ||
            !continuesInk(texColor, cornerTap<hd>(v, bounds, -dx, scale, shift, false, dummy)) ||
            !continuesInk(texColor, cornerTap<hd>(v, bounds, -dy, scale, shift, false, dummy)))
            return centerOpaque;
        if (!nextOpaque)
            return false;
    }
    else if (!centerOpaque)
    {
        if (isTexelOpaque(diag))
            return false;
    }
    else if (isTexelOpaque(diag) && perceptualColorDistSq(texColor.rgb, diag.rgb) < kCornerSimSq)
    {
        float4 opposite = cornerTap<hd>(v, bounds, -dx - dy, scale, shift, false, dummy);
        if (isTexelOpaque(opposite) &&
            perceptualColorDistSq(texColor.rgb, opposite.rgb) < kCornerSimSq)
            return true;
    }
    float weight = applyCornerBlend(texColor, centerOpaque, a, b, dCorner, radius, aa);
    reconstructed = true;
    if (brightmap)
        emissive = lerp(emissive, 0.5 * (emA + emB), weight);
    return true;
}

// Generic per-draw color modulation for translucent glass facets, overlapping additive flames,
// and feathered additive spell washes (zero game-specific UV or palette constants).
int3 applyDrawColorMod(PsxVertOut v, int3 rgb8, bool doBlend, bool generated, uint texScaleShift)
{
    if (!doBlend)
        return rgb8;
    const uint spellWash = (1u << 13u) | (1u << 11u);
    const uint spriteQuad = 1u << 10u;
    const uint details = 1u << 20u;
    const uint reducedFlash = 1u << 22u;
    const uint softenSpellWash = 1u << 25u;

    if ((fragUbo.fragCtrl.z & details) != 0u && (generated || texScaleShift == 0u) &&
        int(round(v.vertexColor.a * 255.0)) == kLightFlameAlpha)
    {
        float peak = float(max(rgb8.r, max(rgb8.g, rgb8.b))) / 255.0;
        float3 gain = rcp(1.0 + float3(0.82, 1.34, 1.86) * peak);
        if ((fragUbo.fragCtrl.z & reducedFlash) != 0u)
            gain *= 0.76;
        rgb8 = int3(floor(float3(rgb8) * gain + 0.5));
    }
    if ((v.tpage & (spellWash | spriteQuad)) == spellWash &&
        (fragUbo.fragCtrl.z & softenSpellWash) != 0u)
    {
        bool reduced = (fragUbo.fragCtrl.z & reducedFlash) != 0u;
        float gain = 1.0;
        if (v.textureMode == 0u)
        {
            float peak = float(max(rgb8.r, max(rgb8.g, rgb8.b))) / 255.0;
            gain = (reduced ? 0.20 : 0.48) * rcp(1.0 + 1.50 * peak);
        }
        else
        {
            float2 span = max(float2(v.uvBounds.zw - v.uvBounds.xy), float2(1.0, 1.0));
            float2 uv = saturate((v.rawUV - float2(v.uvBounds.xy)) / span);
            float sideFeather = smoothstep(0.0, 0.11, min(uv.x, 1.0 - uv.x));
            float baseFeather = smoothstep(0.0, 0.12, 1.0 - uv.y);
            gain = (reduced ? 0.45 : 0.74) * sideFeather * lerp(1.0, baseFeather, step(1.0, float(v.uvBounds.x)));
        }
        rgb8 = int3(floor(float3(rgb8) * gain + 0.5));
    }
    return rgb8;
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
    bool hwBlend = (fragUbo.fragCtrl.z & 8192u) != 0u;
#ifndef PSX_MSAA_DST
    // Explicit 0-LSB --vanilla fast-path: exact 1:1 15-bit texel fetch, modulation, dither, and blend
    // with zero enhanced branches when all enhanced control flags are clear at 1x scale.
    if ((fragUbo.fragCtrl.z & ~8192u) == 0u && fragUbo.fragCtrl.w <= 1u &&
        (v.tpage & 0x60000u) == 0u)
    {
        bool isSemiTransV = semiTransparentTag(v.vertexColor.a);
        float4 texColorV = float4(1.0, 1.0, 1.0, 0.0);
        if (v.textureMode != 0u)
        {
            bool isPolyV = (v.tpage & 0x2000u) != 0u;
            float2 stableUvV = isPolyV
                ? (v.rawUV + float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0))
                : (v.rawUV + float2(1.0 / 512.0, 1.0 / 512.0));
            texColorV = fetchTexelAt(v, int2(floor(stableUvV)));
            if (!isTexelOpaque(texColorV))
                discard;
        }
        int3 vRgb8 = int3(floor(v.vertexColor.rgb * 255.0 + 0.5));
        int3 rgb8V = vRgb8;
        if (v.textureMode != 0u)
        {
            int3 tex5V = int3(floor(texColorV.rgb * 31.0 + 0.5));
            rgb8V = min((tex5V * vRgb8) >> 4, int3(255, 255, 255));
        }
        bool texStpV = (v.textureMode != 0u) && (texColorV.a >= 0.5);
        bool doBlendV = isSemiTransV && ((v.textureMode == 0u) || texStpV);
        if ((v.dither & 1u) != 0u)
        {
            int dxV = int(fragCoord.x) & 3;
            int dyV = int(fragCoord.y) & 3;
            rgb8V = clamp(rgb8V + int3(kDitherMatrix[dyV][dxV]), int3(0, 0, 0), int3(255, 255, 255));
        }
        int3 c5V = rgb8V >> 3;
        if (hwBlend)
        {
            uint abrV = (v.tpage >> 5u) & 3u;
            if (doBlendV && abrV == 3u)
                c5V = c5V >> 2;
            else if (abrV == 0u && v.textureMode != 0u)
            {
                float outStpV = (fragUbo.fragCtrl.x != 0u || texStpV) ? 1.0 : 0.0;
                float3 outRgbV = float3(c5V) / 31.0;
                return doBlendV ? float4(outRgbV * 0.5, 0.5) : float4(outRgbV, outStpV);
            }
        }
        else if (fragUbo.fragCtrl.y != 0u || doBlendV)
        {
            float4 dstV = texDst.Load(int3(int2(fragCoord.xy), 0));
            if (fragUbo.fragCtrl.y != 0u && dstV.a >= 0.5)
                discard;
            if (doBlendV)
            {
                uint abrV = (v.tpage >> 5u) & 3u;
                int3 b5V = int3(floor(dstV.rgb * 31.0 + 0.5));
                if (abrV == 0u)
                    c5V = (b5V + c5V) >> 1;
                else if (abrV == 1u)
                    c5V = min(int3(31, 31, 31), b5V + c5V);
                else if (abrV == 2u)
                    c5V = max(int3(0, 0, 0), b5V - c5V);
                else
                    c5V = min(int3(31, 31, 31), b5V + (c5V >> 2));
            }
        }
        float outStpV = (fragUbo.fragCtrl.x != 0u || texStpV) ? 1.0 : 0.0;
        return float4(float3(c5V) / 31.0, outStpV);
    }
#endif

    bool color24 = (fragUbo.fragCtrl.z & 1u) != 0u;
    uint texFilter = (fragUbo.fragCtrl.z >> 1u) & 3u;
    uint texScaleShift = (fragUbo.fragCtrl.z >> 3u) & 7u;
    uint ditherOverride = (fragUbo.fragCtrl.z >> 6u) & 3u;
    bool generated = (fragUbo.fragCtrl.z & (1u << 23u)) != 0u;
    bool useMsaa = (fragUbo.fragCtrl.z & 256u) != 0u;
    int ditherOffX = int((fragUbo.fragCtrl.z >> 9u) & 3u);
    uint texPolicy = (fragUbo.fragCtrl.z >> 11u) & 3u;
    bool isOverlay = (fragUbo.fragCtrl.z & 32768u) != 0u;
    uint pixelSmooth = (fragUbo.fragCtrl.z >> 18u) & 3u;
    bool layerPass = (fragUbo.fragCtrl.z & (1u << 28u)) != 0u;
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

    bool isSemiTrans = semiTransparentTag(v.vertexColor.a);
    float4 texColor = float4(1.0, 1.0, 1.0, 0.0);
    float3 emissive = float3(0.0, 0.0, 0.0);
    if (v.textureMode != 0u)
    {
        float2 uvDx = ddx(v.rawUV);
        float2 uvDy = ddy(v.rawUV);
        float2 uvFwidth = abs(uvDx) + abs(uvDy);

        bool isPoly = (v.tpage & 0x2000u) != 0u;
        bool isSpriteQuad = (v.tpage & 0x0400u) != 0u;
        bool isSmart = texPolicy == 3u;
        bool details = (fragUbo.fragCtrl.z & (1u << 20u)) != 0u;
        bool isSmartTerrain = isSmart && isPoly && !isSpriteQuad && !isOverlay && !isSemiTrans;
        bool spriteCell = (v.tpage & kTpageSpriteCell) != 0u;
        bool polygon = isPoly && !((details || spriteCell) && isSpriteQuad);
        bool sprite = !polygon && !isOverlay && all(v.texWindow.xy == 255u);
        // Smart selects terrain reconstruction. It must not replace the chosen
        // sampler on world cells, or treat the font page as character art.
        const uint kPageMask = 31u;
        const uint kFontPage = 15u;
        bool worldCell = sprite && spriteCell && (!isSmart || (v.tpage & kPageMask) != kFontPage);
        uint effectiveFilter = isSmart && !isSmartTerrain && !worldCell ? 3u : texFilter;
        if (worldCell && (fragUbo.fragCtrl.z & (1u << 29u)) != 0u)
            effectiveFilter = 4u;
        bool policyMatch = (texPolicy == 0u) || (texPolicy == 1u && polygon) ||
                           (texPolicy == 2u && !polygon) || isSmart;
        bool useTexFilter = policyMatch && effectiveFilter != 0u && !isSmartTerrain;
        // TexturePolicyApplies uses the same sprite classification on the host.
        // Authored and MMPX texels need no second reconstruction at their native scale.
        float pixelFootprint = max(uvFwidth.x, uvFwidth.y) * float(1u << texScaleShift);
        bool magnifiedSprite = !polygon && !isOverlay && fragUbo.fragCtrl.w > 1u && pixelFootprint < 0.999;
        bool glass = int(round(v.vertexColor.a * 255.0)) == kLightGlassAlpha;
        bool protectInk = (details && !glass) || worldCell;
        bool usePixelSmooth = policyMatch && pixelSmooth > 0u && !isOverlay &&
                              (!protectInk || magnifiedSprite);
        float rscale = float(max(fragUbo.fragCtrl.w, 1u));
        float uvBias = fragUbo.fragCtrl.w > 1u ? (1.0 / 4096.0) : (1.0 / 512.0);
        float2 stableUV = v.rawUV + float2(uvBias, uvBias);
        static const uint kCellFlags = 0x20000u | 0x40000u;
        // A composed pose uses one local canvas even when adjacent cells
        // come from different rows, pages, or mirrored UV ranges.
        bool pose = spriteArt() && generated;
        if (pose)
            v.uvBounds = int4(0, 0, fragUbo.texScaleRect.zw - 1);
        else if ((v.tpage & kCellFlags) != 0u)
            stableUV = resolveAuxStableUV(v, details && !isOverlay);
        else if (isPoly)
        {
            float extra = (v.tpage & 0x10000u) != 0u ? 0.0 : (useMsaa ? rscale : (rscale - 1.0));
            stableUV = v.rawUV + float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0) - 0.5 * extra * (uvDx + uvDy);
        }
        // A cell has no knowledge of the ink on the other side of a join.
        // Generated pixels and filtered CLUT taps must agree with nearest
        // coverage on that outer texel. Replacement artwork owns its edges.
        bool nativeBorder = false;
        if (!pose && spriteCell && sprite && (generated || texScaleShift == 0u))
        {
            int2 texel = int2(floor(stableUV));
            if (generated)
            {
                // The cache rectangle uses wrapped, exclusive cell bounds
                // even when a native-resolution quad carries the end UV.
                int2 cell = int2(resolveTexelAt(v, texel)) - fragUbo.texScaleRect.xy;
                nativeBorder = any(cell <= 0) || any(cell >= fragUbo.texScaleRect.zw - 1);
            }
            else
                nativeBorder = any(texel <= v.uvBounds.xy) || any(texel >= v.uvBounds.zw);
        }
        if (spriteArt() || (texScaleShift > 0u && !nativeBorder))
        {
            int upShift = int(texScaleShift);
            int upScale = 1 << upShift;
            float upScaleF = float(upScale);
            float2 upCenterUV = (isPoly || pose || fragUbo.fragCtrl.w > 1u)
                ? stableUV
                : (v.rawUV + float2(0.5 / rscale + 1.0 / 512.0, 0.5 / rscale + 1.0 / 512.0));
            int2 nearestUp = int2(floor(upCenterUV * upScaleF));
            bool packedMask = (fragUbo.fragCtrl.z & 65536u) != 0u;
            bool brightmap = packedMask
                ? ((fragUbo.fragCtrl.z & 131072u) != 0u && !isOverlay)
                : fragUbo.brightmapKeys.x >= 0;
            // A palette key belongs to one native texel, as in LightMask. Only an
            // authored per-subtexel mask needs to travel through the anisotropic taps.
            bool centerEmission = brightmap && (isSmartTerrain ? details && !packedMask
                                                                : (!useTexFilter || usePixelSmooth));
            TexelBounds ub = makeTexelBounds(v, nearestUp, upScale);
            int2 refUp = ub.center;
            texColor = fetchUpscaledClamped(v, refUp, upScale, upShift, ub.maxTex, centerEmission, emissive);
            if (isSmartTerrain)
            {
                bool filterEmission = brightmap && (packedMask || !details);
                float2 upUv = upCenterUV * upScaleF - float2(0.5, 0.5);
                float2 major;
                int taps;
                computeAnisoAxis(uvDx * upScaleF, uvDy * upScaleF, 8.0 * upScaleF,
                                 major, taps);
                if (!filterEmission && !packedMask && all(v.texWindow == uint4(255, 255, 0, 0)))
                    texColor = scaledTerrain<true>(
                        v, ub, upScale, upShift, upUv, major, taps, details, false, texColor, emissive);
                else
                    texColor = scaledTerrain<false>(
                        v, ub, upScale, upShift, upUv, major, taps, details, filterEmission, texColor, emissive);
                if (centerEmission)
                    emissive = min(emissive, texColor.rgb);
            }
            else if (usePixelSmooth)
            {
                bool reconstructed;
                float2 subUv = clamp(upCenterUV * upScaleF - float2(refUp), float2(0.0, 0.0), float2(1.0, 1.0));
                if (!samplePixelArtSmooth<true>(v, ub, upScale, upShift, subUv, uvFwidth * upScaleF,
                                                pixelSmooth, isSemiTrans, brightmap, protectInk,
                                                texColor, emissive, reconstructed))
                {
                    discard;
                }
                useTexFilter = useTexFilter && worldCell && !reconstructed;
            }
            else if (!useTexFilter && !isTexelOpaque(texColor))
            {
                discard;
            }
            if (useTexFilter)
            {
                float2 upFilterUV = upCenterUV * upScaleF - float2(0.5, 0.5);
                int2 baseUp = int2(floor(upFilterUV));
                float2 f = ComputeFilterFrac(upFilterUV, float2(baseUp), effectiveFilter,
                                             uvFwidth * upScaleF, spriteCell && sprite && generated);
                if ((f.x <= 0.0 || f.x >= 1.0) && (f.y <= 0.0 || f.y >= 1.0))
                {
                    int2 singleTap = baseUp + int2(f.x >= 1.0 ? 1 : 0, f.y >= 1.0 ? 1 : 0);
                    if (any(singleTap != nearestUp) || brightmap)
                    {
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
        }
        else
        {
            int2 nearestCoord = int2(floor(stableUV));
            texColor = fetchTexelAt(v, nearestCoord);
            int2 refCoord = clamp(nearestCoord, v.uvBounds.xy, v.uvBounds.zw);
            if (nativeBorder)
            {
                useTexFilter = false;
                if (!isTexelOpaque(texColor))
                    discard;
                if (fragUbo.brightmapKeys.x >= 0)
                {
                    int word = int(rgb5551ToU16(texColor) & 0x7fffu);
                    if (any(int4(word, word, word, word) == fragUbo.brightmapKeys))
                        emissive = texColor.rgb;
                }
            }
            else if (isSmartTerrain)
            {
                float2 filterUV = stableUV - float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0);
                float2 major;
                int taps;
                computeAnisoAxis(uvDx, uvDy, 8.0, major, taps);
                float3 accum = float3(0.0, 0.0, 0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                float invTaps = 1.0 / float(taps);
                for (int i = 0; i < taps; ++i)
                {
                    float tFrac = (float(i) + 0.5) * invTaps - 0.5;
                    float4 tapCol;
                    float tapCov;
                    if (sampleVramBilinear(v, filterUV + major * tFrac, refCoord, tapCol, tapCov))
                    {
                        accum += tapCol.rgb * tapCov;
                        stpAccum += tapCol.a * tapCov;
                        covSum += tapCov;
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
                bool reconstructed;
                float2 subUv = clamp(stableUV - float2(refCoord), float2(0.0, 0.0), float2(1.0, 1.0));
                TexelBounds bounds = makeTexelBounds(v, refCoord, 1);
                if (!samplePixelArtSmooth<false>(v, bounds, 1, 0, subUv, uvFwidth, pixelSmooth,
                                                 isSemiTrans, false, protectInk, texColor, emissive, reconstructed))
                {
                    discard;
                }
                useTexFilter = useTexFilter && worldCell && !reconstructed;
            }
            else if (!useTexFilter && !isTexelOpaque(texColor))
            {
                discard;
            }
            if (useTexFilter)
            {
                float2 filterUV = (isPoly || fragUbo.fragCtrl.w > 1u)
                    ? (stableUV - float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0))
                    : (v.rawUV + float2(0.5 / rscale - 0.5, 0.5 / rscale - 0.5));
                int2 baseUV = int2(floor(filterUV));
                float2 f = ComputeFilterFrac(filterUV, float2(baseUV), effectiveFilter,
                                             uvFwidth, spriteCell && sprite);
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

    bool texStp = (v.textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((v.textureMode == 0u) || texStp);
    rgb8 = applyDrawColorMod(v, rgb8, doBlend, generated, texScaleShift);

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

    if (layerPass)
    {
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
    }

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
    if ((fragUbo.fragCtrl.z & kWorldCoverageBit) != 0u && !doBlend && !hwBlend)
    {
        float tag = v.vertexColor.a * 255.0;
        bool actor = isActorTag(isSemiTrans ? tag + kSemiActorOffset : tag);
        if (actor && spriteFloor(fragUbo.floors, fragCoord.xy, v.vInvViewDepth) > 0.0)
            actor = false;
        float marker = actor ? kActorSample : kScenerySample;
        outStp = outStp > 0.5 ? 1.0 - marker : marker;
    }
    return float4(outRgb, outStp);
}
