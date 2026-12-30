module lighting_budget;

import color_space;
import pbr_brdf;
import scene_surface;

// Single-authority cooperative lighting composition and HDR bloom extraction.
// Pure engine-core module matching LightingBudgetUbo in shader_contracts.h (64 bytes std140).

public static const uint kBudgetFlagHdrActive = 1u << 0u;
public static const uint kBudgetFlagArenaMode = 1u << 1u;
public static const uint kBudgetFlagPaperRoll = 1u << 2u;

public struct LightingBudget
{
    // Row 0 (bytes 0..15): display headroom and additive ceilings
    public float hdrHeadroom;
    public float worldAdditiveLimit;
    public float battleAdditiveLimit;
    public float paperShoulder;

    // Row 1 (bytes 16..31): shadow sovereignty, GI bounce, and transient spell budget
    public float shadowMaxOpacity;
    public float multiBounceLift;
    public float giCeiling;
    public float spellAccentCap;

    // Row 2 (bytes 32..47): actor pigment and ink preservation curve
    public float actorPaperWhiteGain;
    public float actorPigmentGain;
    public float actorInkThresholdLo;
    public float actorInkThresholdHi;

    // Row 3 (bytes 48..63): specular shaping, bloom threshold, and mode bitflags
    public float specCap;
    public float bloomThreshold;
    public float bloomSoftKnee;
    public uint budgetFlags;
};

public struct CooperativeLightOut
{
    public float3 displayLinear;
    public float3 bloomExcess;
};

public LightingBudget defaultLightingBudget()
{
    LightingBudget b;
    b.hdrHeadroom = 1.0;
    b.worldAdditiveLimit = 0.30;
    b.battleAdditiveLimit = 0.11;
    b.paperShoulder = 0.72;
    b.shadowMaxOpacity = 0.74;
    b.multiBounceLift = 0.18;
    b.giCeiling = 0.32;
    b.spellAccentCap = 0.18;
    b.actorPaperWhiteGain = 0.025;
    b.actorPigmentGain = 0.06;
    b.actorInkThresholdLo = 0.10;
    b.actorInkThresholdHi = 0.24;
    b.specCap = 0.18;
    b.bloomThreshold = 0.92;
    b.bloomSoftKnee = 0.25;
    b.budgetFlags = kBudgetFlagPaperRoll;
    return b;
}

// Smooth Reinhard specular knee retaining highlight peaks without flat clipping.
public float3 shapeSpecularKnee(float3 specular, float specCap)
{
    float3 s = max(specular, float3(0.0, 0.0, 0.0));
    float cap = max(specCap, 1e-4);
    return s / (float3(1.0, 1.0, 1.0) + s / cap);
}

// Smoothly cap localized transient spell accent so spells never blow out surfaces
// or evict persistent world lights.
public float3 capSpellAccent(float3 spellAccent, float spellCap)
{
    float3 s = max(spellAccent, float3(0.0, 0.0, 0.0));
    float cap = max(spellCap, 0.0);
    if (cap <= 1e-5)
        return float3(0.0, 0.0, 0.0);
    float peak = max3(s);
    if (peak <= 1e-5)
        return float3(0.0, 0.0, 0.0);
    float limited = (peak * cap) / max(peak + cap, 1e-5);
    return s * (limited / peak);
}

