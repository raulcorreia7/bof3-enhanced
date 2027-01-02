import psx_texel;
import scene_surface;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 2)]] Sampler2D texEmission;

static const int kMaxEmitterRules = 32;

// Neutral emitter rule flags (kept in sync with host scene contract).
static const int kRuleFlagExactTexel = 1 << 0;
static const int kRuleFlagBattleOnly = 1 << 1;
static const int kRuleFlagFieldOnly = 1 << 2;
static const int kRuleFlagRequireSemi = 1 << 3;
static const int kRuleFlagRequireOpaque = 1 << 4;
static const int kRuleFlagUiSuppress = 1 << 5;
static const int kRuleFlagOverlayDiscard = 1 << 6;
static const int kRuleFlagGlintSuppress = 1 << 7;
static const int kRuleFlagPageMaskLow5 = 1 << 8;
static const int kRuleFlagAuthoredMask = 1 << 9;
static const int kRuleFlagExactBounds = 1 << 10;
static const int kRuleFlagFlicker = 1 << 11;
static const int kRuleFlagSpellAtlas = 1 << 12;
static const int kRuleFlagGlassFacet = 1 << 13;
static const int kRuleFlagWaterSheet = 1 << 14;

// Neutral emitter chroma classifier modes.
static const int kChromaDirect = 0;
static const int kChromaWarmAmber = 1;
static const int kChromaRedLed = 2;
static const int kChromaGreenLed = 3;
static const int kChromaCyanBlue = 4;
static const int kChromaCrystal = 5;
static const int kChromaMolten = 6;
static const int kChromaWick = 7;
static const int kChromaSpellStrip = 8;
static const int kChromaHotPeak = 9;

// Matches platform::gfx::EmitterRuleEntry (64 bytes std140).
struct EmitterRuleEntry
{
    int4 match;   // materialKey, paletteKey, regionSelector/flags, chromaMode
    int4 uvRect;  // u0, v0, u1, v1 inclusive texel bounds
    float4 emit;  // linear RGB emission or tint, intensity gain
    float4 extra; // minPeak, maxPeak, chromaMin/flickerRate, param
};

struct LightMaskModUboData
{
    float4 spellMod;
    int4 ruleHeader;
    EmitterRuleEntry rules[kMaxEmitterRules];
};

[[vk::binding(1, 3)]] ConstantBuffer<LightMaskModUboData> lightMaskModUbo;

struct LightMaskOut
{
    float4 fragColor : SV_Target0;
    float4 outSurfaceAux : SV_Target1;
    float4 outSceneDepth : SV_Target2;
};

LightMaskOut makeOutput(float4 color, SurfaceSample surf, float invZ, uint ownerSlot = 0u)
{
    LightMaskOut o;
    o.fragColor = color;
    o.outSurfaceAux = packSurfaceAuxWithOwner(surf, ownerSlot);
    o.outSceneDepth = float4(invZ != 0.0 ? clamp(1.0 / invZ, -65504.0, 65504.0) : 0.0, 0.0, 0.0, 1.0);
    return o;
}

// Authored emission occupies spare coverage codes without losing height or actor identity.
float authoredCoverage(float coverage)
{
    if (coverage >= 0.9)
        return (coverage > 0.98 ? 254.0 : 241.0) / 255.0;
    float height = floor(decodeLegacyPositiveActorHeight(coverage));
    return height < 38.0 ? (26.0 + height) / 255.0 : coverage;
}

float3 elementTint(int elementHint)
{
    if (elementHint == 1)
        return float3(1.0, 0.64, 0.30);
    if (elementHint == 2)
        return float3(0.68, 0.92, 1.0);
    if (elementHint == 3)
        return float3(0.78, 0.72, 1.0);
    if (elementHint == 4)
        return float3(0.58, 1.0, 0.74);
    if (elementHint == 5)
        return float3(1.0, 0.78, 0.42);
    if (elementHint == 6)
        return float3(1.0, 0.88, 0.52);
    if (elementHint == 7)
        return float3(0.92, 0.54, 0.98);
    return float3(0.92, 0.96, 1.0);
}

