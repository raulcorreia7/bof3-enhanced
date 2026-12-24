// Battle presentation FX, impact refraction, character aura beams, elemental prism, and crests.
// Requires LightUbo/LightCompositeModUbo, scene/mask/texDepth, color_space.glsl,
// light_surface.glsl, depth_normals.glsl, yoshikawa_stylize.glsl, and radiance_gi.glsl.

float evalBattleImpactRefraction(vec2 p, vec2 maskToSrc, vec2 invSceneSize, inout vec3 baseSrgb)
{
    if (abs(battleImpactPos.w) <= 0.001)
        return 0.0;
    vec2 dv = p - battleImpactPos.xy;
    float dist = length(dv);
    float prog = abs(battleImpactPos.w);
    float rad = max(battleImpactPos.z, 12.0);
    float wave = battleImpactPos.w < 0.0
                     ? exp(-pow((dist - prog * rad) / 5.5, 2.0)) * (1.0 - prog)
                     : exp(-(dist * dist) / max(rad * rad * 0.45, 16.0)) * (1.0 - prog) *
                           sin(dist * 0.45 - prog * 9.0);
    vec2 dir = dist > 0.5 ? (dv / dist) : vec2(0.0);
    vec2 disp1x = dir * clamp(wave * 0.72 * min(modernParams.z, 1.0), -0.85, 0.85);
    if (dot(disp1x, disp1x) > 0.01 && surface(p + disp1x).a >= 0.1)
    {
        vec2 dispUv = clamp(srcRect.xy + (p + disp1x) * maskToSrc, srcRect.xy + vec2(0.5),
                            srcRect.xy + srcRect.zw - vec2(0.5)) *
                      invSceneSize;
        baseSrgb = textureLod(scene, dispUv, 0.0).rgb;
    }
    return max(wave, 0.0) * battleImpactColor.w * min(modernParams.z, 1.25);
}

vec3 evalCharacterAuraAndBeam(vec2 pos, vec4 anchorPos, vec4 anchorCol, bool actor,
                              float inkGate, float maxBase, float animTime, bool muted)
{
    if (anchorPos.x < -500.0 || anchorPos.w <= 0.001)
        return vec3(0.0);
    float dx = pos.x - anchorPos.x;
    float dy = pos.y - anchorPos.y;
    float kind = anchorPos.z;
    vec3 col = anchorCol.rgb;
    float str = clamp(anchorPos.w, 0.0, 1.45);
    vec3 add = vec3(0.0);

    if (!muted && anchorCol.w > 0.01 && abs(dx) < 28.0 && dy < 12.0 && dy > -50.0)
    {
        float colX = exp(-(dx * dx) / 128.0);
        float envY = smoothstep(10.0, -2.0, dy) * (1.0 - smoothstep(-22.0, -46.0, dy));
        vec3 beamCol = col;
        float wave = yoshikawaArchetypeBeamWave(pos, dx, dy, kind, animTime, col, beamCol);
        float beam = colX * envY * wave * anchorCol.w * str;
        if (actor)
        {
            bool nearEdge = surface(pos + vec2(-1.5, 0.0)).a > 0.9 ||
                            surface(pos + vec2(1.5, 0.0)).a > 0.9 ||
                            surface(pos + vec2(0.0, -1.5)).a > 0.9;
            add += beamCol * min(beam * (nearEdge ? 0.052 : 0.020), 0.052) * inkGate;
        }
        else
        {
            add += beamCol * min(beam * 0.036, 0.038);
        }
    }

    if (actor && inkGate > 0.001 && length(vec2(dx, (dy + 14.0) * 0.72)) < 24.0)
    {
        bool edge = surface(pos + vec2(-1.5, 0.0)).a > 0.9 ||
                    surface(pos + vec2(1.5, 0.0)).a > 0.9 ||
                    surface(pos + vec2(0.0, -1.5)).a > 0.9 ||
                    surface(pos + vec2(0.0, 1.5)).a > 0.9;
        float breathe = 0.82 + 0.18 * sin(animTime * 1.35 + dy * 0.04);
        if (edge)
            add += col * min(0.036 * breathe * str, 0.038) * inkGate;
        if (!muted && maxBase > 0.40)
        {
            // Soft position-reactive body glow instead of high-frequency diagonal shimmer.
            float bodyFalloff = exp(-dot(vec2(dx * 0.06, (dy + 14.0) * 0.045),
                                         vec2(dx * 0.06, (dy + 14.0) * 0.045)));
            add += mix(col, vec3(1.0), 0.25) * (0.020 * breathe * bodyFalloff * str) * inkGate;
        }
    }
    return add;
}

