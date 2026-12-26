#version 450
#extension GL_GOOGLE_include_directive : require

#include "psx_texel.glsl"

#ifdef PSX_MSAA_DST
layout(set = 2, binding = 1) uniform sampler2DMS texDst;
#else
layout(set = 2, binding = 1) uniform sampler2D texDst;
#endif
layout(set = 2, binding = 2) uniform sampler2D texUpscaled;

const mat4 ditherMatrix = mat4(
    -4.0, +0.0, -3.0, +1.0,
    +2.0, -2.0, +3.0, -1.0,
    -3.0, +1.0, -4.0, +0.0,
    +3.0, -1.0, +2.0, -2.0);

vec4 fetchTexelAt(ivec2 coord)
{
    return fetchResolvedTexel(ivec2(resolveTexelAt(coord)));
}

ivec2 clampUpTapToPage(ivec2 tap, ivec2 refUp, int scale)
{
    ivec2 minUp = uvBounds.xy * scale;
    ivec2 maxUp = (uvBounds.zw + ivec2(1)) * scale - ivec2(1);
    ivec2 clamped = clamp(tap, minUp, maxUp);
    int pageSpan = 256 * scale;
    ivec2 pageOrigin = refUp & ~(pageSpan - 1);
    return clamp(clamped, pageOrigin, pageOrigin + ivec2(pageSpan - 1));
}

vec4 fetchUpscaledTexelAt(ivec2 upCoord, int scale, int shift, bool brightmap, out vec3 emissive)
{
    ivec2 minUp = uvBounds.xy * scale;
    ivec2 maxUp = (uvBounds.zw + ivec2(1)) * scale - ivec2(1);
    ivec2 clamped = clamp(upCoord, minUp, maxUp);
    ivec2 coarse = clamped >> shift;
    ivec2 sub = clamped & (scale - 1);
    ivec2 resolved = ivec2(((uvec2(coarse) & 255u) & texWindow.xy) | texWindow.zw);
    ivec2 maxTex = texScaleRect.zw * scale - ivec2(1);
    ivec2 pos = clamp((resolved - texScaleRect.xy) * scale + sub, ivec2(0), maxTex);
    vec4 color = texelFetch(texUpscaled, pos, 0);
    emissive = vec3(0.0);
    if ((fragCtrl.z & 65536u) != 0u)
    {
        if (brightmap)
            emissive = color.rgb * maskIntensity(color.a);
        color.a = color.a >= 0.5 ? 1.0 : 0.0;
    }
    else if (brightmap)
    {
        // Use the source texel behind this cached sample, after sprite and page clamping.
        // Matching the filtered color itself would change the material as the camera moves.
        ivec2 original = texScaleRect.xy + (pos >> shift);
        uint word = rgb5551ToU16(fetchResolvedTexel(original));
        if (word != 0u && any(equal(ivec4(int(word & 0x7fffu)), brightmapKeys)))
        {
            emissive = color.rgb;
        }
    }
    return color;
}

vec4 maskedBilinearWeights(vec4 c00, vec4 c10, vec4 c01, vec4 c11, vec2 f,
                           bool filterStp, bool wantStp)
{
    vec4 raw = vec4((1.0 - f.x) * (1.0 - f.y),
                    f.x * (1.0 - f.y),
                    (1.0 - f.x) * f.y,
                    f.x * f.y);
    bvec4 opaque = bvec4(isTexelOpaque(c00), isTexelOpaque(c10),
                         isTexelOpaque(c01), isTexelOpaque(c11));
    if (filterStp)
    {
        bvec4 stpMatch = bvec4((c00.a >= 0.5) == wantStp, (c10.a >= 0.5) == wantStp,
                               (c01.a >= 0.5) == wantStp, (c11.a >= 0.5) == wantStp);
        opaque = bvec4(opaque.x && stpMatch.x, opaque.y && stpMatch.y,
                       opaque.z && stpMatch.z, opaque.w && stpMatch.w);
    }
    return mix(vec4(0.0), raw, opaque);
}

bool pickWantStp(vec4 c00, vec4 c10, vec4 c01, vec4 c11, vec4 opaqueW)
{
    vec4 stp1Mask = vec4(c00.a >= 0.5 ? 1.0 : 0.0,
                         c10.a >= 0.5 ? 1.0 : 0.0,
                         c01.a >= 0.5 ? 1.0 : 0.0,
                         c11.a >= 0.5 ? 1.0 : 0.0);
    float stp1W = dot(opaqueW, stp1Mask);
    float stp0W = dot(opaqueW, 1.0 - stp1Mask);
    return stp1W >= stp0W;
}

