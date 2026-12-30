module combat_aura_fx;

import color_space;
import lighting_budget;
import scene_surface;
import stylized_shading;

// Pure engine-core combatant aura, presence, foot shadow, and impact wave module.
// Declares zero global textures or uniform buffers; all inputs are passed explicitly.

public static const int kMaxCombatantAnchors = 6;

public static const uint kAuraFlagMuted = 1u << 0u;
public static const uint kAuraFlagSacredHalo = 1u << 1u;
public static const uint kAuraFlagDepthValid = 1u << 2u;

// Matches CombatantAnchorUbo in shader_contracts.h (48 bytes std140).
public struct CombatantAnchor
{
    public float4 anchorPos;             // xy = mask position, z = archetype kind, w = status strength
    public float4 anchorCol;             // rgb = linear pigment, w = beam strength
    public float4 footXY_viewZ_teamSign; // xy = projected feet, z = positive view Z, w = team sign
};

// Matches AuraStyleUbo in shader_contracts.h (48 bytes std140).
public struct AuraStyle
{
    // Row 0 (bytes 0..15): primary aura and presence gains
    public float beamGroundGain;
    public float presenceFillGain;
    public float presenceRimGain;
    public float focusGain;

    // Row 1 (bytes 16..31): arena rim, halo, combined cap, and scene fade
    public float arenaRimGain;
    public float auraHaloGain;
    public float combinedAuraCap;
    public float sceneFade;

    // Row 2 (bytes 32..47): effect level, animation clock, flags, and focal length
    public float effectLevel;
    public float animTime;
    public uint auraFlags;
    public float focalPixels;
};

public AuraStyle defaultAuraStyle()
{
    AuraStyle s;
    s.beamGroundGain = 0.056;
    s.presenceFillGain = 0.032;
    s.presenceRimGain = 0.083;
    s.focusGain = 0.085;
    s.arenaRimGain = 0.072;
    s.auraHaloGain = 0.072;
    s.combinedAuraCap = 0.12;
    s.sceneFade = 1.0;
    s.effectLevel = 1.0;
    s.animTime = 0.0;
    s.auraFlags = 0u;
    s.focalPixels = 256.0;
    return s;
}

// Subtle cool atmospheric haze on distant arena floors behind the combat focus plane.
public float3 evalArenaDepthHaze(float surfaceZ, float focusZ, float lumaGate, AuraStyle aura)
{
    if (surfaceZ <= 0.0 || focusZ <= 0.0 || lumaGate <= 0.0 || aura.effectLevel <= 0.001)
        return float3(0.0, 0.0, 0.0);
    float haze = smoothstep(1.08, 1.40, surfaceZ / focusZ);
    return float3(0.45, 0.60, 0.85) * (haze * 0.016 * min(aura.effectLevel, 1.0) * lumaGate);
}

// Two slow currents rise from the anchor foot with bounded combined amplitude.
public float2 evalAuraFlow(float2 offset, float animTime)
{
    float2 phase = animTime * float2(1.43, 2.17) + offset.y * float2(0.14, 0.23) +
                   offset.x * float2(0.08, -0.17);
    return 0.65 * sin(phase) + 0.35 * sin(phase.yx + float2(1.2, 0.6));
}

// Match a pixel to the nearest combatant footprint independent of active status effects.
public int nearestCombatant(CombatantAnchor combatants[kMaxCombatantAnchors], int count, float2 p,
                            SurfaceSample surface, float surfaceZ)
{
    int clampedCount = clamp(count, 0, kMaxCombatantAnchors);
    float2 foot = p + float2(0.0, surface.actorHeight);
    float2 invExtent =
        surface.isActorCaster ? float2(1.0 / 24.0, 1.0 / 12.0) : float2(1.0 / 10.0, 1.0 / 4.0);
    float closest = 1.0;
    int match = -1;
    for (int i = 0; i < clampedCount; ++i)
    {
        float4 anchor = combatants[i].footXY_viewZ_teamSign;
        if (anchor.x < -500.0)
            continue;
        float2 offset = (foot - anchor.xy) * invExtent;
        float d2 = dot(offset, offset);
        if (d2 >= closest)
            continue;
        if (!surface.isActorCaster && surfaceZ > 0.0 && anchor.z > 0.0 &&
            abs(surfaceZ - anchor.z) > 0.04 * surfaceZ)
            continue;
        match = i;
        closest = d2;
    }
    return match;
}

