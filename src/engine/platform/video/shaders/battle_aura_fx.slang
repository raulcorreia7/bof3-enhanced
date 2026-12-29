// Battle presentation FX, impact refraction, character aura beams, elemental prism, and crests.
// Requires LightUbo/LightCompositeModUbo, scene/mask/texDepth, color_space,
// light_surface.slang, depth_normals.slang, yoshikawa_stylize, and radiance_gi.slang.

// These gains are linear-light contributions, scaled by the selected effect level.
static const float kBeamEdge = 0.145;
static const float kBeamFill = 0.058;
static const float kBeamGround = 0.105;
static const float kPresenceFill = 0.032;
static const float kPresenceRim = 0.083;
static const float kCrestGain = 0.23;
static const float kCrestLimit = 0.22;
static const float kFocusGain = 0.085;
static const float kArenaRim = 0.072;
static const float kAuraHalo = 0.115;
static const float kAuraRays = 0.098;
static const float kEchoWidth = 1.65;
static const float kEchoIntensity = 0.42;

float evalBattleImpactRefraction(float2 p, float2 maskToSrc, float2 invSceneSize,
                                 inout float3 baseSrgb)
{
    if (abs(battleImpactPos.w) <= 0.001)
        return 0.0;
    float2 dv = p - battleImpactPos.xy;
    float dist = length(dv);
    float prog = abs(battleImpactPos.w);
    float rad = max(battleImpactPos.z, 12.0);
    float crest = (dist - prog * rad) / 5.5;
    float wave = battleImpactPos.w < 0.0
                     ? exp(-crest * crest) * (1.0 - prog)
                     : exp(-(dist * dist) / max(rad * rad * 0.45, 16.0)) * (1.0 - prog) *
                           sin(dist * 0.45 - prog * 9.0);
    if (battleImpactPos.w < 0.0)
    {
        float echo = crest + kEchoWidth;
        wave += kEchoIntensity * exp(-echo * echo) * (1.0 - prog);
    }
    // Diorama uses the crest for the impact. Keep the underlying pose and its
    // shadow registered to the same pixel, including thin weapon silhouettes.
    float strength = max(wave, 0.0) * battleImpactColor.w * min(modernParams.z, 1.25);
    if (hasDioramaDetails())
        return strength;
    float2 dir = dist > 0.5 ? (dv / dist) : float2(0.0, 0.0);
    float2 disp1x = dir * clamp(wave * 0.18 * min(modernParams.z, 1.0), -0.25, 0.25);
    if (dot(disp1x, disp1x) > 0.01 && surface(p + disp1x).a >= 0.1)
    {
        float2 dispUv = clamp(srcRect.xy + (p + disp1x) * maskToSrc, srcRect.xy + float2(0.5, 0.5),
                              srcRect.xy + srcRect.zw - float2(0.5, 0.5)) *
                        invSceneSize;
        baseSrgb = scene.SampleLevel(dispUv, 0.0).rgb;
    }
    return strength;
}

// A footprint match is independent of status. A nearby character's beam must
// not attach to the face of a sprite crossing in front of it.
int nearestCombatant(float2 p, float height, float surfaceZ, int count, bool actor)
{
    float2 foot = p + float2(0.0, height);
    float2 invExtent = actor ? float2(1.0 / 24.0, 1.0 / 12.0) : float2(1.0 / 10.0, 1.0 / 4.0);
    float closest = 1.0;
    int match = -1;
    for (int i = 0; i < count; ++i)
    {
        float4 anchor = combatants[i].footXY_viewZ_teamSign;
        if (anchor.x < -500.0)
            continue;
        float2 offset = (foot - anchor.xy) * invExtent;
        float d2 = dot(offset, offset);
        if (d2 >= closest)
            continue;
        if (!actor && surfaceZ > 0.0 && anchor.z > 0.0 &&
            abs(surfaceZ - anchor.z) > 0.04 * surfaceZ)
            continue;
        match = i;
        closest = d2;
    }
    return match;
}

float combatantFootShadow(float2 p, float3 foot, float z, float strength)
{
    float2 d = (p - foot.xy - float2(0.0, 0.6)) / float2(8.5, 2.8);
    float weight = 1.0 - smoothstep(0.04, 1.0, dot(d, d));
    if (weight <= 0.0)
        return 0.0;
    if (depthWetParams.y > 0.5 && viewParams.w > 0.5)
    {
        if (z <= 0.0)
            return 0.0;
        if (foot.z > 0.0)
            weight *= 1.0 - smoothstep(0.02, 0.04, abs(foot.z - z) / z);
        weight *= floorVisibility(p, z, floor(foot.xy) + 0.5, viewParams.z);
    }
    return min(weight * 0.32 * strength, 0.38);
}