bool blendFilteredTaps(vec4 c00, vec4 c10, vec4 c01, vec4 c11, vec2 f, bool isSemiTrans,
                       inout vec4 texColor, out vec4 weights)
{
    vec4 opaqueW = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(opaqueW, vec4(1.0));
    if (totalOpaqueW < 0.5)
    {
        return false;
    }
    vec4 w = opaqueW;
    float totalW = totalOpaqueW;
    float outAlpha = texColor.a;
    if (isSemiTrans)
    {
        bool wantStp = isTexelOpaque(texColor)
                           ? (texColor.a >= 0.5)
                           : pickWantStp(c00, c10, c01, c11, opaqueW);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        totalW = dot(w, vec4(1.0));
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
    vec3 blended = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / totalW;
    texColor = vec4(blended, outAlpha);
    weights = w / totalW;
    return true;
}

vec2 ComputeFilterFrac(vec2 p, vec2 base, uint texFilter, vec2 dudv)
{
    vec2 f = clamp(p - base, vec2(0.0), vec2(1.0));
    if (texFilter == 2u)
    {
        vec2 footprint = max(dudv, vec2(1.0 / 64.0));
        vec2 sharpness = clamp(vec2(0.5) / footprint, vec2(1.0), vec2(16.0));
        return clamp((f - 0.5) * sharpness + 0.5, 0.0, 1.0);
    }
    if (texFilter == 3u)
    {
        vec2 seam = base + vec2(0.5);
        return clamp((p - seam) / max(dudv, vec2(1.0 / 64.0)) + vec2(0.5), 0.0, 1.0);
    }
    return f;
}

vec3 applySmartCas(vec3 e, vec4 b, vec4 d, vec4 f, vec4 h)
{
    vec3 nb = isTexelOpaque(b) ? b.rgb : e;
    vec3 nd = isTexelOpaque(d) ? d.rgb : e;
    vec3 nf = isTexelOpaque(f) ? f.rgb : e;
    vec3 nh = isTexelOpaque(h) ? h.rgb : e;
    vec3 mn = min(min(min(nd, e), min(nf, nb)), nh);
    vec3 mx = max(max(max(nd, e), max(nf, nb)), nh);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
    const float peak = -1.0 / 6.5;
    vec3 w = amp * peak;
    return clamp(((nb + nd + nf + nh) * w + e) / (1.0 + 4.0 * w), vec3(0.0), vec3(1.0));
}

bool sampleVramBilinear(vec2 uv, ivec2 refCoord, bool isSemiTrans, out vec4 outColor,
                        out float outCov)
{
    ivec2 baseUV = ivec2(floor(uv));
    vec2 f = clamp(uv - vec2(baseUV), vec2(0.0), vec2(1.0));
    vec4 c00 = fetchTexelAt(clampTapToPage(baseUV, refCoord));
    vec4 c10 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 0), refCoord));
    vec4 c01 = fetchTexelAt(clampTapToPage(baseUV + ivec2(0, 1), refCoord));
    vec4 c11 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 1), refCoord));
    vec4 w = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(w, vec4(1.0));
    if (totalOpaqueW <= 1e-4)
    {
        outCov = 0.0;
        outColor = vec4(0.0);
        return false;
    }
    float stp;
    if (isSemiTrans)
    {
        bool wantStp = pickWantStp(c00, c10, c01, c11, w);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        outCov = dot(w, vec4(1.0));
        if (outCov <= 1e-4)
        {
            outColor = vec4(0.0);
            return false;
        }
        stp = wantStp ? 1.0 : 0.0;
    }
    else
    {
        outCov = totalOpaqueW;
        stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    }
    vec3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = vec4(rgb, stp);
    return true;
}

