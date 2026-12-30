module spell_light_profiles;

// Pure BoF3 battle spell light emitter profiles (zero uniform dependencies).
// Classifies untextured bolts/fans and textured magic atlas strips across all
// luminous spell families while rejecting flat damage flashes, smoke, and UI.

static const uint kBattleUntexPageA = 0x35u;
static const uint kBattleUntexPageB = 0xb5u;
static const uint kBattleAtlasPage0A = 0x3du;
static const uint kBattleAtlasPage0B = 0xbdu;
static const uint kBattleAtlasPage1A = 0x3eu;
static const uint kBattleAtlasPage1B = 0xbeu;
static const uint kBattlePolyFlag = 0x2000u;
static const uint kBattleLineFlag = 2u;
static const uint kBreathStripClut = 0x7e80u;
static const uint kBreathMoteAltClut = 0x7e81u;
static const uint kBreathPuffClut = 0x7e82u;
static const uint kMeteorSparkClut = 0x7880u;

static const float kNoEmitGain = -1.0;
static const float kUntexLineGainBase = 0.85;
static const float kUntexLineChromaGain = 0.25;
static const float kAtlasMinChroma = 0.18;
static const float kAtlasMinPeak = 0.32;
static const float kNarrowStripGain = 0.70;
static const float kWideAtlasGain = 0.56;
static const float kDefaultUntexGain = 0.72;

static const float3 kFrostTint = float3(0.68, 0.92, 1.0);
static const float3 kWaterTint = float3(0.56, 0.84, 1.0);
static const float3 kThunderAtlasTint = float3(0.78, 0.72, 1.0);
static const float3 kThunderUntexTint = float3(0.76, 0.72, 1.0);
static const float3 kShadowAtlasTint = float3(0.92, 0.54, 0.98);
static const float3 kShadowUntexTint = float3(0.92, 0.56, 1.0);
static const float3 kWindHealTint = float3(0.58, 1.0, 0.74);
static const float3 kHolyTint = float3(1.0, 0.88, 0.52);
static const float3 kFireAtlasTint = float3(1.0, 0.64, 0.30);
static const float3 kFireUntexTint = float3(1.0, 0.68, 0.36);
static const float3 kEarthTint = float3(1.0, 0.78, 0.42);
static const float3 kNeutralSpellTint = float3(0.92, 0.96, 1.0);

public bool isBattleSpellAtlasPage(uint page)
{
    uint idx = page & 0x1fu;
    return (idx >= 0x15u && idx <= 0x17u) || (idx >= 0x1cu && idx <= 0x1fu);
}

// ResolveElementalSignature owns the retail bit order and multi-element priority.
public float3 spellElementTint(int elementHint)
{
    if (elementHint == 1)
        return kFireAtlasTint;
    if (elementHint == 2)
        return kFrostTint;
    if (elementHint == 3)
        return kThunderAtlasTint;
    if (elementHint == 4)
        return kWindHealTint;
    if (elementHint == 5)
        return kEarthTint;
    if (elementHint == 6)
        return kHolyTint;
    if (elementHint == 7)
        return kShadowAtlasTint;
    return kNeutralSpellTint;
}

// Shared white cores on the breath, meteor and beam strips contain no hue of
// their own. Keep the retail palette on the coloured tail of each effect.
public float3 tintSpellCore(float3 color, int elementHint)
{
    float peak = max(color.r, max(color.g, color.b));
    float spread = peak - min(color.r, min(color.g, color.b));
    float weight = smoothstep(0.66, 0.96, peak) * (1.0 - smoothstep(0.04, 0.22, spread));
    // Neutral atlas and polygon profiles can already carry the element hue.
    // Aim at one common tint instead of multiplying the emission a second time.
    float3 core = peak * lerp(float3(1.0, 1.0, 1.0), spellElementTint(elementHint), 0.56);
    return lerp(color, min(color, core), weight);
}

public bool flatBattleFlash(uint tpage, uint dither)
{
    return (tpage & kBattlePolyFlag) == 0u && (dither & kBattleLineFlag) == 0u;
}

// Shared chroma-family classifier across untextured and atlas battle spell emitters.
public float evalSpellChromaFamily(inout float3 color, float energy, bool allowWater,
                                   bool strictAtlas, int elementHint)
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
    // Ochre earth, orange fire and gold light share the same warm ramp.
    // The retail element distinguishes their bright ridges before hue alone can.
    bool warm = rb > 0.12 && gb >= 0.0 && rg >= 0.0;
    if (warm && elementHint == 5)
    {
        color *= kEarthTint;
        return (strictAtlas ? 0.60 : 0.68) * energy;
    }
    bool fire = warm && elementHint == 1;
    // 6. Holy / Sanctuary parchment-gold.
    if (!fire && rb > (strictAtlas ? 0.18 : 0.12) && gb > (strictAtlas ? 0.12 : 0.08) &&
        (!strictAtlas || color.g >= color.r * 0.68))
    {
        color *= kHolyTint;
        return (strictAtlas ? 0.66 : 0.76) * energy;
    }
    // 7. Fire / Flare / Magma / Dragon Flame cinnabar-amber.
    if (fire || (rg > (strictAtlas ? 0.14 : 0.12) && rb > (strictAtlas ? 0.22 : 0.20) &&
                 (strictAtlas || gb >= 0.0)))
    {
        color *= strictAtlas ? kFireAtlasTint : kFireUntexTint;
        return (strictAtlas ? 0.68 : 0.76) * energy;
    }
    return strictAtlas ? kNoEmitGain : (kDefaultUntexGain * energy);
}