float3 combatantPresence(float3 silhouette, float3 key, float team, float visibility,
                         float ink, float rimStrength)
{
    // Both teams share the same light and value range. The slight temperature
    // shift lives on the lit edge, leaving the original interior palette intact.
    float side = saturate(dot(silhouette.xy, key.xy) * 2.0);
    float3 pigment = lerp(float3(0.85, 0.94, 1.0), float3(1.0, 0.93, 0.82), saturate(0.5 + team * 0.5));
    float keyFill = kPresenceFill * saturate(dot(silhouette, key)) * min(modernParams.z, 1.0);
    float rim = kPresenceRim * saturate(side * rimStrength);
    return (keyFill + pigment * rim) * (visibility * ink * saturate(depthWetParams.w));
}

// Shared torso falloff keeps the active-turn highlight and aura from stepping
// across a neighboring actor as the party shifts formation.
float torsoWeight(float2 offset, float radius)
{
    float2 d = float2(offset.x, (offset.y + 14.0) * 0.72) / radius;
    return 1.0 - smoothstep(0.56, 1.0, dot(d, d));
}

// Two slow currents rise from the same foot. Their combined range is
// bounded even when the crests coincide on a single animated sprite.
float2 auraFlow(float2 offset, float time)
{
    float2 phase = time * float2(1.43, 2.17) + offset.y * float2(0.14, 0.23) +
                   offset.x * float2(0.08, -0.17);
    return 0.65 * sin(phase) + 0.35 * sin(phase.yx + float2(1.2, 0.6));
}

float3 evalCharacterAuraAndBeam(float2 pos, float4 anchorPos, float4 anchorCol, bool actor,
                                float inkGate, float maxBase, float animTime, float2 flow,
                                bool muted, bool edge)
{
    if (anchorPos.x < -500.0 || anchorPos.w <= 0.001)
        return float3(0.0, 0.0, 0.0);
    float dx = pos.x - anchorPos.x;
    float dy = pos.y - anchorPos.y;
    float kind = anchorPos.z;
    float3 col = anchorCol.rgb;
    float str = clamp(anchorPos.w, 0.0, 1.45);
    float3 add = float3(0.0, 0.0, 0.0);

    if (!muted && anchorCol.w > 0.01 && abs(dx) < 28.0 && dy < 12.0 && dy > -50.0)
    {
        float plume = dx + flow.x * smoothstep(0.0, 30.0, -dy) * 2.4;
        float colX = exp(-(plume * plume) / (128.0 + 14.0 * flow.y));
        float envY = (1.0 - smoothstep(-2.0, 10.0, dy)) * smoothstep(-46.0, -22.0, dy);
        float3 beamCol = col;
        float wave = yoshikawaArchetypeBeamWave(float2(plume, dy), plume, dy, kind,
                                                 animTime + 0.12 * flow.y, col, beamCol);
        float beam = colX * envY * wave * anchorCol.w * str;
        if (actor)
        {
            add += beamCol * min(beam * (edge ? kBeamEdge : kBeamFill), kBeamEdge) * inkGate;
        }
        else
        {
            add += beamCol * kBeamGround * saturate(beam) * inkGate;
        }
    }

    if (actor && inkGate > 0.001)
    {
        float torso = torsoWeight(float2(dx, dy), 24.0) * inkGate;
        float breathe = 0.82 + 0.18 * flow.y;
        if (edge)
            add += col * kBeamGround * saturate(breathe * str) * torso;
        if (!muted && maxBase > 0.40)
        {
            float2 d = float2(dx * 0.06, (dy + 14.0) * 0.045);
            float body = exp(-dot(d, d)) * smoothstep(0.40, 0.56, maxBase);
            add += lerp(col, 1.0, 0.25) * (kBeamFill * breathe * body * str * torso);
        }
    }
    return add;
}