vec3 evalModernBattleArenaFx(vec2 p, vec3 litLin, vec4 material, bool ground, bool actor,
                             bool doGi, bool muted, float bmLvl, float bmInk, float lumaGate,
                             float impactCrest, float toweringWeight, bool isBossBattle,
                             vec2 radMax, vec2 invRadSize)
{
    if (battleFocusPos.x > -500.0)
    {
        vec2 af = p - battleFocusPos.xy;
        if (ground)
        {
            float ed = length(vec2(af.x / 22.0, af.y / 10.5));
            float pool = exp(-ed * ed * 2.1);
            litLin += (1.0 - min(litLin, vec3(0.95))) *
                      vec3(1.0, 0.90, 0.68) * min(pool * 0.030 * bmLvl, 0.036) * lumaGate;
        }
        else if (actor && length(vec2(af.x, (af.y + 14.0) * 0.72)) < 22.0)
        {
            bool edge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                        surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                        surface(p + vec2(0.0, -1.5)).a > 0.9;
            if (edge)
                litLin += (1.0 - min(litLin, vec3(0.95))) *
                          vec3(1.0, 0.92, 0.72) * min(0.030 * bmLvl, 0.034) * bmInk;
        }
    }
    if (ground && !muted && battleFocusPos.z > -500.0)
    {
        vec2 tf = p - battleFocusPos.zw;
        float ed = length(vec2(tf.x / 20.0, tf.y / 9.5));
        float breath = 0.80 + 0.20 * sin(eyeCandyTime.x * 2.6);
        float ring = (1.0 - smoothstep(0.04, 0.18, abs(ed - 1.0))) * breath;
        litLin += (1.0 - min(litLin, vec3(0.95))) *
                  vec3(1.0, 0.84, 0.56) * min(ring * 0.024 * bmLvl, 0.026) * lumaGate;
    }
    bool emSpell = any(greaterThan(material.rgb, vec3(0.04)));
    if (directLightPos.w > 0.5 && !actor && !emSpell)
        litLin *= 1.0 - 0.07 * min(bmLvl, 1.0);
    if (!muted && emSpell)
    {
        float gl = 0.5 + 0.5 * sin(eyeCandyTime.x * 3.1 + p.x * 0.57 + p.y * 0.43);
        litLin += (1.0 - min(litLin, vec3(0.95))) *
                  (material.rgb * 0.5 + vec3(0.5)) *
                  (pow(clamp(gl, 0.0, 1.0), 12.0) * 0.055 * bmLvl);
    }
    if (actor && doGi && !muted && bmInk > 0.001)
    {
        bool edge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(0.0, -1.5)).a > 0.9;
        if (edge)
        {
            vec3 sRad = lightAtSingle(p, radMax, invRadSize);
            litLin += (1.0 - min(litLin, vec3(0.95))) *
                      min(sRad * 0.24 * bmLvl, vec3(0.048)) * bmInk;
        }
    }
    if (actor && isBossBattle && toweringWeight > 0.15 && !muted && bmInk > 0.001)
    {
        bool edge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(0.0, -1.5)).a > 0.9;
        if (edge)
        {
            float breathe = 0.82 + 0.18 * sin(eyeCandyTime.x * 1.9 + p.y * 0.08);
            vec3 bossRim = mix(vec3(0.76, 0.54, 1.00), vec3(1.00, 0.80, 0.44),
                               clamp(toweringWeight, 0.0, 1.0));
            litLin += (1.0 - min(litLin, vec3(0.95))) * bossRim *
                      min(0.030 * bmLvl * toweringWeight, 0.032) * breathe * bmInk;
        }
    }
    if (impactCrest > 0.001)
    {
        litLin += (1.0 - min(litLin, vec3(0.95))) *
                  battleImpactColor.rgb * min(impactCrest * 0.042, 0.045) * bmInk;
    }
    if (depthWetParams.y > 0.5 && !actor)
    {
        float dC = sampleViewDepth(p);
        if (dC > 0.65)
            litLin += vec3(0.45, 0.60, 0.85) * (smoothstep(0.65, 0.98, dC) * 0.022 * min(bmLvl, 1.0));
    }
    return litLin;
}

