// Pure BoF3 battle spell light emitter profiles (zero uniform dependencies).
// Classifies untextured bolts/fans and textured magic atlas strips across all
// luminous spell families while rejecting flat damage flashes, smoke, and UI.

const uint kBattleUntexPageA = 0x35u;
const uint kBattleUntexPageB = 0xb5u;
const uint kBattleAtlasPage0A = 0x3du;
const uint kBattleAtlasPage0B = 0xbdu;
const uint kBattleAtlasPage1A = 0x3eu;
const uint kBattleAtlasPage1B = 0xbeu;
const uint kBattlePolyFlag = 0x2000u;
const uint kBattleLineFlag = 2u;
const uint kBreathStripClut = 0x7e80u;
const uint kBreathMoteAltClut = 0x7e81u;
const uint kBreathPuffClut = 0x7e82u;
const uint kMeteorSparkClut = 0x7880u;

const float kNoEmitGain = -1.0;
const float kUntexLineGainBase = 0.85;
const float kUntexLineChromaGain = 0.25;
const float kAtlasMinChroma = 0.18;
const float kAtlasMinPeak = 0.32;
const float kNarrowStripGain = 0.70;
const float kWideAtlasGain = 0.56;
const float kDefaultUntexGain = 0.72;

const vec3 kFrostTint = vec3(0.68, 0.92, 1.0);
const vec3 kWaterTint = vec3(0.56, 0.84, 1.0);
const vec3 kThunderAtlasTint = vec3(0.78, 0.72, 1.0);
const vec3 kThunderUntexTint = vec3(0.76, 0.72, 1.0);
const vec3 kShadowAtlasTint = vec3(0.92, 0.54, 0.98);
const vec3 kShadowUntexTint = vec3(0.92, 0.56, 1.0);
const vec3 kWindHealTint = vec3(0.58, 1.0, 0.74);
const vec3 kHolyTint = vec3(1.0, 0.88, 0.52);
const vec3 kFireAtlasTint = vec3(1.0, 0.64, 0.30);
const vec3 kFireUntexTint = vec3(1.0, 0.68, 0.36);
const vec3 kEarthTint = vec3(1.0, 0.78, 0.42);
const vec3 kNeutralSpellTint = vec3(1.0, 0.96, 0.88);

bool isBattleSpellAtlasPage(uint page)
{
    uint idx = page & 0x1fu;
    return (idx >= 0x15u && idx <= 0x17u) || (idx >= 0x1cu && idx <= 0x1fu);
}

vec3 spellElementTintFromMask(int elemMask)
{
    if ((elemMask & (1 << 0)) != 0)
        return kFireAtlasTint;
    if ((elemMask & (1 << 1)) != 0)
        return kFrostTint;
    if ((elemMask & (1 << 2)) != 0)
        return kThunderAtlasTint;
    if ((elemMask & (1 << 3)) != 0)
        return kWindHealTint;
    if ((elemMask & (1 << 4)) != 0)
        return kEarthTint;
    if ((elemMask & (1 << 5)) != 0)
        return kHolyTint;
    return kNeutralSpellTint;
}

// Shared chroma-family classifier across untextured and atlas battle spell emitters.
float evalSpellChromaFamily(inout vec3 color, float energy, bool allowWater, bool strictAtlas)
{
    float rg = color.r - color.g;
    float rb = color.r - color.b;
    float bg = color.b - color.g;
    float gr = color.g - color.r;
    float gb = color.g - color.b;
    float br = color.b - color.r;

    // 1. Ice / Frost cyan.
    if (br > (strictAtlas ? 0.16 : 0.14) && gr > (strictAtlas ? 0.05 : 0.06))
    {
        color *= kFrostTint;
        return (strictAtlas ? 0.70 : 0.78) * energy;
    }
    // 2. Water / Tsunami cerulean.
    if (allowWater && br > 0.18 && bg > 0.10 && color.r < 0.42)
    {
        color *= kWaterTint;
        return 0.66 * energy;
    }
    // 3. Thunder / Psionic / Plasma cobalt-violet.
    if (bg > 0.10 && (strictAtlas ? (color.r >= 0.32 && color.b >= color.r - 0.08) : br > 0.08))
    {
        color *= strictAtlas ? kThunderAtlasTint : kThunderUntexTint;
        return (strictAtlas ? 0.68 : 0.76) * energy;
    }
    // 4. Shadow / DarkFlame / Death / Ebonfire / Myria violet-crimson.
    if (rg > (strictAtlas ? 0.14 : 0.12) && bg > 0.10)
    {
        color *= strictAtlas ? kShadowAtlasTint : kShadowUntexTint;
        return (strictAtlas ? 0.68 : 0.75) * energy;
    }
    // 5. Wind / Heal celadon-emerald.
    if (gr > (strictAtlas ? 0.12 : 0.10) && gb > (strictAtlas ? 0.04 : 0.05))
    {
        color *= kWindHealTint;
        return (strictAtlas ? 0.66 : 0.76) * energy;
    }
    // 6. Holy / Sanctuary parchment-gold.
    if (rb > (strictAtlas ? 0.18 : 0.12) && gb > (strictAtlas ? 0.12 : 0.08) &&
        (!strictAtlas || color.g >= color.r * 0.68))
    {
        color *= kHolyTint;
        return (strictAtlas ? 0.66 : 0.76) * energy;
    }
    // 7. Fire / Flare / Magma / Dragon Flame cinnabar-amber.
    if (rg > (strictAtlas ? 0.14 : 0.12) && rb > (strictAtlas ? 0.22 : 0.20) &&
        (strictAtlas || gb >= 0.0))
    {
        color *= strictAtlas ? kFireAtlasTint : kFireUntexTint;
        return (strictAtlas ? 0.68 : 0.76) * energy;
    }
    return strictAtlas ? kNoEmitGain : (kDefaultUntexGain * energy);
}