// Dark painted decks have little diffuse return. A spell's direct light and
// the incident cascade field share the same albedo and highlight budget.
float3 spellSurfaceReturn(float2 p, float3 paint, float3 incident, float level)
{
    static const float kReachScale = 2.10;
    static const float kDirectGain = 0.17;
    static const float kBounceGain = 0.085;
    static const float kMinPaint = 0.15;
    static const float kMaxEnergy = 1.7;
    static const float kHeadroom = 0.92;
    float distance = length(p - directLightPos.xy);
    float falloff = 1.0 - smoothstep(0.0, kReachScale * directLightPos.z, distance);
    float energy = min(directLightColor.w, kMaxEnergy) * falloff;
    float3 light = directLightColor.rgb * (energy * kDirectGain) +
                   saturate(incident) * kBounceGain;
    float3 reflectance = lerp(kMinPaint, 1.0, sqrt(saturate(paint)));
    return light * reflectance * max(0.0, kHeadroom - paint) * level;
}

float3 evalModernBattleArenaFx(float2 p, float3 litLin, float4 material, bool ground, bool actor,
                               bool doGi, bool muted, float bmLvl, float bmInk, float lumaGate,
                               float impactCrest, float toweringWeight, bool isBossBattle,
                               bool edge, float3 radianceHere, float surfaceZ)
{
    if (battleFocusPos.x > -500.0)
    {
        float2 af = p - battleFocusPos.xy;
        if (ground)
        {
            float ed = length(float2(af.x / 22.0, af.y / 10.5));
            float2 flow = muted ? 0.0 : auraFlow(af, eyeCandyTime.x);
            float pool = exp(-ed * ed * (2.1 + 0.24 * flow.x)) * (0.92 + 0.08 * flow.y);
            litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                      float3(1.0, 0.90, 0.68) * kFocusGain * saturate(pool * bmLvl) * lumaGate;
        }
        else if (actor && edge)
        {
            float footGap = abs(af.y + actorHeight(material.a));
            float focus = torsoWeight(af, 22.0) * (1.0 - smoothstep(6.0, 12.0, footGap));
            litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                      float3(1.0, 0.92, 0.72) * kFocusGain * saturate(bmLvl) * bmInk * focus;
        }
    }
    if (ground && !muted && battleFocusPos.z > -500.0)
    {
        float2 tf = p - battleFocusPos.zw;
        float ed = length(float2(tf.x / 20.0, tf.y / 9.5));
        float2 flow = auraFlow(tf, eyeCandyTime.x);
        ed += 0.045 * flow.x;
        float breath = 0.80 + 0.20 * flow.y;
        float ring = (1.0 - smoothstep(0.04, 0.18, abs(ed - 1.0))) * breath;
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                  float3(1.0, 0.84, 0.56) * kArenaRim * saturate(ring * bmLvl) * lumaGate;
    }
    // A lantern, crystal or authored brightmap can emit without being a spell.
    bool emitter = max3(material.rgb) > 0.04;
    bool casting = directLightPos.w > 0.5 && !muted;
    bool transient = int(material.a * 255.0 + 0.5) == 253;
    // The mine crystals and the retail full-screen darkening pass also use
    // translucent polygons. Protect the hot core and the black backdrop by value.
    if (casting && !actor && directLightPos.w > 1.0)
    {
        static const float kBlackInk = 0.001;
        static const float kLitWood = 0.022;
        static const float kCoreStart = 0.60;
        static const float kCoreWhite = 0.97;
        float value = max3(litLin);
        float receiver = smoothstep(kBlackInk, kLitWood, value) *
                         (1.0 - smoothstep(kCoreStart, kCoreWhite, value));
        litLin += spellSurfaceReturn(p, litLin, radianceHere, bmLvl * receiver);
    }
    if (!muted && emitter && (!transient || casting))
    {
        float pulse = 0.76 + 0.24 * auraFlow(material.rg * 9.0, eyeCandyTime.x).x;
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                  (material.rgb * 0.6 + float3(0.4, 0.4, 0.4)) *
                  kArenaRim * saturate(pulse * bmLvl);
    }
    if (actor && edge && doGi && !muted && bmInk > 0.001)
    {
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                  min(radianceHere * 0.24 * bmLvl, float3(0.048, 0.048, 0.048)) * bmInk;
    }
    if (actor && edge && isBossBattle && toweringWeight > 0.15 && !muted && bmInk > 0.001)
    {
        float breathe = 0.82 + 0.18 * auraFlow(float2(0, actorHeight(material.a)), eyeCandyTime.x).y;
        float3 bossRim = lerp(float3(0.76, 0.54, 1.00), float3(1.00, 0.80, 0.44),
                              clamp(toweringWeight, 0.0, 1.0));
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) * bossRim *
                  kArenaRim * saturate(bmLvl * toweringWeight) * breathe * bmInk;
    }
    if (impactCrest > 0.001)
    {
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) *
                  battleImpactColor.rgb * min(impactCrest * kCrestGain, kCrestLimit) * bmInk;
    }
    if (depthWetParams.y > 0.5 && ground && !emitter && lumaGate > 0.0)
    {
        // View Z is in camera units. Keep the action plane and the black matte free of haze.
        float2 anchor = battleFocusPos.z > -500.0 ? battleFocusPos.zw : battleFocusPos.xy;
        float focus = anchor.x > -500.0 ? sampleViewDepth(anchor + float2(0.0, 3.0)) : 0.0;
        if (focus <= 0.0)
            focus = sampleViewDepth(maskRect.zw * float2(0.50, 0.54));
        if (focus > 0.0)
        {
            float haze = smoothstep(1.08, 1.40, surfaceZ / focus);
            litLin += float3(0.45, 0.60, 0.85) * (haze * 0.016 * min(bmLvl, 1.0) * lumaGate);
        }
    }
    return litLin;
}