// Unified actor ink, chroma, and positive-headroom preservation curve.
public float3 preserveActorPigment(float3 albedo, float3 lit, float shadowAtten,
                                   LightingBudget budget)
{
    float3 base = max(albedo, float3(0.0, 0.0, 0.0));
    float baseLuma = luma709(sceneRgb(saturate3(base)));
    float inkGate = smoothstep(budget.actorInkThresholdLo, budget.actorInkThresholdHi, baseLuma);

    // Keep dark hand-inked contours intact while permitting clean shadow shading on midtones.
    float3 shaded = lerp(base, min(lit, base), inkGate);
    float3 added = max(lit - base, float3(0.0, 0.0, 0.0));

    // A shadowed actor should not pick up positive bright halos on its shadowed side.
    float positiveGate = inkGate * saturate(1.0 - shadowAtten * 1.5);
    float3 limit = min(float3(budget.actorPaperWhiteGain, budget.actorPaperWhiteGain,
                              budget.actorPaperWhiteGain),
                       base * max(budget.actorPigmentGain, 0.0)) *
                   positiveGate;
    float3 boundedAdded = added * limit / max(added + limit, float3(1e-6, 1e-6, 1e-6));
    return shaded + boundedAdded;
}

// Monotonic soft paper shoulder for non-actor scenery highlights.
public float3 applyPaperShoulder(float3 baseLin, float3 litLin, float shoulder, float ceiling)
{
    float c = max(ceiling, 1.0);
    float start = clamp(shoulder, 0.25, 0.96) * c;
    float peak = max3(litLin);
    if (peak <= start)
        return litLin;
    float span = max(c - start, 1e-4);
    float excess = peak - start;
    float rolled = start + (excess * span) / (excess + span);
    float3 result = litLin * (rolled / max(peak, 1e-6));
    // Never darken already-painted paper white below the original albedo.
    return max(result, min(baseLin, float3(c, c, c)));
}

