import psx_texel;
import light_coverage;
import bof3_light_sources;
import spell_light_profiles;
import color_space;

#ifndef LIGHT_MASK_DEPTH_MRT
#define LIGHT_MASK_DEPTH_MRT 1
#endif

[[vk::binding(1, 2)]] Sampler2D texEmission;

struct LightMaskModUboData
{
    float4 spellMod;
    int4 ruleHeader;
    int4 ruleMatch[16];
    float4 ruleEmit[16];
    float4 ruleExtra[16];
    SpriteFloorData floors;
};

[[vk::binding(1, 3)]] ConstantBuffer<LightMaskModUboData> lightMaskModUbo;

#if LIGHT_MASK_DEPTH_MRT
struct LightMaskOut
{
    float4 fragColor : SV_Target0;
    float4 outSceneDepth : SV_Target1;
};

LightMaskOut makeOutput(float4 color, float invZ)
{
    LightMaskOut o;
    o.fragColor = color;
    o.outSceneDepth = float4(invZ != 0.0 ? clamp(1.0 / invZ, -65504.0, 65504.0) : 0.0, 0.0, 0.0, 1.0);
    return o;
}
#else
struct LightMaskOut
{
    float4 fragColor : SV_Target0;
};

LightMaskOut makeOutput(float4 color, float invZ)
{
    LightMaskOut o;
    o.fragColor = color;
    return o;
}
#endif

// Authored emission occupies spare coverage codes without losing height or actor identity.
float authoredCoverage(float tag, float coverage)
{
    if (coverage >= 0.9)
        return (coverage > 0.98 ? 254.0 : 241.0) / 255.0;
    float height = (fragUbo.fragCtrl.z & kMaskFlagShadowMask) != 0u ? floor(coverage * 128.0 - 32.0)
                                                                     : round(tag) - 192.0;
    return (height < 38.0 ? 26.0 + height : 184.0 + (height - 38.0)) / 255.0;
}