bool sampleUpscaledBilinear(vec2 upUv, ivec2 refUp, int upScale, int upShift, bool brightmap,
                            bool isSemiTrans, out vec4 outColor, out vec3 outEmissive,
                            out float outCov)
{
    ivec2 baseUp = ivec2(floor(upUv));
    vec2 f = clamp(upUv - vec2(baseUp), vec2(0.0), vec2(1.0));
    vec3 e00, e10, e01, e11;
    vec4 c00 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp, refUp, upScale), upScale, upShift, brightmap, e00);
    vec4 c10 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 0), refUp, upScale), upScale, upShift, brightmap, e10);
    vec4 c01 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(0, 1), refUp, upScale), upScale, upShift, brightmap, e01);
    vec4 c11 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 1), refUp, upScale), upScale, upShift, brightmap, e11);
    vec4 w = maskedBilinearWeights(c00, c10, c01, c11, f, false, false);
    float totalOpaqueW = dot(w, vec4(1.0));
    if (totalOpaqueW <= 1e-4)
    {
        outCov = 0.0;
        outColor = vec4(0.0);
        outEmissive = vec3(0.0);
        return false;
    }
    float stp;
    if (isSemiTrans)
    {
        bool wantStp = pickWantStp(c00, c10, c01, c11, w);
        w = maskedBilinearWeights(c00, c10, c01, c11, f, true, wantStp);
        outCov = dot(w, vec4(1.0));
        if (outCov <= 1e-4)
        {
            outColor = vec4(0.0);
            outEmissive = vec3(0.0);
            return false;
        }
        stp = wantStp ? 1.0 : 0.0;
    }
    else
    {
        outCov = totalOpaqueW;
        stp = (c00.a * w.x + c10.a * w.y + c01.a * w.z + c11.a * w.w) / outCov;
    }
    vec3 rgb = (c00.rgb * w.x + c10.rgb * w.y + c01.rgb * w.z + c11.rgb * w.w) / outCov;
    outColor = vec4(rgb, stp);
    outEmissive = brightmap ? ((e00 * w.x + e10 * w.y + e01 * w.z + e11 * w.w) / outCov) : vec3(0.0);
    return true;
}

void computeAnisoAxis(vec2 dx, vec2 dy, float maxFootprint, out vec2 major, out int taps)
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

const float kCornerInvScale = 0.3333333;
const float kCornerPairMax = 0.16 / kCornerInvScale;
const float kCornerPairMaxSq = kCornerPairMax * kCornerPairMax;
const float kCornerSim = 0.12 / kCornerInvScale;
const float kCornerSimSq = kCornerSim * kCornerSim;
const float kCornerEdgeGap = 0.06 / kCornerInvScale;
const float kCornerEdgeGapSq = kCornerEdgeGap * kCornerEdgeGap;

