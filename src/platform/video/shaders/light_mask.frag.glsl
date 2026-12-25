#version 450
#extension GL_GOOGLE_include_directive : require

#include "psx_texel.glsl"
#include "bof3_light_sources.glsl"
#include "color_space.glsl"

#ifndef LIGHT_MASK_DEPTH_MRT
#define LIGHT_MASK_DEPTH_MRT 1
#endif

layout(set = 2, binding = 1) uniform sampler2D texEmission;
layout(set = 3, binding = 1) uniform LightMaskModUbo
{
    vec4 spellMod;
    ivec4 ruleHeader;
    ivec4 ruleMatch[16];
    vec4 ruleEmit[16];
    vec4 ruleExtra[16];
};

#if LIGHT_MASK_DEPTH_MRT
layout(location = 1) out vec4 outSceneDepth;
void writeSceneDepth(float d)
{
    outSceneDepth = vec4(d > 0.0 ? d : 0.0, 0.0, 0.0, 1.0);
}
#else
void writeSceneDepth(float d)
{
}
#endif

void main()
{
    // Pass-through translucent fades, tints, and screen dims (tagged a == 0) preserve the
    // underlying world light, height, and emission mask across transitions.
    if (vertexColor.a < 0.25)
        discard;
    bool overlay = fragCtrl.z == 0u;
    uint pageKey = tpage & 0x1ffu;
    if (overlay)
    {
        if (texScaleRect.z == 0)
        {
            FragColor = vec4(0.0);
            writeSceneDepth(0.0);
            return;
        }
        if (isTransparentOverlay(pageKey))
            discard;
    }
    vec4 texel;
    ivec2 resolved;
    if (textureMode != 0u)
    {
        float bias = (tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
        resolved = ivec2(resolveTexelAt(ivec2(floor(rawUV + bias))));
        texel = fetchResolvedTexel(resolved);
        if (!isTexelOpaque(texel))
            discard;
    }
    // Visible UI blocks light. Transparent texels leave the surface behind them intact.
    if (overlay || isInterfaceSprite(pageKey))
    {
        FragColor = vec4(0.0);
        writeSceneDepth(0.0);
        return;
    }
    vec3 color = vertexColor.rgb;
    bool semi = vertexColor.a > 0.25 && vertexColor.a < 0.75;
    uint blend = (tpage >> 5u) & 3u;
    bool additive = (blend == 1u || blend == 3u) && semi;
    vec3 keyedLight = vec3(0.0);
    if (textureMode != 0u)
    {
        int scale = texScaleRect.w;
        if (scale > 0)
        {
            // Each native texel owns a constant mask across its replacement tile.
            ivec2 local = resolved - ivec2(fragCtrl.xy);
            ivec2 extent = textureSize(texEmission, 0) / scale;
            ivec2 pos = clamp(local, ivec2(0), extent - 1) * scale + scale / 2;
            vec4 source = texelFetch(texEmission, pos, 0);
            // The radiance passes decode sRGB, but the mask is linear intensity.
            keyedLight = source.rgb * pow(maskIntensity(source.a), 1.0 / 2.2);
        }
        else if (brightmapKeys.x >= 0)
        {
            uint word = rgb5551ToU16(texel);
            if (any(equal(ivec4(int(word & 0x7fffu)), brightmapKeys)))
                keyedLight = texel.rgb;
        }
        additive = additive && texel.a >= 0.5;
        color = min(texel.rgb * color * (255.0 / 128.0), vec3(1.0));
    }
    float tag = vertexColor.a * 255.0;
    bool allLighting = (fragCtrl.z & 4u) != 0u;
    // Tag 131 marks non-luminous translucent effects. In AllLighting mode, only bright
    // chroma-gated particles emit into Radiance Cascades; neutral fog/smoke stays discarded.
    if (int(round(tag)) == 131)
    {
        if (allLighting)
        {
            float pPeak = max3(color);
            float pChroma = pPeak - min(color.r, min(color.g, color.b));
            if (pChroma > 0.14 && pPeak > 0.28)
            {
                float pGain = 0.65 * smoothstep(0.28, 0.80, pPeak) * smoothstep(0.14, 0.42, pChroma);
                FragColor = vec4(color * pow(pGain, 1.0 / 2.2), 253.0 / 255.0);
                writeSceneDepth(vViewDepth);
                return;
            }
        }
        discard;
    }
    float coverage = tag > 191.5 && tag < 251.5 ? (tag - 160.0) / 128.0 : 1.0;
    bool isOpaqueEffect = int(round(tag)) == 252;
    if (tag > 252.5 && tag < 254.5)
        coverage = 0.94;
    // Authored masks replace automatic lamps and thresholds, including explicitly dark texels.
    if (textureMode != 0u && texScaleRect.w > 0)
    {
        if (semi && !any(greaterThan(keyedLight, vec3(0.0))))
            discard;
        // Reserve unused UNORM8 codes within each coverage class for authored emission.
        // Automatic actors occupy 64..183. Actor heights 0..60 fit in 26..63 and 184..206.
        float code = coverage > 0.98 ? 254.0 : 241.0;
        if (coverage < 0.9)
        {
            float height = round(tag) - 192.0;
            code = height < 38.0 ? 26.0 + height : 184.0 + (height - 38.0);
        }
        FragColor = vec4(keyedLight, code / 255.0);
        writeSceneDepth(vViewDepth);
        return;
    }
    bool keyed = any(greaterThan(keyedLight, vec3(0.0)));
    bool battle = texScaleRect.y != 0;
    bool hasSpellMod = battle && ruleHeader.y != 0;
    int activeLuminous = battle ? ruleHeader.z : 0;
    int elemMask = battle ? ruleHeader.w : 0;
    if (additive && !keyed)
    {
        float gain;
        if (blend == 3u)
        {
            // PSX quarter-add contributes one quarter of the foreground, in linear light here.
            float peak = max3(color);
            gain = 0.25 * smoothstep(0.62, 0.92, peak);
        }
        else
            gain = effectGain(pageKey, int(round(tag)), activeLuminous, elemMask, color);
        if (gain < 0.0 && allLighting)
        {
            float aPeak = max3(color);
            float aChroma = aPeak - min(color.r, min(color.g, color.b));
            gain = 0.75 * smoothstep(0.14, 0.72, aPeak) * (0.45 + 0.55 * smoothstep(0.08, 0.30, aChroma));
        }
        if (hasSpellMod && gain >= 0.0)
        {
            color *= spellMod.rgb;
            gain *= spellMod.a;
        }
        if (gain >= 0.0)
        {
            if (gain * max3(color) < 0.035)
                discard;
            // Code 253 carries weighted light through translucent effects.
            FragColor = vec4(color * pow(gain, 1.0 / 2.2), 253.0 / 255.0);
            writeSceneDepth(vViewDepth);
            return;
        }
    }
    else if (battle && !keyed && activeLuminous != 0 && textureMode != 0u &&
             ((semi && blend == 0u) || isOpaqueEffect))
    {
        // Support 50/50 translucent (ABR == 0) and opaque luminous spell spritesheet frames.
        vec3 spColor = color;
        float spGain = evalAtlasBattleSpellGain(pageKey, clut, uvBounds, activeLuminous, elemMask,
                                                spColor);
        if (spGain >= 0.0)
        {
            if (hasSpellMod)
            {
                spColor *= spellMod.rgb;
                spGain *= spellMod.a;
            }
            spGain *= isOpaqueEffect ? 0.62 : 0.55;
            if (spGain * max3(spColor) >= 0.045)
            {
                FragColor = vec4(spColor * pow(spGain, 1.0 / 2.2), 253.0 / 255.0);
                writeSceneDepth(vViewDepth);
                return;
            }
        }
    }
    bool ruleMatched = false;
    if (keyed)
    {
        additive = true;
        color = keyedLight;
    }
    else
        applyFieldSources(pageKey, tag, additive, color);
    if (ruleHeader.x > 0)
    {
        float peak = max3(color);
        for (int i = 0; i < ruleHeader.x && i < 16; ++i)
        {
            ivec4 rm = ruleMatch[i];
            if (uint(rm.x) != pageKey)
                continue;
            if (rm.y >= 0 && uint(rm.y) != clut)
                continue;
            int u0 = rm.z & 0xffff;
            int v0 = (rm.z >> 16) & 0xffff;
            int u1 = rm.w & 0xffff;
            int v1 = (rm.w >> 16) & 0xffff;
            if (uvBounds.x > u1 || uvBounds.z < u0 || uvBounds.y > v1 || uvBounds.w < v0)
                continue;
            vec4 re = ruleExtra[i];
            if (re.y > 0.5 && !battle)
                continue;
            if (re.z > 0.5 && battle)
                continue;
            if (peak < re.x)
                continue;
            additive = true;
            color = clamp(ruleEmit[i].rgb * ruleEmit[i].a, vec3(0.0), vec3(1.0));
            ruleMatched = true;
            break;
        }
    }
    if (hasSpellMod && additive && !ruleMatched)
    {
        color = clamp(color * spellMod.rgb * spellMod.a, vec3(0.0), vec3(1.0));
    }
    // Non-emitting translucent overlays must preserve the underlying height tag.
    float emitThreshold = texScaleRect.y != 0 ? 0.72 : 0.62;
    if (semi && (!additive || (!ruleMatched && max3(color) < emitThreshold)))
        discard;
    if (semi && additive && !ruleMatched)
    {
        float peak = max3(color);
        float softGain = smoothstep(emitThreshold, 0.96, peak);
        if (softGain * peak < 0.015)
            discard;
        FragColor = vec4(color * pow(softGain, 1.0 / 2.2), 253.0 / 255.0);
        writeSceneDepth(vViewDepth);
        return;
    }
    bool isBattleFxPage = battle && isBattleSpellAtlasPage(pageKey);
    float outAlpha = (semi || isBattleFxPage || isOpaqueEffect) ? (253.0 / 255.0) : coverage;
    FragColor = vec4(additive ? color : vec3(0.0), outAlpha);
    writeSceneDepth(vViewDepth);
}
