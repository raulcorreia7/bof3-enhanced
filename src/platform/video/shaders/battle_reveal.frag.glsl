#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D texBattleActor;
layout(set = 3, binding = 0) uniform BattleRevealUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 result;

#include "color_space.glsl"
#include "light_coverage.glsl"
#include "yoshikawa_stylize.glsl"

bool isOpaqueOccluderAlpha(float a)
{
    return a > 0.91 && abs(a - (253.0 / 255.0)) > 0.003;
}

bool isUiOrEdge(ivec2 px, ivec2 maxPx)
{
    if (texelFetch(mask, clamp(px, ivec2(0), maxPx), 0).a < 0.1)
        return true;
    return texelFetch(mask, clamp(px + ivec2(-1, 0), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(1, 0), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(0, -1), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(0, 1), ivec2(0), maxPx), 0).a < 0.1;
}

float occluderCoverage(vec2 mp, ivec2 maxPx)
{
    ivec2 basePx = ivec2(floor(mp - 0.5));
    vec2 f = clamp(mp - 0.5 - vec2(basePx), vec2(0.0), vec2(1.0));
    float o00 = isOpaqueOccluderAlpha(texelFetch(mask, clamp(basePx, ivec2(0), maxPx), 0).a) ? 1.0 : 0.0;
    float o10 = isOpaqueOccluderAlpha(texelFetch(mask, clamp(basePx + ivec2(1, 0), ivec2(0), maxPx), 0).a) ? 1.0 : 0.0;
    float o01 = isOpaqueOccluderAlpha(texelFetch(mask, clamp(basePx + ivec2(0, 1), ivec2(0), maxPx), 0).a) ? 1.0 : 0.0;
    float o11 = isOpaqueOccluderAlpha(texelFetch(mask, clamp(basePx + ivec2(1, 1), ivec2(0), maxPx), 0).a) ? 1.0 : 0.0;
    return mix(mix(o00, o10, f.x), mix(o01, o11, f.x), f.y);
}

// Separate party (~0.5 alpha) and enemy (~1.0 alpha) texels strictly so edges never cross-bleed.
float sideMaskAt(ivec2 px, ivec2 maxPx, bool party)
{
    float a = texelFetch(texBattleActor, clamp(px, ivec2(0), maxPx), 0).a;
    if (party)
        return (a >= 0.25 && a < 0.8) ? 1.0 : 0.0;
    return (a >= 0.8) ? 1.0 : 0.0;
}

float sampleSideBilinear(vec2 ap, ivec2 maxPx, bool party)
{
    vec2 p = ap - 0.5;
    ivec2 b = ivec2(floor(p));
    vec2 f = clamp(p - vec2(b), vec2(0.0), vec2(1.0));
    float s00 = sideMaskAt(b, maxPx, party);
    float s10 = sideMaskAt(b + ivec2(1, 0), maxPx, party);
    float s01 = sideMaskAt(b + ivec2(0, 1), maxPx, party);
    float s11 = sideMaskAt(b + ivec2(1, 1), maxPx, party);
    return mix(mix(s00, s10, f.x), mix(s01, s11, f.x), f.y);
}

vec3 sampleSideColor(vec2 ap, ivec2 maxPx, bool party)
{
    vec2 p = ap - 0.5;
    ivec2 b = ivec2(floor(p));
    vec2 f = clamp(p - vec2(b), vec2(0.0), vec2(1.0));
    vec3 sum = vec3(0.0);
    float wSum = 0.0;
    for (int dy = 0; dy <= 1; ++dy)
    {
        for (int dx = 0; dx <= 1; ++dx)
        {
            ivec2 q = clamp(b + ivec2(dx, dy), ivec2(0), maxPx);
            vec4 tex = texelFetch(texBattleActor, q, 0);
            float m = party ? ((tex.a >= 0.25 && tex.a < 0.8) ? 1.0 : 0.0)
                            : ((tex.a >= 0.8) ? 1.0 : 0.0);
            float w = (dx == 0 ? 1.0 - f.x : f.x) * (dy == 0 ? 1.0 - f.y : f.y) * m;
            sum += tex.rgb * w;
            wSum += w;
        }
    }
    return wSum > 0.001 ? sum / wSum : vec3(0.0);
}