float3 tintNeutralCore(float3 color, int elementHint)
{
    float peak = max3(color);
    float spread = peak - min(color.r, min(color.g, color.b));
    float weight = smoothstep(0.66, 0.96, peak) * (1.0 - smoothstep(0.04, 0.22, spread));
    float3 core = peak * lerp(float3(1.0, 1.0, 1.0), elementTint(elementHint), 0.56);
    return lerp(color, min(color, core), weight);
}

float evalGenericSpellChroma(inout float3 color, float energy, bool strictAtlas, int elementHint)
{
    float rg = color.r - color.g;
    float rb = color.r - color.b;
    float bg = color.b - color.g;
    float gr = color.g - color.r;
    float gb = color.g - color.b;
    float br = color.b - color.r;

    if (br > (strictAtlas ? 0.16 : 0.14) && gr > (strictAtlas ? 0.05 : 0.06))
    {
        color *= float3(0.68, 0.92, 1.0);
        return (strictAtlas ? 0.70 : 0.78) * energy;
    }
    if (br > 0.18 && bg > 0.10 && color.r < 0.42)
    {
        color *= float3(0.56, 0.84, 1.0);
        return 0.66 * energy;
    }
    if (bg > 0.10 && (strictAtlas ? (color.r >= 0.32 && color.b >= color.r - 0.08) : br > 0.08))
    {
        color *= float3(0.78, 0.72, 1.0);
        return (strictAtlas ? 0.68 : 0.76) * energy;
    }
    if (rg > (strictAtlas ? 0.14 : 0.12) && bg > 0.10)
    {
        color *= float3(0.92, 0.54, 0.98);
        return (strictAtlas ? 0.68 : 0.75) * energy;
    }
    if (gr > (strictAtlas ? 0.12 : 0.10) && gb > (strictAtlas ? 0.04 : 0.05))
    {
        color *= float3(0.58, 1.0, 0.74);
        return (strictAtlas ? 0.66 : 0.76) * energy;
    }
    bool warm = rb > 0.12 && gb >= 0.0 && rg >= 0.0;
    if (warm && elementHint == 5)
    {
        color *= float3(1.0, 0.78, 0.42);
        return (strictAtlas ? 0.60 : 0.68) * energy;
    }
    bool fire = warm && elementHint == 1;
    if (!fire && rb > (strictAtlas ? 0.18 : 0.12) && gb > (strictAtlas ? 0.12 : 0.08) &&
        (!strictAtlas || color.g >= color.r * 0.68))
    {
        color *= float3(1.0, 0.88, 0.52);
        return (strictAtlas ? 0.66 : 0.76) * energy;
    }
    if (fire || (rg > (strictAtlas ? 0.14 : 0.12) && rb > (strictAtlas ? 0.22 : 0.20) &&
                 (strictAtlas || gb >= 0.0)))
    {
        color *= float3(1.0, 0.64, 0.30);
        return (strictAtlas ? 0.68 : 0.76) * energy;
    }
    return strictAtlas ? -1.0 : (0.72 * energy);
}

bool ruleMatchesPrimitive(EmitterRuleEntry r, uint pageKey, uint clut, int4 uvBounds, int2 resolved,
                          uint textureMode, bool battle, bool semi)
{
    int flags = r.match.z;
    if ((flags & kRuleFlagBattleOnly) != 0 && !battle)
        return false;
    if ((flags & kRuleFlagFieldOnly) != 0 && battle)
        return false;
    if ((flags & kRuleFlagRequireSemi) != 0 && !semi)
        return false;
    if ((flags & kRuleFlagRequireOpaque) != 0 && semi)
        return false;
    if (r.match.x >= 0)
    {
        uint cmpPage = (flags & kRuleFlagPageMaskLow5) != 0 ? (pageKey & 0x1fu) : pageKey;
        if (cmpPage != uint(r.match.x))
            return false;
    }
    if (r.match.y >= 0 && uint(r.match.y) != clut)
        return false;
    if (r.uvRect.z >= r.uvRect.x && r.uvRect.w >= r.uvRect.y)
    {
        if ((flags & kRuleFlagExactTexel) != 0)
        {
            if (textureMode == 0u || any(resolved < r.uvRect.xy) || any(resolved > r.uvRect.zw))
                return false;
        }
        else if ((flags & kRuleFlagExactBounds) != 0)
        {
            if (any(uvBounds != r.uvRect))
                return false;
        }
        else
        {
            if (uvBounds.x > r.uvRect.z || uvBounds.z < r.uvRect.x ||
                uvBounds.y > r.uvRect.w || uvBounds.w < r.uvRect.y)
                return false;
        }
    }
    return true;
}