// The prism samples only the luminous ribbon. Restrict its filtering footprint
// to the selected mask texel so a nearby eye or dark outline cannot bleed in.
bool spellPrismTap(float2 pos, float2 maskToSrc, float2 invSceneSize, out float2 uv)
{
    float4 tap = surface(pos);
    uv = 0.0;
    if (int(tap.a * 255.0 + 0.5) != 253 || max3(tap.rgb) <= 0.04)
        return false;
    float2 inset = 0.5 / max(maskToSrc, 1.0);
    pos = floor(pos) + clamp(frac(pos), inset, 1.0 - inset);

    uv = clamp(srcRect.xy + pos * maskToSrc, srcRect.xy + 0.5,
               srcRect.xy + srcRect.zw - 0.5) * invSceneSize;
    return true;
}

float3 shadeSpellPrism(float3 baseSrgb, float3 litLin, float3 refracted, bool hdrActive)
{
    static const float kRefractionMix = 0.32;
    static const float kRefractionLimit = 0.115;
    if (hasDioramaDetails())
    {
        // Only the painted color bends. Keep accumulated light, including HDR
        // energy above reference white, and leave the darkest inks intact.
        float3 base = sceneLinear(baseSrgb);
        float3 change = (sceneLinear(refracted) - base) * kRefractionMix;
        float3 limit = min(kRefractionLimit, base * kRefractionMix);
        return max(0.0, litLin + clamp(change, -limit, limit));
    }
    float3 sampleLin = hdrActive ? pow(max(refracted, 0.0), 2.2) : srgbToLinear(refracted);
    return lerp(litLin, sampleLin, kRefractionMix);
}

float3 evalElementalSpellPrism(float2 p, float3 baseSrgb, float3 litLin, float4 material,
                               int retailElem, float t, float2 maskToSrc, float2 invSceneSize,
                               bool hdrActive)
{
    static const float kMinDispSq = 0.01;
    static const float kFrostPrismOffsetX = 0.85;
    static const float kCoronaBase = 0.75;
    static const float kCoronaAmp = 0.25;
    static const float kCoronaGain = 0.125;
    static const float kHolyCoronaGain = 0.165;
    static const float kHighlightCap = 0.95;

    static const float kHeatScale = 2.45;
    static const float kWarmBias = 1.35;
    static const float kTransientMask = 253.0;
    if (int(material.a * 255.0 + 0.5) != int(kTransientMask))
        return litLin;
    // Unaspected breaths still carry the flame pigment of the retail ribbon.
    bool warm = material.r > kWarmBias * material.b;
    int element = retailElem == 0 && warm ? kSpellElemFire : retailElem;
    float2 disp = kHeatScale * yoshikawaSpellPrismOffset(element, p, t);
    float2 uv;
    if (dot(disp, disp) > kMinDispSq && spellPrismTap(p + disp, maskToSrc, invSceneSize, uv))
        litLin = shadeSpellPrism(baseSrgb, litLin, scene.SampleLevel(uv, 0.0).rgb, hdrActive);
    if (element == kSpellElemFrost)
    {
        float2 off = float2(kFrostPrismOffsetX, 0.0);
        float2 uvB;
        if (spellPrismTap(p + off, maskToSrc, invSceneSize, uv) &&
            spellPrismTap(p - off, maskToSrc, invSceneSize, uvB))
        {
            float3 prism = float3(scene.SampleLevel(uv, 0.0).r, baseSrgb.g,
                                  scene.SampleLevel(uvB, 0.0).b);
            litLin = shadeSpellPrism(baseSrgb, litLin, prism, hdrActive);
        }
    }
    float2 flow = auraFlow(material.rg * 8.0, t);
    float corona = kCoronaBase + kCoronaAmp * flow.x;
    float gain = (retailElem == kSpellElemHoly) ? kHolyCoronaGain : kCoronaGain;
    return litLin + (1.0 - min(litLin, float3(kHighlightCap, kHighlightCap, kHighlightCap))) *
                        material.rgb * (gain * corona);
}