// Continuous Scharr gradient on the separated side coverage reconstructs smooth AA contours.
vec2 smoothSideOutline(vec2 ap, ivec2 maxPx, bool party, float centerCov)
{
    float stepPx = 1.0;
    float tl = sampleSideBilinear(ap + vec2(-stepPx, -stepPx), maxPx, party);
    float tc = sampleSideBilinear(ap + vec2(0.0, -stepPx), maxPx, party);
    float tr = sampleSideBilinear(ap + vec2(stepPx, -stepPx), maxPx, party);
    float ml = sampleSideBilinear(ap + vec2(-stepPx, 0.0), maxPx, party);
    float mr = sampleSideBilinear(ap + vec2(stepPx, 0.0), maxPx, party);
    float bl = sampleSideBilinear(ap + vec2(-stepPx, stepPx), maxPx, party);
    float bc = sampleSideBilinear(ap + vec2(0.0, stepPx), maxPx, party);
    float br = sampleSideBilinear(ap + vec2(stepPx, stepPx), maxPx, party);

    float gx = (3.0 * (tr - tl) + 10.0 * (mr - ml) + 3.0 * (br - bl)) / 16.0;
    float gy = (3.0 * (bl - tl) + 10.0 * (bc - tc) + 3.0 * (br - tr)) / 16.0;
    float grad = length(vec2(gx, gy));
    float rim = smoothstep(0.18, 0.62, grad) * smoothstep(0.08, 0.55, centerCov);

    float wideStep = 2.0;
    float ringMin = min(min(sampleSideBilinear(ap + vec2(-wideStep, 0.0), maxPx, party),
                            sampleSideBilinear(ap + vec2(wideStep, 0.0), maxPx, party)),
                        min(sampleSideBilinear(ap + vec2(0.0, -wideStep), maxPx, party),
                            sampleSideBilinear(ap + vec2(0.0, wideStep), maxPx, party)));
    float innerBevel = smoothstep(0.15, 0.78, centerCov - ringMin) * (1.0 - rim * 0.5);
    return vec2(rim, innerBevel);
}