float evalUntexturedBattleSpellGain(uint page, uint primTpage, uint primDither, int activeLuminous,
                                     int elemMask, inout vec3 color)
{
    if (page != kBattleUntexPageA && page != kBattleUntexPageB)
    {
        return kNoEmitGain;
    }
    float peak = max(color.r, max(color.g, color.b));
    float chroma = peak - min(color.r, min(color.g, color.b));
    bool polygon = (primTpage & kBattlePolyFlag) != 0u;
    bool line = !polygon && (primDither & kBattleLineFlag) != 0u;
    if (line)
    {
        // Electric and psionic bolts carry crisp chroma; keep neutral white only at high peak.
        color *= mix(vec3(0.92, 0.94, 1.0), vec3(1.0), smoothstep(0.65, 0.95, peak));
        return smoothstep(0.10, 0.62, peak) *
               (kUntexLineGainBase + kUntexLineChromaGain * smoothstep(0.10, 0.45, chroma));
    }
    if (!polygon)
    {
        // Flat tiles (including full-screen white damage flashes) never emit.
        return kNoEmitGain;
    }
    if (activeLuminous != 0 && peak > 0.74 && chroma <= 0.22)
    {
        color *= mix(vec3(1.0), spellElementTintFromMask(elemMask), 0.45);
        return 0.56 * smoothstep(0.74, 0.96, peak);
    }
    float energy = smoothstep(0.20, 0.78, peak) * smoothstep(0.08, 0.22, chroma);
    return evalSpellChromaFamily(color, energy, true, false);
}

float evalAtlasBattleSpellGain(uint page, uint primClut, ivec4 bounds, int activeLuminous,
                               int elemMask, inout vec3 color)
{
    float peak = max(color.r, max(color.g, color.b));
    // Whelp and Flame Breath scroll two eight-row strips. The impact puffs dissipate faster.
    if (page == kBattleAtlasPage1A && primClut == kBreathStripClut &&
        (bounds.x == 0 || bounds.x == 64) && bounds.z - bounds.x == 64 && bounds.w - bounds.y == 8)
    {
        return smoothstep(0.25, 0.75, peak);
    }
    if (page == kBattleAtlasPage0A && primClut == kBreathPuffClut &&
        all(equal(bounds, ivec4(8, 64, 40, 96))))
    {
        return 0.58 * smoothstep(0.32, 0.85, peak);
    }
    // Firebreath motes, Simoon and the long Inferno flame strip.
    if (page == kBattleAtlasPage0A &&
        (primClut == kBreathStripClut || primClut == kBreathMoteAltClut) &&
        all(equal(bounds, ivec4(1, 1, 31, 31))))
    {
        return 0.80 * smoothstep(0.18, 0.65, peak);
    }
    if (page == kBattleAtlasPage0B && primClut == kBreathStripClut &&
        (all(equal(bounds, ivec4(64, 64, 192, 255))) ||
         all(equal(bounds, ivec4(64, 48, 192, 64)))))
    {
        return 0.75 * smoothstep(0.36, 0.85, peak);
    }
    // Lavaburst, Meteor, Ragnarok, Geo Breath and Combustion share a spark cell.
    if (page == kBattleAtlasPage0A && primClut == kMeteorSparkClut &&
        all(equal(bounds, ivec4(0, 128, 32, 160))))
    {
        return 0.88 * smoothstep(0.16, 0.68, peak);
    }
    // Narrow strips build Burn, rings and domes. Wider textured spells (waves,
    // auras and columns) cover many more probes, so keep their spill restrained.
    if ((page == kBattleAtlasPage0A || page == kBattleAtlasPage0B) &&
        (primClut == kBreathStripClut || primClut == kMeteorSparkClut))
    {
        int width = bounds.z - bounds.x;
        if (width == 4 || width == 8)
        {
            return kNarrowStripGain * smoothstep(0.22, 0.78, peak);
        }
        if (width >= 64)
        {
            return kWideAtlasGain * smoothstep(0.48, 0.92, peak);
        }
    }
    // General battle magic page classifier across all battle FX/magic VRAM pages.
    if (!isBattleSpellAtlasPage(page))
    {
        return kNoEmitGain;
    }
    float chroma = peak - min(color.r, min(color.g, color.b));
    if (peak <= kAtlasMinPeak)
    {
        return kNoEmitGain;
    }
    if (chroma <= kAtlasMinChroma)
    {
        // Emit smoothly on white-hot spell core frames without glowing dim neutral smoke.
        if (activeLuminous != 0 && peak > 0.70)
        {
            color *= mix(vec3(1.0), spellElementTintFromMask(elemMask), 0.50);
            return 0.56 * smoothstep(0.70, 0.96, peak);
        }
        return kNoEmitGain;
    }
    return evalSpellChromaFamily(color, smoothstep(0.28, 0.80, peak), true, true);
}