public float evalCombatantFootShadow(float2 p, float3 foot, float surfaceZ, float floorVis,
                                     float strength, bool depthValid)
{
    float2 d = (p - foot.xy - float2(0.0, 0.6)) / float2(8.5, 2.8);
    float weight = 1.0 - smoothstep(0.04, 1.0, dot(d, d));
    if (weight <= 0.0)
        return 0.0;
    if (depthValid)
    {
        if (surfaceZ <= 0.0)
            return 0.0;
        if (foot.z > 0.0)
            weight *= 1.0 - smoothstep(0.02, 0.04, abs(foot.z - surfaceZ) / surfaceZ);
        weight *= saturate(floorVis);
    }
    return min(weight * 0.32 * max(strength, 0.0), 0.38);
}

public float3 evalCombatantPresence(float3 silhouetteNormal, float3 keyDir, float teamSign,
                                    float visibility, float inkGate, float rimStrength,
                                    AuraStyle style)
{
    float side = saturate(dot(silhouetteNormal.xy, keyDir.xy) * 2.0);
    float3 pigment =
        lerp(float3(0.85, 0.94, 1.0), float3(1.0, 0.93, 0.82), saturate(0.5 + teamSign * 0.5));
    float keyFill = style.presenceFillGain * saturate(dot(silhouetteNormal, keyDir)) *
                    min(max(style.effectLevel, 0.0), 1.0);
    float rim = style.presenceRimGain * saturate(side * rimStrength);
    return (keyFill + pigment * rim) * (saturate(visibility) * inkGate * saturate(style.sceneFade));
}

public float3 evalGroundAuraBeam(float2 pos, float4 anchorPos, float4 anchorCol, float inkGate,
                                 float animTime, float2 flow, AuraStyle style)
{
    float dx = pos.x - anchorPos.x;
    float dy = pos.y - anchorPos.y;
    float plume = dx + flow.x * smoothstep(0.0, 30.0, -dy) * 2.4;
    float colX = exp(-(plume * plume) / (128.0 + 14.0 * flow.y));
    float envY = (1.0 - smoothstep(-2.0, 10.0, dy)) * smoothstep(-46.0, -22.0, dy);
    float3 beamCol = anchorCol.rgb;
    float wave = archetypeBeamWave(float2(plume, dy), plume, dy, anchorPos.z,
                                   animTime + 0.12 * flow.y, anchorCol.rgb, beamCol);
    float beam = colX * envY * wave * anchorCol.w * clamp(anchorPos.w, 0.0, 1.45);
    return beamCol * style.beamGroundGain * saturate(beam) * inkGate;
}

// Pure geometric shockwave/ripple crest strength for combat impacts.
public float evalCombatImpactWave(float2 p, float4 impactPos, float4 impactColor, AuraStyle style)
{
    if (abs(impactPos.w) <= 0.001)
        return 0.0;
    float2 dv = p - impactPos.xy;
    float dist = length(dv);
    float prog = abs(impactPos.w);
    float rad = max(impactPos.z, 12.0);
    float crest = (dist - prog * rad) / 5.5;
    float wave = impactPos.w < 0.0
                     ? exp(-crest * crest) * (1.0 - prog)
                     : exp(-(dist * dist) / max(rad * rad * 0.45, 16.0)) * (1.0 - prog) *
                           sin(dist * 0.45 - prog * 9.0);
    if (impactPos.w < 0.0)
    {
        float echo = crest + 1.65;
        wave += 0.42 * exp(-echo * echo) * (1.0 - prog);
    }
    return max(wave, 0.0) * impactColor.w * min(max(style.effectLevel, 0.0), 1.25);
}