// Holy columns can outlive the cast flag while the element is still known.
public bool spellHasLuminousCore(int activeLuminous, int elementHint)
{
    return activeLuminous != 0 || elementHint == 6;
}

// A bright atlas core can cross the neutral threshold before the painted
// flame or ice profile takes over. Blend both pigment and gain over that gap.
float activeSpellGain(inout float3 color, float peak, float chroma, float energy,
                      int activeLuminous, int elementHint, bool atlas)
{
    bool luminous = spellHasLuminousCore(activeLuminous, elementHint);
    float coreWeight = luminous ? 1.0 - smoothstep(0.22, 0.34, chroma) : 0.0;
    if (!atlas)
        coreWeight *= smoothstep(0.70, 0.82, peak);
    float3 pigment = color;
    float gain = 0.0;
    if (coreWeight < 1.0)
        gain = evalSpellChromaFamily(color, energy, true, atlas, elementHint);
    if (coreWeight <= 0.0)
        return gain;
    float3 tint = lerp(1.0, spellElementTint(elementHint), atlas ? 0.50 : 0.45);
    color = lerp(color, pigment * tint, coreWeight);
    float coreGain = 0.56 * smoothstep(atlas ? 0.70 : 0.74, 0.96, peak);
    return lerp(max(0.0, gain), coreGain, coreWeight);
}

public float evalUntexturedBattleSpellGain(uint page, uint primTpage, uint primDither,
                                           int activeLuminous, int elementHint, inout float3 color)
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
        color *= lerp(float3(0.92, 0.94, 1.0), float3(1.0, 1.0, 1.0), smoothstep(0.65, 0.95, peak));
        return smoothstep(0.10, 0.62, peak) *
               (kUntexLineGainBase + kUntexLineChromaGain * smoothstep(0.10, 0.45, chroma));
    }
    if (!polygon)
    {
        // Flat tiles (including full-screen white damage flashes) never emit.
        return kNoEmitGain;
    }
    float energy = smoothstep(0.20, 0.78, peak) * smoothstep(0.08, 0.22, chroma);
    return activeSpellGain(color, peak, chroma, energy, activeLuminous, elementHint, false);
}

public float evalAtlasBattleSpellGain(uint page, uint primClut, int4 bounds, int activeLuminous,
                                      int elementHint, inout float3 color)
{
    float peak = max(color.r, max(color.g, color.b));
    // Whelp and Flame Breath scroll two eight-row strips. The impact puffs dissipate faster.
    if (page == kBattleAtlasPage1A && primClut == kBreathStripClut &&
        (bounds.x == 0 || bounds.x == 64) && bounds.z - bounds.x == 64 && bounds.w - bounds.y == 8)
    {
        return smoothstep(0.25, 0.75, peak);
    }
    if (page == kBattleAtlasPage0A && primClut == kBreathPuffClut &&
        all(bounds == int4(8, 64, 40, 96)))
    {
        return 0.58 * smoothstep(0.32, 0.85, peak);
    }
    // Firebreath motes, Simoon and the long Inferno flame strip.
    if (page == kBattleAtlasPage0A &&
        (primClut == kBreathStripClut || primClut == kBreathMoteAltClut) &&
        all(bounds == int4(1, 1, 31, 31)))
    {
        return 0.80 * smoothstep(0.18, 0.65, peak);
    }
    if (page == kBattleAtlasPage0B && primClut == kBreathStripClut &&
        (all(bounds == int4(64, 64, 192, 255)) ||
         all(bounds == int4(64, 48, 192, 64))))
    {
        return 0.75 * smoothstep(0.36, 0.85, peak);
    }
    // Lavaburst, Meteor, Ragnarok, Geo Breath and Combustion share a spark cell.
    if (page == kBattleAtlasPage0A && primClut == kMeteorSparkClut &&
        all(bounds == int4(0, 128, 32, 160)))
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
    if (chroma <= kAtlasMinChroma && (!spellHasLuminousCore(activeLuminous, elementHint) || peak <= 0.70))
    {
        return kNoEmitGain;
    }
    return activeSpellGain(color, peak, chroma, smoothstep(0.28, 0.80, peak),
                           activeLuminous, elementHint, true);
}