[shader("fragment")]
LightMaskOut main(PsxVertOut v, float4 pixel : SV_Position)
{
    // Pass-through translucent fades, tints, and screen dims (tagged a == 0) preserve the
    // underlying world light, height, and emission mask across transitions.
    if (passThroughTag(v.vertexColor.a))
        discard;
    bool overlay = fragUbo.fragCtrl.z == 0u;
    bool details = (fragUbo.fragCtrl.z & kMaskFlagDiorama) != 0u;
    uint pageKey = v.tpage & 0x1ffu;
    if (overlay)
    {
        if (fragUbo.texScaleRect.z == 0)
            return makeOutput(float4(0.0, 0.0, 0.0, 0.0), 0.0);
        if (isTransparentOverlay(v, pageKey))
            discard;
    }
    float4 texel = float4(0.0, 0.0, 0.0, 0.0);
    int2 resolved = int2(0, 0);
    if (v.textureMode != 0u)
    {
        resolved = int2(resolveTexelAt(v, int2(floor(resolveAuxStableUV(v, details)))));
        texel = spriteArt() ? spriteTexel(v, resolved) : fetchResolvedTexel(v, resolved);
        if (!isTexelOpaque(texel))
            discard;
    }
    // Visible UI blocks light. Transparent texels leave the surface behind them intact.
    if (overlay || isInterfaceSprite(v, pageKey))
        return makeOutput(float4(0.0, 0.0, 0.0, 0.0), 0.0);

    float3 color = v.vertexColor.rgb;
    bool semi = semiTransparentTag(v.vertexColor.a);
    uint blend = (v.tpage >> 5u) & 3u;
    bool additive = (blend == 1u || blend == 3u) && semi;
    float3 keyedLight = float3(0.0, 0.0, 0.0);
    if (v.textureMode != 0u)
    {
        int scale = fragUbo.texScaleRect.w;
        if (scale > 0)
        {
            // Each native texel owns a constant mask across its replacement tile.
            int2 local = resolved - int2(fragUbo.fragCtrl.xy);
            int2 extent = texSize2D(texEmission) / scale;
            int2 pos = clamp(local, int2(0, 0), extent - 1) * scale + scale / 2;
            if (spriteArt()) pos = spriteSample(v, resolved, texSize2D(texEmission));
            float4 source = texEmission.Load(int3(pos, 0));
            // The radiance passes decode sRGB, but the mask is linear intensity.
            keyedLight = source.rgb * pow(maskIntensity(source.a), 1.0 / 2.2);
        }
        else if (fragUbo.brightmapKeys.x >= 0)
        {
            uint word = rgb5551ToU16(texel);
            int w = int(word & 0x7fffu);
            if (any(int4(w, w, w, w) == fragUbo.brightmapKeys))
                keyedLight = texel.rgb;
        }
        additive = additive && texel.a >= 0.5;
        color = min(texel.rgb * color * (255.0 / 128.0), float3(1.0, 1.0, 1.0));
    }
    float tag = v.vertexColor.a * 255.0;
    // PS1 mixed cells blend only texels carrying STP. The rest replace the
    // backdrop and must use the same height as a fully opaque actor.
    if (semi && v.textureMode != 0u && texel.a < 0.5 && isActorTag(tag + kSemiActorOffset))
    {
        tag += kSemiActorOffset;
        semi = false;
    }
    // Mixed cells keep the opaque actor above. Their blended texels
    // transmit the existing receiver, including its signed depth.
    if (semi && fragUbo.texScaleRect.y != 0 && (fragUbo.fragCtrl.z & kMaskFlagShadowMask) != 0u &&
        isActorTag(tag + kSemiActorOffset))
        discard;
    // Keep the entire cell on one foot plane, including a mixed cell's
    // opaque texels. Clamp the signed height only after rasterization.
    if (!semi && v.vInvViewDepth < 0.0 && isActorTag(tag))
        tag = 192.0 + clamp(tag - kLightActorOrigin, 0.0, 59.0);
    if (int(round(tag)) == kLightFlameAlpha)
        tag = 129.0;
    bool allLighting = (fragUbo.fragCtrl.z & kMaskFlagAllLighting) != 0u;
    bool shadowMask = (fragUbo.fragCtrl.z & kMaskFlagShadowMask) != 0u;
    float coverage = isActorTag(tag) ? (tag - 160.0) / 128.0 : 1.0;
    // Both mask encodings must agree on the foot row. Hardware UNORM8
    // rounding at a half step can differ from the shader's own rounding.
    if (shadowMask && coverage < 0.9)
        coverage = round(coverage * 255.0) / 255.0;
    bool isOpaqueEffect = int(round(tag)) == 252;
    bool battle = fragUbo.texScaleRect.y != 0;
    // The Dauna plank floor shares a spell atlas page. A projected, opaque
    // arena surface keeps its depth. Authored effect draws still take priority.
    bool arenaSurface = !semi && !isOpaqueEffect && (v.vInvViewDepth > 0.0 || v.textureMode == 0u);
    bool isBattleFxPage = battle && !actorCoverage(coverage) && isBattleSpellAtlasPage(pageKey) &&
                          (!shadowMask || !arenaSurface);
    if (lightMaskModUbo.ruleHeader.z < 0 && isBattleFxPage && (semi || isOpaqueEffect))
        discard;
    if (tag > 252.5 && tag < 254.5)
        coverage = 0.94;
    bool transient = semi || isOpaqueEffect || isBattleFxPage;
    float invZ = !semi && coverage >= 0.9 && !(shadowMask && transient) ? max(v.vInvViewDepth, 0.0) : 0.0;
    if (shadowMask && coverage < 0.9 && !semi)
    {
        invZ = min(v.vInvViewDepth, 0.0);
        if (battle && (fragUbo.fragCtrl.z & kMaskFlagModernShadows) != 0u)
        {
            float plane = spriteFloor(lightMaskModUbo.floors, pixel.xy, invZ);
            if (plane > 0.0)
            {
                coverage = 1.0;
                invZ = 1.0 / plane;
            }
        }
    }
    // Authored masks replace automatic lamps and thresholds, including explicitly dark texels.
    if (v.textureMode != 0u && fragUbo.texScaleRect.w > 0)
    {
        if (semi && !any(keyedLight > float3(0.0, 0.0, 0.0)))
            discard;
        return makeOutput(float4(keyedLight, authoredCoverage(tag, coverage)), invZ);
    }
    // Explicit edits precede automatic flames, spell tints and brightness cutoffs.
    // The threshold uses the original texel, including for additive draws.
    float outAlpha = transient ? (253.0 / 255.0) : coverage;
    float rulePeak = max3(color);
    if (lightMaskModUbo.ruleHeader.x > 0)
    {
        for (int i = 0; i < lightMaskModUbo.ruleHeader.x && i < 16; ++i)
        {
            int4 rm = lightMaskModUbo.ruleMatch[i];
            if (uint(rm.x) != pageKey)
                continue;
            if (rm.y >= 0 && uint(rm.y) != v.clut)
                continue;
            int u0 = rm.z & 0xffff;
            int v0 = (rm.z >> 16) & 0xffff;
            int u1 = rm.w & 0xffff;
            int v1 = (rm.w >> 16) & 0xffff;
            float4 re = lightMaskModUbo.ruleExtra[i];
            if (re.y > 0.5 && !battle)
                continue;
            if (re.z > 0.5 && battle)
                continue;
            if (rulePeak < re.x)
                continue;
            if (re.w > 0.5)
            {
                // Match the exact texel after page wrapping and the PS1 texture window.
                if (v.textureMode == 0u || any(resolved < int2(u0, v0)) || any(resolved > int2(u1, v1)))
                    continue;
                float4 lamp = lightMaskModUbo.ruleEmit[i];
                float3 source = saturate(lamp.rgb * pow(lamp.a, 1.0 / 2.2));
                if (semi && max3(source) <= 0.0)
                    discard;
                return makeOutput(float4(source, authoredCoverage(tag, coverage)), invZ);
            }
            if (v.uvBounds.x > u1 || v.uvBounds.z < u0 || v.uvBounds.y > v1 || v.uvBounds.w < v0)
                continue;
            float3 source = saturate(lightMaskModUbo.ruleEmit[i].rgb * lightMaskModUbo.ruleEmit[i].a);
            return makeOutput(float4(source, outAlpha), invZ);
        }
    }
    bool keyed = any(keyedLight > float3(0.0, 0.0, 0.0));
    static const int kAuthoredRule = 1;
    static const int kNativePalette = 2;
    bool hasSpellMod = battle && lightMaskModUbo.ruleHeader.y == kAuthoredRule;
    bool nativeSpell = battle && lightMaskModUbo.ruleHeader.y == kNativePalette &&
                       !actorCoverage(coverage) && (isBattleFxPage || v.textureMode == 0u);
    int activeLuminous = battle ? max(lightMaskModUbo.ruleHeader.z, 0) : 0;
    int elementHint = battle ? lightMaskModUbo.ruleHeader.w : 0;
    bool spellStyle = details || (fragUbo.fragCtrl.z & kMaskFlagSpellImpact) != 0u;
    bool tintCore = spellStyle && activeLuminous > 0 && elementHint > 0 && isBattleFxPage;
    // The projected river and sea glints are reflected light. Keep the underlying
    // surface for local shadows and let authored keys or rules override the water.
    bool glint = details && !battle && additive && v.textureMode != 0u &&
                 pageKey == 0x7bu && v.clut == 0x78c6u && int(round(tag)) == 129 &&
                 all(v.uvBounds.xy >= int2(96, 16)) && all(v.uvBounds.zw <= int2(191, 63));
    if (additive && !keyed && !glint)
    {
        float3 retailColor = color;
        if ((spellStyle || nativeSpell) && battle && v.textureMode == 0u && flatBattleFlash(v.tpage, v.dither))
            discard;
        float gain;
        if (blend == 3u)
        {
            // PSX quarter-add contributes one quarter of the foreground, in linear light here.
            float peak = max3(color);
            gain = 0.25 * smoothstep(0.62, 0.92, peak);
        }
        else
            gain = effectGain(v, pageKey, int(round(tag)), activeLuminous, elementHint, color);
        if (gain < 0.0 && allLighting)
        {
            float aPeak = max3(color);
            float aChroma = aPeak - min(color.r, min(color.g, color.b));
            gain = 0.75 * smoothstep(0.14, 0.72, aPeak) *
                   (0.45 + 0.55 * smoothstep(0.08, 0.30, aChroma));
        }
        // Classification chooses energy only. Keep the native hue and animated
        // fade even when a neutral core shares an atlas with a colored strip.
        if (nativeSpell && gain >= 0.0)
        {
            color = retailColor;
            gain *= lightMaskModUbo.spellMod.a;
        }
        else if (tintCore && gain >= 0.0)
            color = tintSpellCore(color, elementHint);
        if (hasSpellMod && gain >= 0.0)
        {
            color *= lightMaskModUbo.spellMod.rgb;
            gain *= lightMaskModUbo.spellMod.a;
        }
        if (gain >= 0.0)
        {
            if (gain * max3(color) < 0.035)
                discard;
            // Code 253 carries weighted light through translucent effects.
            return makeOutput(float4(color * pow(gain, 1.0 / 2.2), 253.0 / 255.0), 0.0);
        }
    }
    else if (battle && !keyed && activeLuminous != 0 && v.textureMode != 0u &&
             ((semi && blend == 0u) || isOpaqueEffect))
    {
        // Support 50/50 translucent (ABR == 0) and opaque luminous spell spritesheet frames.
        float3 spColor = color;
        float spGain =
            evalAtlasBattleSpellGain(pageKey, v.clut, v.uvBounds, activeLuminous, elementHint,
                                     spColor);
        if (spGain >= 0.0)
        {
            if (nativeSpell)
            {
                spColor = color;
                spGain *= lightMaskModUbo.spellMod.a;
            }
            else if (tintCore)
                spColor = tintSpellCore(spColor, elementHint);
            if (hasSpellMod)
            {
                spColor *= lightMaskModUbo.spellMod.rgb;
                spGain *= lightMaskModUbo.spellMod.a;
            }
            spGain *= isOpaqueEffect ? 0.62 : 0.55;
            if (spGain * max3(spColor) >= 0.045)
            {
                return makeOutput(float4(spColor * pow(spGain, 1.0 / 2.2), 253.0 / 255.0),
                                  0.0);
            }
        }
    }
    if (keyed)
    {
        additive = true;
        color = keyedLight;
    }
    else if (glint)
        additive = false;
    else
        applyFieldSources(v, pageKey, tag, transient, resolved, additive, color);
    // Explicit palette entries, like grayscale masks, are sources even below
    // the automatic brightness threshold. An active spell must not recolor them.
    if (details && keyed)
        return makeOutput(float4(keyedLight, authoredCoverage(tag, coverage)), invZ);
    if (hasSpellMod && additive && (!details || transient))
    {
        color = clamp(color * lightMaskModUbo.spellMod.rgb * lightMaskModUbo.spellMod.a,
                      float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    }
    // Non-emitting translucent overlays must preserve the underlying height tag.
    float emitThreshold = fragUbo.texScaleRect.y != 0 ? 0.72 : 0.62;
    if (semi && (!additive || max3(color) < emitThreshold))
        discard;
    if (semi && additive)
    {
        float peak = max3(color);
        float softGain = smoothstep(emitThreshold, 0.96, peak);
        if (softGain * peak < 0.015)
            discard;
        return makeOutput(float4(color * pow(softGain, 1.0 / 2.2), 253.0 / 255.0), 0.0);
    }
    return makeOutput(float4(additive ? color : float3(0.0, 0.0, 0.0), outAlpha), invZ);
}
