import color_space;

struct BattleRevealIn
{
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D texBattleActor;

struct BattleRevealUboData
{
    float4 srcRect;
    float4 maskRect;
    float4 params;
};

[[vk::binding(0, 3)]] ConstantBuffer<BattleRevealUboData> battleRevealUbo;

bool isOpaqueOccluderAlpha(float a)
{
    return a > 0.91 && abs(a - (253.0 / 255.0)) > 0.003;
}

bool hasUiNeighbor(int2 px, int2 maxPx)
{
    return mask.Load(int3(clamp(px + int2(-1, 0), int2(0, 0), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(clamp(px + int2(1, 0), int2(0, 0), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(clamp(px + int2(0, -1), int2(0, 0), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(clamp(px + int2(0, 1), int2(0, 0), maxPx), 0)).a < 0.1;
}

float occluderCoverage(float2 mp, int2 maxPx)
{
    int2 basePx = int2(floor(mp - 0.5));
    float2 f = clamp(mp - 0.5 - float2(basePx), float2(0.0, 0.0), float2(1.0, 1.0));
    float o00 = isOpaqueOccluderAlpha(mask.Load(int3(clamp(basePx, int2(0, 0), maxPx), 0)).a) ? 1.0 : 0.0;
    float o10 = isOpaqueOccluderAlpha(mask.Load(int3(clamp(basePx + int2(1, 0), int2(0, 0), maxPx), 0)).a) ? 1.0 : 0.0;
    float o01 = isOpaqueOccluderAlpha(mask.Load(int3(clamp(basePx + int2(0, 1), int2(0, 0), maxPx), 0)).a) ? 1.0 : 0.0;
    float o11 = isOpaqueOccluderAlpha(mask.Load(int3(clamp(basePx + int2(1, 1), int2(0, 0), maxPx), 0)).a) ? 1.0 : 0.0;
    return lerp(lerp(o00, o10, f.x), lerp(o01, o11, f.x), f.y);
}

// Separate party (~0.5 alpha) and enemy (~1.0 alpha) texels strictly so edges never cross-bleed.
float sideMaskAt(int2 px, int2 maxPx, bool party)
{
    float a = texBattleActor.Load(int3(clamp(px, int2(0, 0), maxPx), 0)).a;
    if (party)
        return (a >= 0.25 && a < 0.8) ? 1.0 : 0.0;
    return (a >= 0.8) ? 1.0 : 0.0;
}

float sampleSideBilinear(float2 ap, int2 maxPx, bool party)
{
    float2 p = ap - 0.5;
    int2 b = int2(floor(p));
    float2 f = clamp(p - float2(b), float2(0.0, 0.0), float2(1.0, 1.0));
    float s00 = sideMaskAt(b, maxPx, party);
    float s10 = sideMaskAt(b + int2(1, 0), maxPx, party);
    float s01 = sideMaskAt(b + int2(0, 1), maxPx, party);
    float s11 = sideMaskAt(b + int2(1, 1), maxPx, party);
    return lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);
}

void sampleBothSidesAndColor(float2 ap, int2 maxPx, out float partyCov, out float enemyCov,
                             out float3 partyRgb, out float3 enemyRgb)
{
    float2 p = ap - 0.5;
    int2 b = int2(floor(p));
    float2 f = clamp(p - float2(b), float2(0.0, 0.0), float2(1.0, 1.0));
    float wx0 = 1.0 - f.x;
    float wx1 = f.x;
    float wy0 = 1.0 - f.y;
    float wy1 = f.y;
    float4 t00 = texBattleActor.Load(int3(clamp(b, int2(0, 0), maxPx), 0));
    float4 t10 = texBattleActor.Load(int3(clamp(b + int2(1, 0), int2(0, 0), maxPx), 0));
    float4 t01 = texBattleActor.Load(int3(clamp(b + int2(0, 1), int2(0, 0), maxPx), 0));
    float4 t11 = texBattleActor.Load(int3(clamp(b + int2(1, 1), int2(0, 0), maxPx), 0));
    float w00 = wx0 * wy0;
    float w10 = wx1 * wy0;
    float w01 = wx0 * wy1;
    float w11 = wx1 * wy1;
    float p00 = (t00.a >= 0.25 && t00.a < 0.8) ? w00 : 0.0;
    float p10 = (t10.a >= 0.25 && t10.a < 0.8) ? w10 : 0.0;
    float p01 = (t01.a >= 0.25 && t01.a < 0.8) ? w01 : 0.0;
    float p11 = (t11.a >= 0.25 && t11.a < 0.8) ? w11 : 0.0;
    float e00 = (t00.a >= 0.8) ? w00 : 0.0;
    float e10 = (t10.a >= 0.8) ? w10 : 0.0;
    float e01 = (t01.a >= 0.8) ? w01 : 0.0;
    float e11 = (t11.a >= 0.8) ? w11 : 0.0;
    partyCov = p00 + p10 + p01 + p11;
    enemyCov = e00 + e10 + e01 + e11;
    partyRgb = partyCov > 0.001
                   ? (t00.rgb * p00 + t10.rgb * p10 + t01.rgb * p01 + t11.rgb * p11) / partyCov
                   : float3(0.0, 0.0, 0.0);
    enemyRgb = enemyCov > 0.001
                   ? (t00.rgb * e00 + t10.rgb * e10 + t01.rgb * e01 + t11.rgb * e11) / enemyCov
                   : float3(0.0, 0.0, 0.0);
}

// Continuous Scharr gradient on the separated side coverage reconstructs smooth AA contours.
float2 smoothSideOutline(float2 ap, int2 maxPx, bool party, float centerCov)
{
    float stepPx = 1.0;
    float tl = sampleSideBilinear(ap + float2(-stepPx, -stepPx), maxPx, party);
    float tc = sampleSideBilinear(ap + float2(0.0, -stepPx), maxPx, party);
    float tr = sampleSideBilinear(ap + float2(stepPx, -stepPx), maxPx, party);
    float ml = sampleSideBilinear(ap + float2(-stepPx, 0.0), maxPx, party);
    float mr = sampleSideBilinear(ap + float2(stepPx, 0.0), maxPx, party);
    float bl = sampleSideBilinear(ap + float2(-stepPx, stepPx), maxPx, party);
    float bc = sampleSideBilinear(ap + float2(0.0, stepPx), maxPx, party);
    float br = sampleSideBilinear(ap + float2(stepPx, stepPx), maxPx, party);

    float gx = (3.0 * (tr - tl) + 10.0 * (mr - ml) + 3.0 * (br - bl)) / 16.0;
    float gy = (3.0 * (bl - tl) + 10.0 * (bc - tc) + 3.0 * (br - tr)) / 16.0;
    float grad = length(float2(gx, gy));
    float rim = smoothstep(0.18, 0.62, grad) * smoothstep(0.08, 0.55, centerCov);

    float wideStep = 2.0;
    float ringMin = min(min(sampleSideBilinear(ap + float2(-wideStep, 0.0), maxPx, party),
                            sampleSideBilinear(ap + float2(wideStep, 0.0), maxPx, party)),
                        min(sampleSideBilinear(ap + float2(0.0, -wideStep), maxPx, party),
                            sampleSideBilinear(ap + float2(0.0, wideStep), maxPx, party)));
    float innerBevel = smoothstep(0.15, 0.78, centerCov - ringMin) * (1.0 - rim * 0.5);
    return float2(rim, innerBevel);
}

[shader("fragment")]
float4 main(BattleRevealIn input) : SV_Target0
{
    float2 invSceneSize = 1.0 / max(float2(texSize2D(scene)), float2(1.0, 1.0));
    float2 sceneUv = clamp(battleRevealUbo.srcRect.xy + input.vUv * battleRevealUbo.srcRect.zw,
                           battleRevealUbo.srcRect.xy + float2(0.5, 0.5),
                           battleRevealUbo.srcRect.xy + battleRevealUbo.srcRect.zw - float2(0.5, 0.5)) *
                     invSceneSize;
    float4 base = scene.SampleLevel(sceneUv, 0.0);
    float4 result = base;

    int mode = int(battleRevealUbo.params.x + 0.5);
    if (mode <= 0)
        return result;

    float2 p = input.vUv * battleRevealUbo.maskRect.zw;
    int2 maskSize = texSize2D(mask);
    int2 maskMax = max(maskSize - int2(1, 1), int2(0, 0));
    int2 actorSize = texSize2D(texBattleActor);
    int2 actorMax = max(actorSize - int2(1, 1), int2(0, 0));
    float2 mp = battleRevealUbo.maskRect.xy + p;
    float2 ap = mp;
    int2 px = clamp(int2(mp), int2(0, 0), maskMax);

    // Reject non-occluders and UI pixels on the single center mask fetch before neighbor checks.
    float4 maskTex = mask.Load(int3(px, 0));
    if (maskTex.a < 0.1 || !isOpaqueOccluderAlpha(maskTex.a) || max3(maskTex.rgb) > 0.04)
        return result;

    // Keep 1-texel UI borders completely untouched.
    if (hasUiNeighbor(px, maskMax))
        return result;

    float partyCov;
    float enemyCov;
    float3 partyRgb;
    float3 enemyRgb;
    sampleBothSidesAndColor(ap, actorMax, partyCov, enemyCov, partyRgb, enemyRgb);
    float cov = max(partyCov, enemyCov);
    if (cov < 0.02)
        return result;

    bool linearIn = battleRevealUbo.params.y > 0.5;
    if (linearIn)
        base.rgb = sceneRgb(base.rgb);
    bool isParty = partyCov >= enemyCov;
    float3 actorRgb = isParty ? partyRgb : enemyRgb;
    float occFade = smoothstep(0.15, 0.85, occluderCoverage(mp, maskMax));
    float alphaAA = smoothstep(0.04, 0.88, cov) * occFade;

    // Party: deep sapphire-to-azure fill, luminous ice-cyan rim, midnight contrast keyline.
    // Enemy: deep crimson-to-ember fill, vivid amber-vermilion rim, dark crimson keyline.
    float3 fillDark = isParty ? float3(0.08, 0.24, 0.56) : float3(0.46, 0.08, 0.09);
    float3 fillLight = isParty ? float3(0.24, 0.66, 0.98) : float3(0.96, 0.34, 0.16);
    float3 rimColor = isParty ? float3(0.46, 0.93, 1.00) : float3(1.00, 0.54, 0.22);
    float3 keyline = isParty ? float3(0.03, 0.09, 0.22) : float3(0.18, 0.03, 0.04);

    float2 outline = smoothSideOutline(ap, actorMax, isParty, cov);
    float rim = outline.x;
    float innerBevel = outline.y;
    float bgLuma = luma709(clamp(base.rgb, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)));
    float brightBgBoost = smoothstep(0.45, 0.90, bgLuma);
    float hdrRimGain = battleRevealUbo.params.w > 0.5 ? 1.08 : 1.0;

    static const float kOutlineFillMin = 0.50;
    static const float kOutlineFillMax = 0.62;
    static const float kOutlineBevelMin = 0.14;
    static const float kOutlineBevelMax = 0.24;
    static const float kOutlineKeylineBoost = 0.12;
    static const float kOutlineRimStrength = 0.54;
    static const float kTranslucentTintStrength = 0.30;
    static const float kTranslucentTintMix = 0.18;
    static const float kTranslucentBodyMin = 0.46;
    static const float kTranslucentBodyMax = 0.56;
    static const float kTranslucentBevelMin = 0.06;
    static const float kTranslucentBevelMax = 0.11;
    static const float kTranslucentKeylineBoost = 0.08;
    static const float kTranslucentRimStrength = 0.42;

    float3 outRgb;
    if (mode == 1)
    {
        float3 fill = lerp(fillDark, fillLight, 0.24 + 0.76 * luma709(actorRgb));
        float fillAlpha = lerp(kOutlineFillMin, kOutlineFillMax, brightBgBoost);
        float3 body = lerp(base.rgb, fill, fillAlpha);
        body = lerp(body, keyline,
                    innerBevel * lerp(kOutlineBevelMin, kOutlineBevelMax, brightBgBoost));
        float3 rimBase = lerp(body, keyline, brightBgBoost * kOutlineKeylineBoost);
        outRgb = lerp(rimBase, rimColor * hdrRimGain, rim * kOutlineRimStrength);
    }
    else
    {
        float3 spriteColor = lerp(
            actorRgb, actorRgb * lerp(float3(1.0, 1.0, 1.0), fillLight, kTranslucentTintStrength),
            kTranslucentTintMix);
        float bodyAlpha = lerp(kTranslucentBodyMin, kTranslucentBodyMax, brightBgBoost);
        float3 body = lerp(base.rgb, spriteColor, bodyAlpha);
        body = lerp(body, keyline,
                    innerBevel * lerp(kTranslucentBevelMin, kTranslucentBevelMax, brightBgBoost));
        float3 rimBase = lerp(body, keyline, brightBgBoost * kTranslucentKeylineBoost);
        outRgb = lerp(rimBase, rimColor, rim * kTranslucentRimStrength);
    }
    outRgb = lerp(base.rgb, outRgb, alphaAA);
    if (linearIn)
        return float4(sceneLinear(outRgb), result.a);
    result.rgb = battleRevealUbo.params.w > 0.5
                     ? max(outRgb, float3(0.0, 0.0, 0.0))
                     : clamp(outRgb, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    return result;
}