// Single-source HDR bloom excess extractor (strictly zero on UI and non-emissive actors).
public float3 extractBloomExcess(float3 linearColor, SurfaceSample surface, LightingBudget budget)
{
    if (surface.isUi)
        return float3(0.0, 0.0, 0.0);
    if (surface.isActorCaster && !surface.isPersistentEmitter && !surface.isTransientSpell)
        return float3(0.0, 0.0, 0.0);

    float3 c = max(linearColor, float3(0.0, 0.0, 0.0));
    float threshold = max(budget.bloomThreshold, 1e-4);
    float peak = max3(c);
    float knee = max(threshold * max(budget.bloomSoftKnee, 0.0), 1e-5);
    float soft = clamp(peak - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(peak - threshold, soft) / max(peak, 1e-5);
    return c * saturate(contrib);
}

// Master cooperative lighting composer enforcing all 5 invariants in one place:
// 1. Energy conservation: kD = (1 - fresnel) * (1 - metallic) before adding specular.
// 2. Shadow sovereignty: shadows attenuate direct light while GI uses bounded multiBounceLift.
// 3. Persistent world light vs transient spell separation via spellAccentCap.
// 4. Unified actor pigment, ink, and chroma protection when surface.isActorCaster is true.
// 5. Single soft paper shoulder and unified HDR bloomExcess extraction (zero on UI).
public CooperativeLightOut composeCooperativeLighting(
    float3 albedo,
    SurfaceSample surface,
    float3 directKey,
    float3 directLocal,
    float3 specular,
    float3 giDiffuse,
    float shadowVis,
    float3 spellAccent,
    float3 fresnel,
    float metallic,
    LightingBudget budget)
{
    CooperativeLightOut outLight;
    float3 base = max(albedo, float3(0.0, 0.0, 0.0));

    // UI bypasses world lighting, shadows, paper shoulder, and bloom unconditionally.
    if (surface.isUi)
    {
        outLight.displayLinear = base;
        outLight.bloomExcess = float3(0.0, 0.0, 0.0);
        return outLight;
    }

    float hdrHeadroom = max(budget.hdrHeadroom, 1.0);
    bool hdrActive = (budget.budgetFlags & kBudgetFlagHdrActive) != 0u || hdrHeadroom > 1.01;
    bool arenaMode = (budget.budgetFlags & kBudgetFlagArenaMode) != 0u;
    bool paperRoll = (budget.budgetFlags & kBudgetFlagPaperRoll) != 0u;

    // Invariant 1: energy-conserving diffuse weight and smooth specular knee.
    float3 kD = saturate3(float3(1.0, 1.0, 1.0) - saturate3(fresnel)) * saturate(1.0 - metallic);
    float3 specShaped = shapeSpecularKnee(specular, budget.specCap);

    // Invariant 2: shadow sovereignty with bounded multi-bounce GI lift.
    float shadowAtten = surfaceReceivesShadows(surface)
                            ? clamp(1.0 - saturate(shadowVis), 0.0,
                                    clamp(budget.shadowMaxOpacity, 0.0, 0.95))
                            : 0.0;
    float effectiveVis = 1.0 - shadowAtten;
    float3 mbVis = evalMultiBounceAo(effectiveVis, saturate3(base));
    float3 shadowBounceVis =
        lerp(float3(effectiveVis, effectiveVis, effectiveVis), mbVis,
             saturate(budget.multiBounceLift));

    // Key light obeys cast shadow visibility; pre-occluded local lights remain active in key shadows.
    float3 keyTerm = (base * kD * max(directKey, float3(0.0, 0.0, 0.0)) + specShaped) *
                     effectiveVis;
    float3 localTerm = base * kD * max(directLocal, float3(0.0, 0.0, 0.0));
    float3 directTerm = keyTerm + localTerm;

    // Radiance Cascades GI is already occluded by 2D obstacles; do not double-darken by cast shadow.
    float giCap = max(budget.giCeiling, 0.0);
    float3 boundedGi = min(max(giDiffuse, float3(0.0, 0.0, 0.0)), float3(giCap, giCap, giCap));
    float3 indirectTerm = base * kD * boundedGi;

    // Invariant 3: transient spell accents stay bounded and separate from persistent lights.
    float3 boundedSpell = capSpellAccent(spellAccent, budget.spellAccentCap);
    float3 spellTerm = surface.isTransientSpell
                           ? boundedSpell
                           : (boundedSpell * kD * lerp(effectiveVis, 1.0, 0.25));

    float3 composed = base * shadowBounceVis + directTerm + indirectTerm + spellTerm;

    // Invariant 4: unified actor pigment protection vs scenery additive budget.
    if (surface.isActorCaster)
    {
        composed = preserveActorPigment(base, composed, shadowAtten, budget);
    }
    else
    {
        float addLimit = arenaMode ? budget.battleAdditiveLimit : budget.worldAdditiveLimit;
        composed = applySoftKneeAdditiveLimit(base * shadowBounceVis, composed, addLimit,
                                              hdrHeadroom, hdrActive);
    }

    // Invariant 5: single soft paper shoulder and unified HDR bloomExcess extraction.
    float3 preShoulder = composed;
    if (paperRoll && !surface.isActorCaster && !surface.isPersistentEmitter &&
        !surface.isTransientSpell)
    {
        composed = applyPaperShoulder(base * shadowBounceVis, composed, budget.paperShoulder,
                                      hdrHeadroom);
    }

    float3 bloomSource = (surface.isPersistentEmitter || surface.isTransientSpell)
                             ? max(preShoulder, composed)
                             : composed;
    outLight.bloomExcess = extractBloomExcess(bloomSource, surface, budget);
    outLight.displayLinear = clamp(composed, float3(0.0, 0.0, 0.0),
                                   float3(hdrHeadroom, hdrHeadroom, hdrHeadroom));
    return outLight;
}

public CooperativeLightOut composeCooperativeLighting(
    float3 albedo,
    SurfaceSample surface,
    float3 directKey,
    float3 directLocal,
    float3 specular,
    float3 giDiffuse,
    float shadowVis,
    float3 spellAccent,
    float fresnel,
    float metallic,
    LightingBudget budget)
{
    return composeCooperativeLighting(albedo, surface, directKey, directLocal, specular, giDiffuse,
                                      shadowVis, spellAccent, float3(fresnel, fresnel, fresnel),
                                      metallic, budget);
}