void main()
{
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    vec4 base = textureLod(scene, sceneUv, 0.0);
    result = base;

    int mode = int(params.x + 0.5);
    if (mode <= 0)
        return;

    vec2 p = vUv * maskRect.zw;
    ivec2 maskSize = textureSize(mask, 0);
    ivec2 maskMax = max(maskSize - ivec2(1), ivec2(0));
    ivec2 actorSize = textureSize(texBattleActor, 0);
    ivec2 actorMax = max(actorSize - ivec2(1), ivec2(0));
    vec2 mp = maskRect.xy + p;
    vec2 ap = mp;
    ivec2 px = clamp(ivec2(mp), ivec2(0), maskMax);

    // Keep foreground UI and 1-texel UI borders completely untouched.
    if (isUiOrEdge(px, maskMax))
        return;

    // Only reveal behind foreground opaque terrain geometry (mask.a > 0.91), never over visible
    // actors (0.1..0.9), emissive spells, or weighted translucent spell emissions (253 / 255).
    vec4 maskTex = texelFetch(mask, px, 0);
    if (!isOpaqueOccluderAlpha(maskTex.a) || max3(maskTex.rgb) > 0.04)
        return;

    float partyCov = sampleSideBilinear(ap, actorMax, true);
    float enemyCov = sampleSideBilinear(ap, actorMax, false);
    float cov = max(partyCov, enemyCov);
    if (cov < 0.02)
        return;

    bool isParty = partyCov >= enemyCov;
    vec3 actorRgb = sampleSideColor(ap, actorMax, isParty);
    float occFade = smoothstep(0.15, 0.85, occluderCoverage(mp, maskMax));
    float alphaAA = smoothstep(0.04, 0.88, cov) * occFade;

    // Party: deep sapphire-to-azure fill, luminous ice-cyan rim, midnight contrast keyline.
    // Enemy: deep crimson-to-ember fill, vivid amber-vermilion rim, dark crimson keyline.
    vec3 fillDark = isParty ? vec3(0.08, 0.24, 0.56) : vec3(0.46, 0.08, 0.09);
    vec3 fillLight = isParty ? vec3(0.24, 0.66, 0.98) : vec3(0.96, 0.34, 0.16);
    vec3 rimColor = isParty ? vec3(0.46, 0.93, 1.00) : vec3(1.00, 0.54, 0.22);
    vec3 keyline = isParty ? vec3(0.03, 0.09, 0.22) : vec3(0.18, 0.03, 0.04);
    yoshikawaBattleRevealPalette(isParty, params.z > 0.5, params.y, fillDark, fillLight, rimColor,
                                   keyline);

    vec2 outline = smoothSideOutline(ap, actorMax, isParty, cov);
    float rim = outline.x;
    float innerBevel = outline.y;
    float bgLuma = luma709(clamp(base.rgb, vec3(0.0), vec3(1.0)));
    float brightBgBoost = smoothstep(0.45, 0.90, bgLuma);
    float hdrRimGain = params.w > 0.5 ? 1.08 : 1.0;

    const float kOutlineFillMin = 0.50;
    const float kOutlineFillMax = 0.62;
    const float kOutlineBevelMin = 0.14;
    const float kOutlineBevelMax = 0.24;
    const float kOutlineKeylineBoost = 0.12;
    const float kOutlineRimStrength = 0.54;
    const float kTranslucentTintStrength = 0.30;
    const float kTranslucentTintMix = 0.18;
    const float kTranslucentBodyMin = 0.46;
    const float kTranslucentBodyMax = 0.56;
    const float kTranslucentBevelMin = 0.06;
    const float kTranslucentBevelMax = 0.11;
    const float kTranslucentKeylineBoost = 0.08;
    const float kTranslucentRimStrength = 0.42;

    vec3 outRgb;
    if (mode == 1)
    {
        vec3 fill = mix(fillDark, fillLight, 0.24 + 0.76 * luma709(actorRgb));
        float fillAlpha = mix(kOutlineFillMin, kOutlineFillMax, brightBgBoost);
        vec3 body = mix(base.rgb, fill, fillAlpha);
        body = mix(body, keyline, innerBevel * mix(kOutlineBevelMin, kOutlineBevelMax, brightBgBoost));
        vec3 rimBase = mix(body, keyline, brightBgBoost * kOutlineKeylineBoost);
        outRgb = mix(rimBase, rimColor * hdrRimGain, rim * kOutlineRimStrength);
    }
    else
    {
        vec3 spriteColor = mix(actorRgb, actorRgb * mix(vec3(1.0), fillLight, kTranslucentTintStrength),
                               kTranslucentTintMix);
        float bodyAlpha = mix(kTranslucentBodyMin, kTranslucentBodyMax, brightBgBoost);
        vec3 body = mix(base.rgb, spriteColor, bodyAlpha);
        body = mix(body, keyline,
                   innerBevel * mix(kTranslucentBevelMin, kTranslucentBevelMax, brightBgBoost));
        vec3 rimBase = mix(body, keyline, brightBgBoost * kTranslucentKeylineBoost);
        outRgb = mix(rimBase, rimColor, rim * kTranslucentRimStrength);
    }
    outRgb = mix(base.rgb, outRgb, alphaAA);
    result.rgb = params.w > 0.5 ? max(outRgb, vec3(0.0)) : clamp(outRgb, vec3(0.0), vec3(1.0));
}