float3 evalRuleEmission(EmitterRuleEntry r, float3 pigment, float time, out bool matched)
{
    matched = false;
    int mode = r.match.w;
    float peak = max3(pigment);
    float flicker = 1.0;
    if ((r.match.z & kRuleFlagFlicker) != 0 && time > 0.0)
    {
        float rate = max(r.extra.z, 0.05);
        flicker = 0.92 + 0.045 * sin(time * rate) + 0.025 * sin(time * rate * 2.23 + 1.1);
    }

    if (mode == kChromaDirect)
    {
        if (peak < r.extra.x)
            return float3(0.0, 0.0, 0.0);
        matched = true;
        if ((r.match.z & kRuleFlagAuthoredMask) != 0)
            return saturate(r.emit.rgb * pow(max(r.emit.a, 0.0), 1.0 / 2.2));
        return saturate(r.emit.rgb * r.emit.a);
    }
    if (mode == kChromaWarmAmber)
    {
        float w = smoothstep(r.extra.x, r.extra.y, pigment.r) *
                  smoothstep(0.32, 0.66, pigment.g) *
                  smoothstep(r.extra.z, r.extra.z + 0.25, pigment.r - pigment.b);
        if (w > 0.01)
        {
            matched = true;
            return r.emit.rgb * min(r.emit.a * w * flicker, 1.0);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaRedLed)
    {
        float w = smoothstep(r.extra.x, r.extra.y, pigment.r) *
                  smoothstep(r.extra.z, r.extra.z + 0.20, pigment.r - max(pigment.g, pigment.b));
        if (w > 0.01)
        {
            matched = true;
            return r.emit.rgb * min(r.emit.a * w, 1.0);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaGreenLed)
    {
        float w = smoothstep(r.extra.x, r.extra.y, pigment.g) *
                  smoothstep(r.extra.z, r.extra.z + 0.14, pigment.g - max(pigment.r, pigment.b));
        if (w > 0.01)
        {
            matched = true;
            return r.emit.rgb * min(r.emit.a * w, 1.0);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaCyanBlue)
    {
        float c = min(pigment.g, pigment.b);
        float b = max(c, pigment.b);
        float w = smoothstep(r.extra.x, r.extra.y, b) *
                  smoothstep(r.extra.z, r.extra.z + 0.22, b - pigment.r);
        if (w > 0.01)
        {
            matched = true;
            return r.emit.rgb * min(r.emit.a * w, 1.0);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaCrystal)
    {
        return evalHueLockedCrystalEmission(pigment, r.extra.x, r.extra.y, r.extra.z, r.emit.a,
                                            time, (r.match.z & kRuleFlagFlicker) != 0, r.extra.w,
                                            matched);
    }
    if (mode == kChromaMolten)
    {
        return evalSubtleMoltenEmission(pigment, r.extra.x, r.extra.y, r.extra.z, r.emit.a, time,
                                        matched);
    }
    if (mode == kChromaWick)
    {
        float warm = smoothstep(r.extra.x, r.extra.y, pigment.r) *
                     smoothstep(0.22, 0.52, pigment.g);
        float white = smoothstep(0.82, 0.98, min(pigment.r, min(pigment.g, pigment.b)));
        float energy = max(warm, white);
        if (energy > 0.01)
        {
            matched = true;
            float3 tint = lerp(r.emit.rgb, float3(1.0, 0.84, 0.55), white);
            return tint * min(energy * r.emit.a * flicker, 1.0);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaSpellStrip)
    {
        float g = r.emit.a * smoothstep(r.extra.x, r.extra.y, peak);
        if (g * peak >= 0.035)
        {
            matched = true;
            return pigment * r.emit.rgb * pow(g, 1.0 / 2.2);
        }
        return float3(0.0, 0.0, 0.0);
    }
    if (mode == kChromaHotPeak)
    {
        float hot = smoothstep(r.extra.x, r.extra.y, peak);
        if (hot > 0.01)
        {
            matched = true;
            return pigment * (min(r.emit.a * hot, 1.0) / max(peak, 1e-4));
        }
        return float3(0.0, 0.0, 0.0);
    }
    return float3(0.0, 0.0, 0.0);
}

[shader("fragment")]
LightMaskOut main(PsxVertOut v, float4 pixel : SV_Position)
{
    float colorGrad = max3(fwidth(v.vertexColor.rgb));
    if (passThroughTag(v.vertexColor.a))
        discard;

    SurfaceSample uiSurf = makeSurfaceSample(kSurfaceFlagUi, 0.0, 0.0);
    bool overlay = fragUbo.fragCtrl.z == 0u;
    bool details = (fragUbo.fragCtrl.z & kDrawFlagDetails) != 0u;
    bool battle = fragUbo.texScaleRect.y != 0;
    uint pageKey = v.tpage & 0x1ffu;
    int ruleCount = clamp(lightMaskModUbo.ruleHeader.x, 0, kMaxEmitterRules);

    float4 texel = float4(0.0, 0.0, 0.0, 0.0);
    int2 resolved = int2(0, 0);
    if (v.textureMode != 0u)
    {
        resolved = int2(resolveTexelAt(v, int2(floor(resolveAuxStableUV(v, details)))));
        texel = spriteArt() ? spriteTexel(v, resolved) : fetchResolvedTexel(v, resolved);
        if (!isTexelOpaque(texel))
            discard;
    }

    // Check data-driven overlay discard and UI suppression rules first.
    bool glintSuppress = false;
    bool ruleGlassFacet = false;
    bool ruleSpellAtlas = false;
    bool semi = semiTransparentTag(v.vertexColor.a);
    for (int i = 0; i < ruleCount; ++i)
    {
        int rflags = lightMaskModUbo.rules[i].match.z;
        if ((rflags & (kRuleFlagOverlayDiscard | kRuleFlagUiSuppress | kRuleFlagGlintSuppress |
                       kRuleFlagGlassFacet | kRuleFlagSpellAtlas)) == 0)
            continue;
        if (!ruleMatchesPrimitive(lightMaskModUbo.rules[i], pageKey, v.clut, v.uvBounds, resolved,
                                  v.textureMode, battle, semi))
            continue;
        if ((rflags & kRuleFlagOverlayDiscard) != 0)
            discard;
        if ((rflags & kRuleFlagUiSuppress) != 0)
            return makeOutput(float4(0.0, 0.0, 0.0, 0.0), uiSurf, 0.0);
        if ((rflags & kRuleFlagGlintSuppress) != 0 && int(round(v.vertexColor.a * 255.0)) == 129)
            glintSuppress = true;
        if ((rflags & kRuleFlagGlassFacet) != 0)
            ruleGlassFacet = true;
        if ((rflags & kRuleFlagSpellAtlas) != 0)
            ruleSpellAtlas = true;
    }

    if (overlay)
        return makeOutput(float4(0.0, 0.0, 0.0, 0.0), uiSurf, 0.0);

    float3 color = v.vertexColor.rgb;
    uint blend = (v.tpage >> 5u) & 3u;
    bool additive = (blend == 1u || blend == 3u) && semi;
    float3 keyedLight = float3(0.0, 0.0, 0.0);
    if (v.textureMode != 0u)
    {
        int scale = fragUbo.texScaleRect.w;
        if (scale > 0)
        {
            int2 local = resolved - int2(fragUbo.fragCtrl.xy);
            int2 extent = texSize2D(texEmission) / scale;
            int2 pos = clamp(local, int2(0, 0), extent - 1) * scale + scale / 2;
            if (spriteArt())
                pos = spriteSample(v, resolved, texSize2D(texEmission));
            float4 source = texEmission.Load(int3(pos, 0));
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
    if (semi && v.textureMode != 0u && texel.a < 0.5 && isActorTag(tag + kSemiActorOffset))
    {
        tag += kSemiActorOffset;
        semi = false;
    }
    bool shadowMask = (fragUbo.fragCtrl.z & (kDrawFlagDetails | kDrawFlagModernShadows)) != 0u;
    if (semi && battle && shadowMask && isActorTag(tag + kSemiActorOffset))
        discard;
    if (int(round(tag)) == kLightFlameAlpha)
        tag = 129.0;

    bool allLighting = (fragUbo.fragCtrl.z & kDrawFlagAllLighting) != 0u;
    bool worldLights = (fragUbo.fragCtrl.z & (kDrawFlagDetails | kDrawFlagModernLighting)) != 0u;
    if (!semi && int(round(tag)) == kLightUnanchoredActor)
    {
        SurfaceSample s = makeSurfaceSample(kSurfaceFlagReceiver | kSurfaceFlagRaised, 0.0, 0.0);
        return makeOutput(float4(0.0, 0.0, 0.0, 230.0 / 255.0), s, max(v.vInvViewDepth, 0.0));
    }

    bool actor = isActorTag(tag);
    int tagInt = int(round(tag));
    uint ownerSlot = (actor && !semi && tagInt >= 193 && tagInt <= 203) ? uint(tagInt - 192) : 0u;
    float actorHeight = actor ? v.actorFootY - floor(pixel.y) : 0.0;
    float coverage = actor ? encodeLegacyActorTag(actorHeight) : 1.0;
    bool isOpaqueEffect = int(round(tag)) == 252;
    bool arenaSurface = !semi && !isOpaqueEffect && (v.vInvViewDepth > 0.0 || v.textureMode == 0u);
    uint pageIdx = pageKey & 0x1fu;
    bool untexSpellPage = pageIdx == 0x15u || pageIdx == 0x1du || pageIdx == 0x1eu ||
                          pageIdx == 0x1fu;
    bool battleFxPage = battle && !actor && (ruleSpellAtlas || untexSpellPage ||
                                             pageIdx == 0x17u || pageIdx == 0x1cu) &&
                        (!shadowMask || !arenaSurface);
    if (lightMaskModUbo.ruleHeader.z < 0 &&
        (battleFxPage || (battle && v.textureMode == 0u && untexSpellPage)) &&
        (semi || isOpaqueEffect))
        discard;
    if (tag > 252.5 && tag < 254.5)
        coverage = 0.94;
    // A translucent facet stays attached to the world, even below its glow threshold.
    bool transient = (semi && !ruleGlassFacet) || isOpaqueEffect || battleFxPage;
    float invZ = !semi && coverage >= 0.9 && !(shadowMask && transient) ? max(v.vInvViewDepth, 0.0) : 0.0;
    if (shadowMask && coverage < 0.9 && !semi)
    {
        invZ = min(v.vInvViewDepth, 0.0);
        if (battle && (fragUbo.fragCtrl.z & kDrawFlagModernShadows) != 0u)
        {
            float plane = spriteFloor(fragUbo.floors, pixel.xy, invZ);
            if (plane > 0.0)
            {
                coverage = 1.0;
                actor = false;
                ownerSlot = 0u;
                invZ = 1.0 / plane;
            }
        }
    }

    uint baseFlags = kSurfaceFlagReceiver;
    if (actor)
        baseFlags |= kSurfaceFlagCaster;
    else if (coverage >= 0.9 && coverage <= 0.98)
        baseFlags |= kSurfaceFlagRaised;
    if (ruleGlassFacet)
        baseFlags |= kSurfaceFlagGlassFacet | (semi ? kSurfaceFlagRaised : 0u);
    if (transient)
        baseFlags |= kSurfaceFlagSpellEmit;

    // Authored brightmap masks take priority over rules and automatic classifiers.
    if (v.textureMode != 0u && fragUbo.texScaleRect.w > 0)
    {
        if (semi && !any(keyedLight > float3(0.0, 0.0, 0.0)))
            discard;
        float emitPeak = max3(keyedLight);
        uint sFlags = baseFlags | (emitPeak > 0.01 ? kSurfaceFlagWorldEmit : 0u);
        SurfaceSample s = makeSurfaceSample(sFlags, actorHeight, emitPeak);
        return makeOutput(float4(keyedLight, authoredCoverage(coverage)), s, invZ);
    }

    float outAlpha = transient ? (253.0 / 255.0) : coverage;
    float time = float(fragUbo.fragCtrl.w);

    // Evaluate unified 32-entry data-driven EmitterRuleEntry table (mod overrides first, then scene rules).
    for (int i = 0; i < ruleCount; ++i)
    {
        EmitterRuleEntry r = lightMaskModUbo.rules[i];
        bool sheet = (r.match.z & kRuleFlagWaterSheet) != 0;
        if (!sheet && (r.match.z & (kRuleFlagOverlayDiscard | kRuleFlagUiSuppress |
                                     kRuleFlagGlintSuppress)) != 0)
            continue;
        if (r.match.w != kChromaDirect && r.match.w != kChromaSpellStrip &&
            (r.match.z & kRuleFlagAuthoredMask) == 0 && !worldLights)
            continue;
        if (!ruleMatchesPrimitive(r, pageKey, v.clut, v.uvBounds, resolved, v.textureMode, battle,
                                  semi))
            continue;
        if (sheet)
        {
            if (v.textureMode == 0u || (!glintSuppress && tagInt != 255) || max3(keyedLight) > 0.0)
                continue;
            SurfaceSample water = makeSurfaceSample(kSurfaceFlagReceiver | kSurfaceFlagWater, 0.0, 0.0);
            return makeOutput(float4(0.0, 0.0, 0.0, 1.0), water, max(v.vInvViewDepth, 0.0));
        }
        bool matched = false;
        float3 ruleOut = evalRuleEmission(r, color, time, matched);
        if (!matched && !(semi && (r.match.z & kRuleFlagGlassFacet) != 0))
            continue;
        bool isAuthored = (r.match.z & kRuleFlagAuthoredMask) != 0;
        if (isAuthored && semi && max3(ruleOut) <= 0.0)
            discard;
        float emitPeak = max3(ruleOut);
        uint sFlags = baseFlags | (transient ? kSurfaceFlagSpellEmit : kSurfaceFlagWorldEmit);
        if (r.match.w == kChromaCrystal && r.extra.w > 0.5 && !actor && !transient)
            sFlags |= kSurfaceFlagGlassFacet;
        SurfaceSample s = makeSurfaceSample(sFlags, actorHeight, emitPeak);
        return makeOutput(float4(ruleOut, transient ? outAlpha : authoredCoverage(coverage)), s,
                          invZ);
    }

    bool keyed = any(keyedLight > float3(0.0, 0.0, 0.0));
    // A persistent translucent surface owns depth coverage even when it emits no light.
    if (semi && !transient && !keyed)
    {
        SurfaceSample surface = makeSurfaceSample(baseFlags, actorHeight, 0.0);
        return makeOutput(float4(0.0, 0.0, 0.0, coverage), surface, invZ, ownerSlot);
    }
    bool hasSpellMod = battle && lightMaskModUbo.ruleHeader.y == 1;
    bool nativeSpell = battle && lightMaskModUbo.ruleHeader.y == 2 && !actor &&
                       (battleFxPage || v.textureMode == 0u);
    int activeLuminous = battle ? max(lightMaskModUbo.ruleHeader.z, 0) : 0;
    int elementHint = battle ? lightMaskModUbo.ruleHeader.w : 0;
    bool luminousCore = activeLuminous != 0 || elementHint == 6;

    if (additive && !keyed && !glintSuppress)
    {
        float3 retailColor = color;
        float peak = max3(color);
        float chroma = peak - min(color.r, min(color.g, color.b));
        float gain = -1.0;
        if (blend == 3u)
        {
            gain = 0.25 * smoothstep(0.62, 0.92, peak);
        }
        else if (battle)
        {
            if (v.textureMode == 0u)
            {
                bool polygon = (v.tpage & 0x2000u) != 0u;
                bool line = !polygon && (v.dither & 2u) != 0u;
                if (line)
                {
                    gain = smoothstep(0.10, 0.62, peak) *
                           (0.85 + 0.25 * smoothstep(0.10, 0.45, chroma));
                }
                else if (polygon)
                {
                    if (untexSpellPage || peak >= 0.72)
                    {
                        gain = evalGenericSpellChroma(
                            color, smoothstep(0.20, 0.78, peak) * smoothstep(0.08, 0.22, chroma),
                            false, elementHint);
                        if (luminousCore && peak > 0.70)
                            gain = max(gain, 0.56 * smoothstep(0.70, 0.96, peak));
                    }
                    else if (pageKey == 0x2fu && colorGrad > 0.002 && peak >= 0.25)
                    {
                        gain = 0.48 * smoothstep(0.18, 0.65, peak);
                    }
                }
            }
            else if (battleFxPage && peak > 0.32 && (chroma > 0.18 || (luminousCore && peak > 0.70)))
            {
                gain = evalGenericSpellChroma(color, smoothstep(0.28, 0.80, peak), true,
                                              elementHint);
                if (gain < 0.0 && luminousCore && peak > 0.70)
                    gain = 0.56 * smoothstep(0.70, 0.96, peak);
            }
        }
        else if (v.textureMode == 0u && pageKey == 0x2fu && colorGrad > 0.002 && peak >= 0.12)
        {
            float fanScale = lightMaskModUbo.spellMod.a > 0.0 ? lightMaskModUbo.spellMod.a : 1.0;
            gain = 0.92 * smoothstep(0.08, 0.36, peak) * fanScale;
        }

        if (gain < 0.0 && allLighting)
        {
            gain = 0.75 * smoothstep(0.14, 0.72, peak) *
                   (0.45 + 0.55 * smoothstep(0.08, 0.30, chroma));
        }
        if (nativeSpell && gain >= 0.0)
        {
            color = retailColor;
            gain *= lightMaskModUbo.spellMod.a;
        }
        else if (luminousCore && elementHint > 0 && (battleFxPage || v.textureMode == 0u) &&
                 gain >= 0.0)
        {
            color = tintNeutralCore(color, elementHint);
        }
        if (hasSpellMod && gain >= 0.0)
        {
            color *= lightMaskModUbo.spellMod.rgb;
            gain *= lightMaskModUbo.spellMod.a;
        }
        if (gain >= 0.0)
        {
            if (gain * max3(color) < 0.035)
                discard;
            float3 emitRgb = color * pow(gain, 1.0 / 2.2);
            SurfaceSample s = makeSurfaceSample(baseFlags | kSurfaceFlagSpellEmit,
                                                actorHeight, max3(emitRgb));
            return makeOutput(float4(emitRgb, 253.0 / 255.0), s, 0.0);
        }
    }

    if (keyed)
    {
        additive = true;
        color = keyedLight;
    }
    else if (glintSuppress)
    {
        additive = false;
    }
    else if (!additive && worldLights && v.textureMode != 0u && !actor && transient)
    {
        float peak = max3(color);
        float chroma = peak - min(color.r, min(color.g, color.b));
        float warmCore = smoothstep(0.72, 0.95, color.r) * smoothstep(0.22, 0.55, color.g) *
                         smoothstep(0.30, 0.58, color.r - color.b) * smoothstep(0.28, 0.55, chroma);
        float coolCore = smoothstep(0.68, 0.94, color.b) *
                         smoothstep(0.24, 0.52, color.b - color.r) * smoothstep(0.24, 0.50, chroma);
        if (warmCore > 0.25)
        {
            additive = true;
            color = float3(1.0, 0.48, 0.12) * (warmCore * 0.58);
        }
        else if (coolCore > 0.30)
        {
            additive = true;
            color = float3(0.45, 0.82, 1.0) * (coolCore * 0.46);
        }
    }

    if (details && keyed)
    {
        SurfaceSample s = makeSurfaceSample(baseFlags | kSurfaceFlagWorldEmit,
                                            actorHeight, max3(keyedLight));
        return makeOutput(float4(keyedLight, authoredCoverage(coverage)), s, invZ, ownerSlot);
    }
    if (hasSpellMod && additive && (!details || transient))
    {
        color = clamp(color * lightMaskModUbo.spellMod.rgb * lightMaskModUbo.spellMod.a,
                      float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    }

    float emitThreshold = battle ? 0.72 : 0.62;
    if (semi && (!additive || max3(color) < emitThreshold))
        discard;
    if (semi && additive)
    {
        float peak = max3(color);
        float softGain = smoothstep(emitThreshold, 0.96, peak);
        if (softGain * peak < 0.015)
            discard;
        float3 emitRgb = color * pow(softGain, 1.0 / 2.2);
        SurfaceSample s = makeSurfaceSample(baseFlags | kSurfaceFlagSpellEmit,
                                            actorHeight, max3(emitRgb));
        return makeOutput(float4(emitRgb, 253.0 / 255.0), s, 0.0);
    }

    float3 outEmit = additive ? color : float3(0.0, 0.0, 0.0);
    uint finalFlags = baseFlags | (additive ? kSurfaceFlagWorldEmit : 0u);
    SurfaceSample finalSurf =
        makeSurfaceSample(finalFlags, actorHeight, max3(outEmit));
    return makeOutput(float4(outEmit, outAlpha), finalSurf, invZ, ownerSlot);
}