float perceptualColorDistSq(vec3 a, vec3 b)
{
    vec3 d = a - b;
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

bool cornerPairValid(vec4 cE, bool centerOpaque, vec4 cA, vec4 cB, float dEASq, bool isSemiTrans)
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

vec4 applyCornerBlend(vec4 cE, bool centerOpaque, vec4 cA, vec4 cB, float dCorner, float radius,
                      float aa)
{
    vec3 midRgb = 0.5 * (cA.rgb + cB.rgb);
    if (!centerOpaque)
        return vec4(midRgb, cA.a >= 0.5 ? 1.0 : 0.0);
    float t = 1.0 - smoothstep(radius - aa, radius + aa, dCorner);
    return vec4(mix(cE.rgb, midRgb, t), cE.a);
}

// Analytical 3x3 perceptual diagonal corner-rounding for interior corners and exterior sprite
// silhouettes while preserving 1px checkerboard details (eyes, pupils, ink tips).
// Exits before neighbor fetches outside the active quadrant corner band and stops after the
// minimum taps needed to reject flat interiors, straight edges, and non-matching diagonals.
bool samplePixelArtSmoothVram(ivec2 refCoord, vec2 subUv, vec2 uvFwidth, uint level,
                              bool isSemiTrans, inout vec4 texColor)
{
    float radius = pixelSmoothRadius(level);
    float aa = clamp(max(uvFwidth.x, uvFwidth.y) * 0.65, 0.02, 0.22);
    vec2 cornerUv = vec2(subUv.x < 0.5 ? subUv.x : 1.0 - subUv.x,
                         subUv.y < 0.5 ? subUv.y : 1.0 - subUv.y);
    float dCorner = cornerUv.x + cornerUv.y;
    bool centerOpaque = isTexelOpaque(texColor);
    if (dCorner >= (centerOpaque ? radius + aa : radius - aa))
        return centerOpaque;

    int sx = subUv.x < 0.5 ? -1 : 1;
    int sy = subUv.y < 0.5 ? -1 : 1;
    vec4 cA = fetchTexelAt(clampTapToPage(refCoord + ivec2(sx, 0), refCoord));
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

    vec4 cB = fetchTexelAt(clampTapToPage(refCoord + ivec2(0, sy), refCoord));
    if (!cornerPairValid(texColor, centerOpaque, cA, cB, dEASq, isSemiTrans))
        return centerOpaque;

    vec4 cDiag = fetchTexelAt(clampTapToPage(refCoord + ivec2(sx, sy), refCoord));
    if (!centerOpaque)
    {
        if (isTexelOpaque(cDiag))
            return false;
    }
    else if (isTexelOpaque(cDiag) && perceptualColorDistSq(texColor.rgb, cDiag.rgb) < kCornerSimSq)
    {
        vec4 cOppDiag = fetchTexelAt(clampTapToPage(refCoord + ivec2(-sx, -sy), refCoord));
        if (isTexelOpaque(cOppDiag) &&
            perceptualColorDistSq(texColor.rgb, cOppDiag.rgb) < kCornerSimSq)
            return true;
    }
    texColor = applyCornerBlend(texColor, centerOpaque, cA, cB, dCorner, radius, aa);
    return true;
}

bool samplePixelArtSmoothUpscaled(ivec2 refUp, int upScale, int upShift, vec2 subUv, vec2 uvFwidth,
                                  uint level, bool isSemiTrans, inout vec4 texColor)
{
    float radius = pixelSmoothRadius(level);
    float aa = clamp(max(uvFwidth.x, uvFwidth.y) * 0.65, 0.02, 0.22);
    vec2 cornerUv = vec2(subUv.x < 0.5 ? subUv.x : 1.0 - subUv.x,
                         subUv.y < 0.5 ? subUv.y : 1.0 - subUv.y);
    float dCorner = cornerUv.x + cornerUv.y;
    bool centerOpaque = isTexelOpaque(texColor);
    if (dCorner >= (centerOpaque ? radius + aa : radius - aa))
        return centerOpaque;

    int sx = subUv.x < 0.5 ? -1 : 1;
    int sy = subUv.y < 0.5 ? -1 : 1;
    vec3 dummy;
    vec4 cA = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(sx, 0), refUp, upScale), upScale,
                                   upShift, false, dummy);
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

    vec4 cB = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(0, sy), refUp, upScale), upScale,
                                   upShift, false, dummy);
    if (!cornerPairValid(texColor, centerOpaque, cA, cB, dEASq, isSemiTrans))
        return centerOpaque;

    vec4 cDiag = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(sx, sy), refUp, upScale),
                                      upScale, upShift, false, dummy);
    if (!centerOpaque)
    {
        if (isTexelOpaque(cDiag))
            return false;
    }
    else if (isTexelOpaque(cDiag) && perceptualColorDistSq(texColor.rgb, cDiag.rgb) < kCornerSimSq)
    {
        vec4 cOppDiag = fetchUpscaledTexelAt(
            clampUpTapToPage(refUp + ivec2(-sx, -sy), refUp, upScale), upScale, upShift, false,
            dummy);
        if (isTexelOpaque(cOppDiag) &&
            perceptualColorDistSq(texColor.rgb, cOppDiag.rgb) < kCornerSimSq)
            return true;
    }
    texColor = applyCornerBlend(texColor, centerOpaque, cA, cB, dCorner, radius, aa);
    return true;
}