float3 evalCombatantAuras(float2 p, float3 litLin, YoshikawaSurfaceInfo surf, bool muted,
                         float lumaGate, float floorZ, int count, int match, bool edge, bool sacred)
{
    // Keep beams off black oval shadows, raised props, and authored emitters.
    if (!surf.applicable || (!surf.isSprite && (!surf.isGround || surf.isLuminousSpell)))
        return litLin;
    float3 add = 0.0;
    float time = muted ? 0.0 : eyeCandyTime.x;
    for (int a = 0; a < count; ++a)
    {
        if (surf.isSprite && match != a)
            continue;
        float4 ap = combatants[a].anchorPos;
        if (ap.x < -500.0 || ap.w <= 0.001)
            continue;
        float dx = p.x - ap.x;
        float dy = p.y - ap.y;
        if (abs(dx) >= 28.0 || dy <= -50.0 || dy >= 20.0)
            continue;
        float ink = surf.isSprite ? surf.inkGate : lumaGate;
        float footZ = combatants[a].footXY_viewZ_teamSign.z;
        if (floorZ > 0.0 && footZ > 0.0)
        {
            // A foreground wall in front of this foot blocks its projected ribbon.
            ink *= smoothstep(0.94, 0.985, floorZ / footZ);
            if (ink <= 0.001)
                continue;
        }
        float4 ac = combatants[a].anchorCol;
        float phase = muted ? 0.0 : time + float(a) * 1.73;
        float2 flow = muted ? 0.0 : auraFlow(float2(dx, dy), phase);
        add += evalCharacterAuraAndBeam(p, ap, ac, surf.isSprite, ink, surf.maxBase, phase,
                                        flow, muted, edge);
        if (!sacred)
        {
            if (surf.isGround && !muted)
            {
                static const float2 kFootprint = float2(14.0, 6.0);
                static const float kInnerEdge = 0.04;
                static const float kOuterEdge = 0.23;
                float distance = abs(length(float2(dx, dy) / kFootprint) - 1.0 + 0.05 * flow.x);
                float outline = 1.0 - smoothstep(kInnerEdge, kOuterEdge, distance);
                add += ac.rgb * (kAuraHalo * outline * ap.w * ink * (0.84 + 0.16 * flow.y));
            }
            continue;
        }
        if (surf.isGround && dy > -12.0 && dy < 16.0)
        {
            float halo = yoshikawaSacredCrestHalo(dx * (1.0 + 0.034 * flow.x),
                                                  dy * (1.0 - 0.043 * flow.y), phase);
            add += ac.rgb * kAuraHalo * saturate(halo * ap.w) * ink;
        }
        if (!muted && dy < 10.0 && dy > -46.0)
        {
            float envY = (1.0 - smoothstep(-2.0, 8.0, dy)) * smoothstep(-44.0, -24.0, dy);
            float2 offset = dx + float2(6.5, -6.5) + flow * smoothstep(0.0, 24.0, -dy) * 1.8;
            float2 beams = exp(-offset * offset / 14.0);
            float rays = (beams.x + beams.y) * envY * (0.76 + 0.24 * flow.y);
            add += ac.rgb * kAuraRays * saturate(rays * ap.w) * ink;
        }
    }
    // Overlapping beams share one allowance. The composite still applies
    // the stricter per-channel pigment limit after all other lighting.
    add = min(add, surf.isSprite ? 0.025 : 0.18);
    return litLin + (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) * add * saturate(depthWetParams.w);
}