// Evaluate ground-plane combatant auras, focus pools, and status beams cleanly bounded
// by LightingBudget so overlapping auras cooperate with shadows and actor pigment protection.
public float3 evalCombatantAuras(CombatantAnchor combatants[kMaxCombatantAnchors], int count,
                                 float2 p, float4 focusPos, float floorZ, float floorSupportWeight,
                                 float lumaGate, SurfaceSample surface, LightingBudget budget,
                                 AuraStyle style)
{
    // Strictly keep floor aura beams off UI, actor sprites, raised props, and emitters.
    if (surface.isUi || surface.isActorCaster || !surface.isGroundReceiver ||
        surface.isPersistentEmitter || surface.isTransientSpell)
        return float3(0.0, 0.0, 0.0);

    bool muted = (style.auraFlags & kAuraFlagMuted) != 0u;
    bool sacred = (style.auraFlags & kAuraFlagSacredHalo) != 0u;
    bool depthValid = (style.auraFlags & kAuraFlagDepthValid) != 0u;
    int clampedCount = clamp(count, 0, kMaxCombatantAnchors);

    float3 add = float3(0.0, 0.0, 0.0);
    float time = muted ? 0.0 : style.animTime;
    float support = saturate(floorSupportWeight);
    if (support <= 0.001 || lumaGate <= 0.001)
        return float3(0.0, 0.0, 0.0);

    for (int a = 0; a < clampedCount; ++a)
    {
        float4 ap = combatants[a].anchorPos;
        float3 foot = combatants[a].footXY_viewZ_teamSign.xyz;
        if (foot.x < -500.0)
            continue;
        bool active = all(abs(foot.xy - focusPos.xy) < 0.5);
        bool target = !muted && all(abs(foot.xy - focusPos.zw) < 0.5);
        if (ap.w <= 0.001 && !active && !target)
            continue;

        float2 offset = p - foot.xy;
        if (abs(offset.x) >= 34.0 || offset.y <= -50.0 || offset.y >= 20.0)
            continue;

        float depthGate = 1.0;
        float radius = 14.0;
        if (depthValid && floorZ > 0.0 && foot.z > 0.0)
        {
            float err = abs(floorZ - foot.z) / foot.z;
            if (err >= 0.04)
                continue;
            depthGate = 1.0 - smoothstep(0.015, 0.04, err);
            radius = clamp(72.0 * max(style.focalPixels, 1.0) / foot.z, 7.0, 22.0);
        }

        float ink = lumaGate * support * depthGate;
        if (ink <= 0.001)
            continue;

        float phase = muted ? 0.0 : time + float(a) * 1.73;
        float2 flow = muted ? float2(0.0, 0.0) : evalAuraFlow(offset, phase);
        float2 uv = offset / (radius * float2(1.0, 0.42));
        float pool = 1.0 - smoothstep(0.0, 1.5, length(uv));

        if (active || target)
        {
            float gain = target ? style.arenaRimGain : style.focusGain;
            add += float3(1.0, 0.86, 0.62) * gain * pool * (0.92 + 0.08 * flow.y) *
                   saturate(style.effectLevel) * ink;
        }

        if (ap.w <= 0.001)
            continue;

        float4 anchoredPos = float4(foot.xy, ap.z, ap.w);
        float4 ac = combatants[a].anchorCol;
        if (!muted)
            add += evalGroundAuraBeam(p, anchoredPos, ac, ink, phase, flow, style);

        float halo = sacred ? (pool * (1.0 + 0.08 * flow.x) + sacredCrestHalo(uv, phase) * 0.35)
                            : (muted ? 0.0 : pool * (0.84 + 0.16 * flow.y));
        add += ac.rgb * (style.auraHaloGain * halo * ap.w * ink);
    }

    // Cooperate with LightingBudget: combined auras share a single bounded spell accent ceiling.
    float auraCap = min(max(style.combinedAuraCap, 0.0), max(budget.spellAccentCap, 0.0));
    return capSpellAccent(add * saturate(style.sceneFade), auraCap);
}