vec3 evalElementalSpellPrism(vec2 p, vec3 baseSrgb, vec3 litLin, vec4 material, int retailElem,
                             float t, vec2 maskToSrc, vec2 invSceneSize, bool hdrActive)
{
    const float kMinDispSq = 0.01;
    const float kMinSurfaceAlpha = 0.10;
    const float kRefractionMix = 0.35;
    const float kFrostPrismOffsetX = 0.85;
    const float kFrostPrismMix = 0.32;
    const float kCoronaBase = 0.75;
    const float kCoronaAmp = 0.25;
    const float kCoronaSpeed = 2.9;
    const float kCoronaSpatialFreq = 0.35;
    const float kCoronaGain = 0.038;
    const float kHolyCoronaGain = 0.048;
    const float kHighlightCap = 0.95;

    vec2 disp = yoshikawaSpellPrismOffset(retailElem, p, t);
    if (dot(disp, disp) > kMinDispSq && surface(p + disp).a >= kMinSurfaceAlpha)
    {
        vec2 duv = clamp(srcRect.xy + (p + disp) * maskToSrc, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
        vec3 dCol = textureLod(scene, duv, 0.0).rgb;
        vec3 dLin = hdrActive ? pow(max(dCol, vec3(0.0)), vec3(2.2)) : srgbToLinear(dCol);
        return mix(litLin, dLin, kRefractionMix);
    }
    if (retailElem == kSpellElemFrost)
    {
        vec2 off = vec2(kFrostPrismOffsetX, 0.0);
        if (surface(p + off).a >= kMinSurfaceAlpha && surface(p - off).a >= kMinSurfaceAlpha)
        {
            vec2 uvR = clamp(srcRect.xy + (p + off) * maskToSrc, srcRect.xy + vec2(0.5),
                             srcRect.xy + srcRect.zw - vec2(0.5)) *
                       invSceneSize;
            vec2 uvB = clamp(srcRect.xy + (p - off) * maskToSrc, srcRect.xy + vec2(0.5),
                             srcRect.xy + srcRect.zw - vec2(0.5)) *
                       invSceneSize;
            vec3 prism = vec3(textureLod(scene, uvR, 0.0).r, baseSrgb.g,
                              textureLod(scene, uvB, 0.0).b);
            vec3 pLin = hdrActive ? pow(max(prism, vec3(0.0)), vec3(2.2)) : srgbToLinear(prism);
            return mix(litLin, pLin, kFrostPrismMix);
        }
        return litLin;
    }
    float corona = kCoronaBase + kCoronaAmp * sin(t * kCoronaSpeed + (p.x - p.y) * kCoronaSpatialFreq);
    float gain = (retailElem == kSpellElemHoly) ? kHolyCoronaGain : kCoronaGain;
    return litLin + (1.0 - min(litLin, vec3(kHighlightCap))) * material.rgb * (gain * corona);
}

vec3 evalSacredCrestAndTwinBeams(vec2 p, vec3 litLin, bool ground, bool actor, bool muted,
                                 float inkGate, float lumaGate)
{
    for (int a = 0; a < 2; ++a)
    {
        vec4 ap = (a == 0) ? auraAnchor0Pos : auraAnchor1Pos;
        vec4 ac = (a == 0) ? auraAnchor0Col : auraAnchor1Col;
        if (ap.x < -500.0 || ap.w <= 0.001)
            continue;
        float dx = p.x - ap.x;
        float dy = p.y - ap.y;
        if (ground)
        {
            float halo = yoshikawaSacredCrestHalo(dx, dy, eyeCandyTime.x);
            litLin += (1.0 - min(litLin, vec3(0.95))) * ac.rgb * min(halo * 0.040, 0.042) *
                      lumaGate;
        }
        if (!muted && dy < 10.0 && dy > -46.0)
        {
            float envY = smoothstep(8.0, -2.0, dy) * (1.0 - smoothstep(-24.0, -44.0, dy));
            float rayL = exp(-pow(dx + 6.5, 2.0) / 14.0);
            float rayR = exp(-pow(dx - 6.5, 2.0) / 14.0);
            float rays = (rayL + rayR) * envY * (0.76 + 0.24 * sin(eyeCandyTime.x * 2.5 - dy * 0.14));
            float inkG = actor ? inkGate : 1.0;
            litLin += (1.0 - min(litLin, vec3(0.95))) * ac.rgb * min(rays * 0.036, 0.044) * inkG;
        }
    }
    return litLin;
}