void main()
{
    bool color24 = (fragCtrl.z & 1u) != 0u;
    uint texFilter = (fragCtrl.z >> 1u) & 3u;
    uint texScaleShift = (fragCtrl.z >> 3u) & 7u;
    uint ditherOverride = (fragCtrl.z >> 6u) & 3u;
    bool useMsaa = (fragCtrl.z & 256u) != 0u;
    int ditherOffX = int((fragCtrl.z >> 9u) & 3u);
    uint texPolicy = (fragCtrl.z >> 11u) & 3u;
    bool hwBlend = (fragCtrl.z & 8192u) != 0u;
    bool isOverlay = (fragCtrl.z & 32768u) != 0u;
    uint pixelSmooth = (fragCtrl.z >> 18u) & 3u;
    if ((fragCtrl.z & 16384u) != 0u)
    {
#ifdef PSX_MSAA_DST
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), gl_SampleID);
#else
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), 0);
#endif
        vec3 snapped = floor(dst.rgb * 31.0 + 0.5) / 31.0;
        FragColor = vec4(snapped, dst.a);
        return;
    }

    bool isSemiTrans = vertexColor.a < 0.75;
    vec4 texColor = vec4(1.0, 1.0, 1.0, 0.0);
    vec3 emissive = vec3(0.0);
    if (textureMode != 0u)
    {
        // Compute screen-space UV derivatives once before any dynamic branches.
        vec2 uvDx = dFdx(rawUV);
        vec2 uvDy = dFdy(rawUV);
        vec2 uvFwidth = abs(uvDx) + abs(uvDy);

        bool isPoly = (tpage & 0x2000u) != 0u;
        bool isSpriteQuad = (tpage & 0x0400u) != 0u;
        bool isFontPage = (tpage & 0x1fu) == 0x0fu;
        bool isSmart = texPolicy == 3u;
        bool isSmartTerrain = isSmart && isPoly && !isSpriteQuad && !isFontPage && !isOverlay && !isSemiTrans;
        bool isSmartSprite = isSmart && !isSmartTerrain;
        uint effectiveFilter = isSmartSprite ? 3u : texFilter;
        bool policyMatch = (texPolicy == 0u) || (texPolicy == 1u && isPoly) ||
                           (texPolicy == 2u && !isPoly) || isSmart;
        bool useTexFilter = policyMatch && (effectiveFilter != 0u);
        float rscale = float(max(fragCtrl.w, 1u));
        vec2 stableUV = rawUV + vec2(fragCtrl.w > 1u ? (1.0 / 4096.0) : (1.0 / 512.0));
        if ((tpage & 0x20000u) != 0u)
        {
            bool flippedU = (tpage & 0x0800u) != 0u;
            stableUV =
                rawUV + vec2(flippedU ? (1.0 - 1.0 / 4096.0) : (1.0 / 4096.0), 1.0 / 4096.0);
        }
        else if ((tpage & 0x40000u) != 0u)
        {
            stableUV = rawUV + vec2(0.5 + 1.0 / 4096.0);
        }
        else if (isPoly)
        {
            float extra = (tpage & 0x10000u) != 0u ? 0.0 : (useMsaa ? rscale : (rscale - 1.0));
            stableUV = rawUV + vec2(0.5 + 1.0 / 4096.0) - 0.5 * extra * (uvDx + uvDy);
        }
        if (texScaleShift > 0u)
        {
            int upShift = int(texScaleShift);
            int upScale = 1 << upShift;
            float upScaleF = float(upScale);
            vec2 upCenterUV =
                (isPoly || fragCtrl.w > 1u) ? stableUV : (rawUV + vec2(0.5 / rscale + 1.0 / 512.0));
            ivec2 nearestUp = ivec2(floor(upCenterUV * upScaleF));
            bool panel = (tpage & 0x1fu) == 0x1eu && clut == 0x7e81u;
            bool brightmap = (fragCtrl.z & 65536u) != 0u
                ? ((fragCtrl.z & 131072u) != 0u && !isFontPage && !panel)
                : brightmapKeys.x >= 0;
            texColor = fetchUpscaledTexelAt(nearestUp, upScale, upShift,
                                            brightmap && !useTexFilter && !isSmartTerrain, emissive);
            ivec2 minUp = uvBounds.xy * upScale;
            ivec2 maxUp = (uvBounds.zw + ivec2(1)) * upScale - ivec2(1);
            ivec2 refUp = clamp(nearestUp, minUp, maxUp);
            if (isSmartTerrain)
            {
                // Smart Hybrid 3D terrain: up to 8x analytical anisotropic filter + subtle CAS.
                vec2 upUv = upCenterUV * upScaleF - vec2(0.5);
                vec2 major;
                int taps;
                computeAnisoAxis(uvDx * upScaleF, uvDy * upScaleF, 8.0 * upScaleF, major, taps);
                vec3 accum = vec3(0.0);
                vec3 emAccum = vec3(0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                if (taps == 1)
                {
                    vec4 tapCol;
                    vec3 tapEm;
                    float tapCov;
                    if (sampleUpscaledBilinear(upUv, refUp, upScale, upShift,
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
                        float frac = (float(i) + 0.5) * invTaps - 0.5;
                        vec4 tapCol;
                        vec3 tapEm;
                        float tapCov;
                        if (sampleUpscaledBilinear(upUv + major * frac, refUp, upScale, upShift,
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
                vec3 filtered = accum / covSum;
                float outAlpha = !isTexelOpaque(texColor)
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                vec3 dummy;
                vec4 b = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(0, -1), refUp, upScale), upScale, upShift, false, dummy);
                vec4 d = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(-1, 0), refUp, upScale), upScale, upShift, false, dummy);
                vec4 f = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(1, 0), refUp, upScale), upScale, upShift, false, dummy);
                vec4 h = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(0, 1), refUp, upScale), upScale, upShift, false, dummy);
                texColor = vec4(applySmartCas(filtered, b, d, f, h), outAlpha);
                if (brightmap)
                {
                    emissive = emAccum / covSum;
                }
            }
            else if (pixelSmooth > 0u && !isFontPage && !isOverlay)
            {
                vec2 subUv = clamp(upCenterUV * upScaleF - vec2(refUp), vec2(0.0), vec2(1.0));
                if (!samplePixelArtSmoothUpscaled(refUp, upScale, upShift, subUv, uvFwidth * upScaleF,
                                                  pixelSmooth, isSemiTrans, texColor))
                {
                    discard;
                }
            }
            else if (useTexFilter)
            {
                vec2 upFilterUV = upCenterUV * upScaleF - vec2(0.5);
                ivec2 baseUp = ivec2(floor(upFilterUV));
                vec2 f = ComputeFilterFrac(upFilterUV, vec2(baseUp), effectiveFilter, uvFwidth * upScaleF);
                vec3 e00, e10, e01, e11;
                vec4 c00 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp, refUp, upScale), upScale, upShift, brightmap, e00);
                vec4 c10 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 0), refUp, upScale), upScale, upShift, brightmap, e10);
                vec4 c01 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(0, 1), refUp, upScale), upScale, upShift, brightmap, e01);
                vec4 c11 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 1), refUp, upScale), upScale, upShift, brightmap, e11);
                vec4 weights;
                if (!blendFilteredTaps(c00, c10, c01, c11, f, isSemiTrans, texColor, weights))
                {
                    discard;
                }
                if (brightmap)
                {
                    emissive = e00 * weights.x + e10 * weights.y + e01 * weights.z + e11 * weights.w;
                }
            }
            else if (!isTexelOpaque(texColor))
            {
                discard;
            }
        }
        else
        {
            ivec2 nearestCoord = ivec2(floor(stableUV));
            texColor = fetchTexelAt(nearestCoord);
            ivec2 refCoord = clamp(nearestCoord, uvBounds.xy, uvBounds.zw);
            if (isSmartTerrain)
            {
                // Smart Hybrid 3D terrain (paletted/unscaled): up to 8x analytical AF + CAS.
                vec2 filterUV = stableUV - vec2(0.5 + 1.0 / 4096.0);
                vec2 major;
                int taps;
                computeAnisoAxis(uvDx, uvDy, 8.0, major, taps);
                vec3 accum = vec3(0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                if (taps == 1)
                {
                    vec4 tapCol;
                    float tapCov;
                    if (sampleVramBilinear(filterUV, refCoord, isSemiTrans, tapCol, tapCov))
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
                        float frac = (float(i) + 0.5) * invTaps - 0.5;
                        vec4 tapCol;
                        float tapCov;
                        if (sampleVramBilinear(filterUV + major * frac, refCoord, isSemiTrans, tapCol, tapCov))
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
                vec3 filtered = accum / covSum;
                float outAlpha = !isTexelOpaque(texColor)
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                vec4 b = fetchTexelAt(clampTapToPage(refCoord + ivec2(0, -1), refCoord));
                vec4 d = fetchTexelAt(clampTapToPage(refCoord + ivec2(-1, 0), refCoord));
                vec4 f = fetchTexelAt(clampTapToPage(refCoord + ivec2(1, 0), refCoord));
                vec4 h = fetchTexelAt(clampTapToPage(refCoord + ivec2(0, 1), refCoord));
                texColor = vec4(applySmartCas(filtered, b, d, f, h), outAlpha);
            }
            else if (pixelSmooth > 0u && !isFontPage && !isOverlay)
            {
                vec2 subUv = clamp(stableUV - vec2(refCoord), vec2(0.0), vec2(1.0));
                if (!samplePixelArtSmoothVram(refCoord, subUv, uvFwidth, pixelSmooth, isSemiTrans,
                                              texColor))
                {
                    discard;
                }
            }
            else if (useTexFilter)
            {
                vec2 filterUV = (isPoly || fragCtrl.w > 1u)
                    ? (stableUV - vec2(0.5 + 1.0 / 4096.0))
                    : (rawUV + vec2(0.5 / rscale - 0.5));
                ivec2 baseUV = ivec2(floor(filterUV));
                vec2 f = ComputeFilterFrac(filterUV, vec2(baseUV), effectiveFilter, uvFwidth);
                vec4 c00 = fetchTexelAt(clampTapToPage(baseUV, refCoord));
                vec4 c10 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 0), refCoord));
                vec4 c01 = fetchTexelAt(clampTapToPage(baseUV + ivec2(0, 1), refCoord));
                vec4 c11 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 1), refCoord));
                vec4 weights;
                if (!blendFilteredTaps(c00, c10, c01, c11, f, isSemiTrans, texColor, weights))
                {
                    discard;
                }
            }
            else if (!isTexelOpaque(texColor))
            {
                discard;
            }
        }
    }

    ivec3 col8 = ivec3(floor(vertexColor.rgb * 255.0 + 0.5));
    ivec3 rgb8;
    if (textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        // Preserve fractional Gouraud lighting until after texture modulation.
        vec3 lit = texColor.rgb * vertexColor.rgb * (255.0 * 255.0 / 128.0);
        lit += emissive * max(vec3(0.0), 128.0 - vertexColor.rgb * 255.0) * (255.0 / 128.0);
        rgb8 = min(ivec3(floor(lit + 0.5)), ivec3(255));
    }
    else
    {
        ivec3 tex5 = ivec3(floor(texColor.rgb * 31.0 + 0.5));
        ivec3 emissive5 = ivec3(floor(emissive * 31.0 + 0.5));
        ivec3 light = tex5 * col8 + emissive5 * max(ivec3(0), 128 - col8);
        rgb8 = min(light >> 4, ivec3(255));
    }

    bool applyDither =
        (ditherOverride == 2u && (dither & 2u) != 0u) || (ditherOverride == 0u && (dither & 1u) != 0u);
    if (applyDither && !color24)
    {
        int scale = max(int(fragCtrl.w), 1);
        int dx = ((int(gl_FragCoord.x) / scale) - ditherOffX) & 3;
        int dy = (int(gl_FragCoord.y) / scale) & 3;
        rgb8 = clamp(rgb8 + ivec3(int(ditherMatrix[dy][dx])), ivec3(0), ivec3(255));
    }
    ivec3 c5 = rgb8 >> 3;

    bool texStp = (textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((textureMode == 0u) || texStp);

#ifdef PSX_LAYER_PASS
    uint layerAbr = (tpage >> 5u) & 3u;
    vec3 layerRgb = color24 ? (vec3(rgb8) / 255.0) : (vec3(c5) / 31.0);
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
    FragColor = vec4(layerRgb, layerAlpha);
#else
    if (hwBlend)
    {
        uint abr = (tpage >> 5u) & 3u;
        if (doBlend && abr == 3u)
        {
            rgb8 = rgb8 >> 2;
            c5 = c5 >> 2;
        }
        else if (abr == 0u && textureMode != 0u)
        {
            float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
            vec3 outRgb = color24 ? (vec3(rgb8) / 255.0) : (vec3(c5) / 31.0);
            FragColor = doBlend ? vec4(outRgb * 0.5, 0.5) : vec4(outRgb, outStp);
            return;
        }
    }
    else if (fragCtrl.y != 0u || doBlend)
    {
#ifdef PSX_MSAA_DST
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), gl_SampleID);
#else
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), 0);
#endif
        if (fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard;
        }
        if (doBlend)
        {
            uint abr = (tpage >> 5u) & 3u;
            if (color24)
            {
                ivec3 b8 = ivec3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(ivec3(255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(ivec3(0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(ivec3(255), b8 + (rgb8 >> 2));
                }
            }
            else
            {
                ivec3 b5 = ivec3(floor(dst.rgb * 31.0 + 0.5));
                if (abr == 0u)
                {
                    c5 = (b5 + c5) >> 1;
                }
                else if (abr == 1u)
                {
                    c5 = min(ivec3(31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(ivec3(0), b5 - c5);
                }
                else
                {
                    c5 = min(ivec3(31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    vec3 outRgb = color24 ? (vec3(rgb8) / 255.0) : (vec3(c5) / 31.0);
    FragColor = vec4(outRgb, outStp);
#endif
}
