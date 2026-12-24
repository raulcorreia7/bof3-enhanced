// Reusable Yoshikawa watercolor/gouache stylization and particle SDF helpers.
// Requires color_space.glsl and light_coverage.glsl to be included beforehand.
// Declares no uniforms so any fragment shader can include it directly.

float yoshikawaInkGate(float luma)
{
    // Preserve warm sepia/sumi hand-inked linework and character eyes (luma < 0.18).
    return smoothstep(0.10, 0.24, luma);
}

struct YoshikawaSurfaceInfo
{
    bool applicable;
    bool isSprite;
    bool isRaised;
    bool isGround;
    bool isLuminousSpell;
    bool isSpriteAccent;
    float luma;
    float maxBase;
    float chroma;
    float inkGate;
    float spriteHeight;
    float footWeight;
    float crownWeight;
    float toweringWeight;
};

struct YoshikawaRoleContext
{
    float styleLvl;
    float enemyWeight;
    float partyWeight;
    float bossWeight;
    bool isFieldSprite;
    bool isBossBattle;
};

YoshikawaSurfaceInfo classifyYoshikawaSurface(vec4 material, vec3 baseSrgb, bool isWater)
{
    YoshikawaSurfaceInfo s;
    s.luma = luma709(baseSrgb);
    s.maxBase = max3(baseSrgb);
    float minBase = min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    s.chroma = s.maxBase - minBase;
    s.isSprite = material.a >= 0.1 && material.a < 0.9;
    s.isRaised = material.a >= 0.9 && material.a <= 0.98;
    s.isGround = material.a > 0.98;
    s.isLuminousSpell = any(greaterThan(material.rgb, vec3(0.04)));
    s.inkGate = yoshikawaInkGate(s.luma);
    s.spriteHeight = s.isSprite ? clamp(actorHeight(material.a), 0.0, 60.0) : 0.0;
    s.footWeight = s.isSprite ? (1.0 - smoothstep(0.0, 8.0, s.spriteHeight)) : 0.0;
    s.crownWeight = s.isSprite ? smoothstep(15.0, 30.0, s.spriteHeight) : 0.0;
    s.toweringWeight = s.isSprite ? smoothstep(28.0, 48.0, s.spriteHeight) : 0.0;
    // Exclude UI/empty (<0.1), pure-black retail oval shadows (<0.035), and flat white flashes.
    bool flatFlash = s.chroma < 0.05 && s.maxBase > 0.92;
    s.applicable = material.a >= 0.1 && s.luma >= 0.035 && !flatFlash;
    s.isSpriteAccent =
        s.isSprite && !isWater && s.inkGate > 0.5 && s.maxBase > 0.44 && s.chroma > 0.14;
    return s;
}

YoshikawaRoleContext resolveYoshikawaRoleContext(vec2 pos, vec4 styleCtrl, bool isBattle,
                                                 float toweringWeight)
{
    YoshikawaRoleContext r;
    r.styleLvl = styleCtrl.x;
    if (!isBattle)
    {
        r.isFieldSprite = true;
        r.isBossBattle = false;
        r.enemyWeight = 0.0;
        r.partyWeight = 0.0;
        r.bossWeight = 0.0;
        return r;
    }
    r.isFieldSprite = false;
    if (styleCtrl.w > -5000.0)
    {
        float axisProj = dot(pos, vec2(cos(styleCtrl.z), sin(styleCtrl.z)));
        r.enemyWeight = smoothstep(-7.0, 7.0, axisProj - styleCtrl.w);
    }
    else
    {
        r.enemyWeight = (styleCtrl.y >= 1.75) ? 0.65 : 0.35;
    }
    r.partyWeight = 1.0 - r.enemyWeight;
    r.isBossBattle = styleCtrl.y >= 1.75;
    r.bossWeight = r.isBossBattle ? (r.enemyWeight * (0.52 + 0.48 * toweringWeight)) : 0.0;
    return r;
}

vec3 yoshikawaKeyShadowTint(float celT)
{
    // Cool cerulean watercolor shadow wash vs. warm sunlit parchment-ivory key.
    return mix(vec3(0.85, 0.89, 0.96), vec3(1.14, 1.11, 1.04), celT);
}

vec3 yoshikawaGouachePigmentBoost(vec3 linCol, float baseMax, float inkGate, float litFactor,
                                  float strength)
{
    float midBand = inkGate * (1.0 - smoothstep(0.66, 0.90, baseMax));
    float lum = luma709(linCol);
    return max(mix(vec3(lum), linCol, 1.0 + strength * midBand * litFactor), vec3(0.0));
}

vec3 yoshikawaEvalEntitySpriteStyle(vec3 litLin, YoshikawaSurfaceInfo s,
                                    YoshikawaRoleContext role, vec3 macroN, vec2 sunDir,
                                    bool isSilhouetteEdge, float animTime, vec2 pos, bool muted)
{
    if (!s.applicable || !s.isSprite || s.inkGate <= 0.001 || role.styleLvl <= 0.001)
        return litLin;
    vec3 lDir = safeNormalize(vec3(sunDir, 0.78), vec3(0.0, 0.0, 1.0));
    float wrap = 0.5 * dot(macroN, lDir) + 0.5;
    float keyT = smoothstep(0.28, 0.76, wrap);
    // Role-differentiated key and watercolor shadow wash.
    vec3 heroShadow = vec3(0.91, 0.95, 1.02);
    vec3 heroKey = vec3(1.06, 1.03, 0.97);
    vec3 enemyShadow = vec3(0.88, 0.90, 0.98);
    vec3 enemyKey = vec3(1.06, 1.01, 0.94);
    vec3 bossShadow = vec3(0.85, 0.86, 0.96);
    vec3 bossKey = vec3(1.09, 1.03, 0.94);
    vec3 shadowWash = mix(heroShadow, enemyShadow, role.enemyWeight);
    vec3 keyWash = mix(heroKey, enemyKey, role.enemyWeight);
    shadowWash = mix(shadowWash, bossShadow, role.bossWeight);
    keyWash = mix(keyWash, bossKey, role.bossWeight);
    vec3 keyTint = mix(shadowWash, keyWash, keyT);
    // Anatomical foot-to-crown bounce and sky-parchment lift.
    vec3 footBounce = vec3(1.08, 0.94, 0.78) * (0.45 * max(macroN.y, 0.0) + 0.55 * s.footWeight) *
                      0.066;
    vec3 crownLift = mix(vec3(0.85, 0.94, 1.08), vec3(1.05, 1.02, 0.95), keyT) *
                     (0.45 * max(-macroN.y, 0.0) + 0.55 * s.crownWeight) * 0.056;
    vec3 gain = mix(vec3(1.0), keyTint + crownLift + footBounce,
                    clamp(0.42 * role.styleLvl * s.inkGate, 0.0, 0.80));
    float pigmentBoost = 0.056 * min(role.styleLvl, 1.25) * (1.0 + 0.14 * role.bossWeight);
    vec3 styled = yoshikawaGouachePigmentBoost(litLin * gain, s.maxBase, s.inkGate, keyT,
                                               pigmentBoost);
    if (!muted)
    {
        if (s.isSpriteAccent)
        {
            float wave = 0.5 + 0.5 * sin(animTime * 2.1 + pos.x * 0.19 - pos.y * 0.15);
            float glint = pow(clamp(wave, 0.0, 1.0), 8.0) * min(0.028 * role.styleLvl, 0.036);
            styled += (1.0 - min(styled, vec3(0.95))) * (styled * 0.6 + vec3(0.4)) * glint;
        }
        if (role.bossWeight > 0.08)
        {
            if (isSilhouetteEdge && (s.crownWeight > 0.12 || s.toweringWeight > 0.05))
            {
                float breathe = 0.82 + 0.18 * sin(animTime * 1.9 + pos.y * 0.08);
                vec3 rimHue = mix(vec3(0.78, 0.56, 1.00), vec3(1.00, 0.80, 0.46),
                                  clamp(s.crownWeight, 0.0, 1.0));
                float rimGain = min(0.034 * role.bossWeight * min(role.styleLvl, 1.25), 0.038) *
                                breathe * s.inkGate;
                styled += (1.0 - min(styled, vec3(0.95))) * rimHue * rimGain;
            }
            if (s.toweringWeight > 0.15 && s.chroma > 0.12 && s.maxBase > 0.36)
            {
                float scaleWave = 0.5 + 0.5 * sin(animTime * 1.65 + pos.x * 0.14 + pos.y * 0.21);
                float sheen = pow(clamp(scaleWave, 0.0, 1.0), 6.0) *
                              min(0.024 * role.bossWeight * min(role.styleLvl, 1.25), 0.028) *
                              s.toweringWeight * s.inkGate;
                styled += (1.0 - min(styled, vec3(0.95))) *
                          mix(vec3(0.78, 0.64, 1.00), vec3(1.00, 0.86, 0.54), s.crownWeight) *
                          sheen;
            }
        }
    }
    return styled;
}

vec3 yoshikawaEvalWorldSurfaceStyle(vec3 litLin, YoshikawaSurfaceInfo s, float styleLvl,
                                    bool isWater)
{
    if (!s.applicable || styleLvl <= 0.001)
        return litLin;
    if (!s.isRaised && !(s.isGround && !isWater))
        return litLin;
    float weight = s.isRaised ? 1.0 : 0.78;
    return yoshikawaGouachePigmentBoost(litLin, s.maxBase, smoothstep(0.05, 0.18, s.luma), weight,
                                        0.042 * min(styleLvl, 1.25));
}

vec3 yoshikawaEvalSpellLuminanceStyle(vec3 litLin, vec4 material, YoshikawaSurfaceInfo s,
                                      int retailElem, float styleLvl, float animTime, vec2 pos,
                                      bool muted)
{
    if (!s.applicable || !s.isLuminousSpell || s.isSprite || muted || styleLvl <= 0.001)
        return litLin;
    float effStyle = min(styleLvl, 1.25);
    vec3 hue = material.rgb / max(max3(material.rgb), 0.05);
    // 1. Saturated gouache elemental mid-sheath prevents chalky PS1 additive washout.
    float midSheath = smoothstep(0.18, 0.42, s.maxBase) * (1.0 - smoothstep(0.68, 0.90, s.maxBase));
    vec3 sheathTint = mix(vec3(1.0), vec3(0.86) + 0.28 * hue, 0.42 * min(styleLvl, 1.0) * midSheath);
    // 2. Warm painted ivory cel-core.
    float coreBand = smoothstep(0.62, 0.92, s.maxBase);
    vec3 coreColor = mix(hue, vec3(1.0, 0.97, 0.89), 0.52);
    // 3. Subtle element-aware brushwork harmonic.
    float freq = (retailElem == 3) ? 0.42 : ((retailElem == 1) ? 0.26 : 0.18);
    float speed = (retailElem == 3) ? 3.8 : ((retailElem == 4) ? 2.8 : 2.1);
    float brush = 0.88 + 0.12 * sin(animTime * speed + (pos.x - pos.y) * freq);
    float lift = min((0.018 + 0.014 * coreBand) * effStyle, 0.032) * brush;
    return max(litLin * sheathTint, vec3(0.0)) +
           (1.0 - min(litLin, vec3(0.94))) * mix(hue, coreColor, coreBand) * lift;
}

void yoshikawaBattleRevealPalette(bool isParty, bool isBoss, float styleLvl, inout vec3 fillDark,
                                  inout vec3 fillLight, inout vec3 rimColor, inout vec3 keyline)
{
    if (styleLvl <= 0.001)
        return;
    float t = clamp(styleLvl, 0.0, 1.0);
    if (isParty)
    {
        fillDark = mix(fillDark, vec3(0.11, 0.28, 0.54), t);
        fillLight = mix(fillLight, vec3(0.30, 0.68, 0.95), t);
        rimColor = mix(rimColor, vec3(0.52, 0.91, 1.00), t);
        keyline = mix(keyline, vec3(0.05, 0.10, 0.21), t);
    }
    else if (isBoss)
    {
        fillDark = mix(fillDark, vec3(0.40, 0.08, 0.16), t);
        fillLight = mix(fillLight, vec3(0.94, 0.34, 0.22), t);
        rimColor = mix(rimColor, vec3(1.00, 0.60, 0.24), t);
        keyline = mix(keyline, vec3(0.16, 0.04, 0.07), t);
    }
    else
    {
        fillDark = mix(fillDark, vec3(0.43, 0.10, 0.09), t);
        fillLight = mix(fillLight, vec3(0.92, 0.37, 0.18), t);
        rimColor = mix(rimColor, vec3(0.99, 0.56, 0.24), t);
        keyline = mix(keyline, vec3(0.18, 0.05, 0.05), t);
    }
}

const int kSpellElemFire = 1;
const int kSpellElemFrost = 2;
const int kSpellElemThunder = 3;
const int kSpellElemWind = 4;
const int kSpellElemEarth = 5;
const int kSpellElemHoly = 6;

vec2 yoshikawaSpellPrismOffset(int retailElem, vec2 p, float t)
{
    const float kFireFreqY = 0.55;
    const float kFireSpeed = 3.8;
    const float kFireAmpX = 1.15;
    const float kFireRiseY = -0.55;
    const float kThunderFreqY = 1.15;
    const float kThunderSpeed = 6.5;
    const float kThunderAmpX = 1.00;
    const float kWindFreqY = 0.35;
    const float kWindFreqX = 0.25;
    const float kWindSpeedY = 4.2;
    const float kWindSpeedX = 3.4;
    const float kWindAmp = 0.90;
    const float kEarthFreqX = 0.40;
    const float kEarthSpeed = 3.2;
    const float kEarthAmpY = 0.85;

    if (retailElem == kSpellElemFire)
        return vec2(sin(p.y * kFireFreqY - t * kFireSpeed) * kFireAmpX, kFireRiseY);
    if (retailElem == kSpellElemThunder)
        return vec2(sin(p.y * kThunderFreqY + t * kThunderSpeed) * kThunderAmpX, 0.0);
    if (retailElem == kSpellElemWind)
        return vec2(cos(p.y * kWindFreqY - t * kWindSpeedY),
                    sin(p.x * kWindFreqX - t * kWindSpeedX)) *
               kWindAmp;
    if (retailElem == kSpellElemEarth)
        return vec2(0.0, sin(p.x * kEarthFreqX + t * kEarthSpeed) * kEarthAmpY);
    return vec2(0.0);
}

vec3 yoshikawaChrysmInterference(float ndv, float baseMax)
{
    // Curated 3-stop mineral phase curve: amethyst -> cerulean -> dragon amber-gold.
    float phase = fract(1.15 * (1.0 - ndv) + baseMax * 0.45);
    return phase < 0.5
               ? mix(vec3(0.76, 0.54, 1.00), vec3(0.44, 0.86, 1.00), phase * 2.0)
               : mix(vec3(0.44, 0.86, 1.00), vec3(1.00, 0.84, 0.48), (phase - 0.5) * 2.0);
}

vec3 yoshikawaAnisoCelAndVelvet(vec3 pbrN, vec3 Lkey, vec3 V, vec3 F0, vec3 lightCol,
                                float pbrMetal, bool actor, float inkG)
{
    if (pbrMetal > 0.35)
    {
        vec3 Hk = safeNormalize(Lkey + V, vec3(0.0, 0.0, 1.0));
        vec3 T = safeNormalize(vec3(-pbrN.y, pbrN.x, 0.0), vec3(1.0, 0.0, 0.0));
        float sinTH = sqrt(max(1.0 - pow(dot(T, Hk), 2.0), 0.0));
        float aniso = pow(sinTH, 18.0);
        float celBand = floor(aniso * 3.0 + 0.35) / 3.0;
        return lightCol * F0 * (celBand * 0.42);
    }
    if (actor)
    {
        float velvet = pow(clamp(1.0 - max(dot(pbrN, V), 0.0), 0.0, 1.0), 3.0);
        vec3 velvetTint = mix(vec3(0.88, 0.95, 1.08), vec3(1.06, 0.95, 0.80),
                              clamp(0.5 * pbrN.y + 0.5, 0.0, 1.0));
        return lightCol * velvetTint * (velvet * 0.046 * inkG);
    }
    return vec3(0.0);
}

vec3 yoshikawaPbrDiffuseTint(float ndlWrap, float pbrStr, float pbrNormStr)
{
    return mix(vec3(1.0), mix(vec3(0.90, 0.93, 0.98), vec3(1.08, 1.06, 1.01), ndlWrap),
               clamp(pbrStr * 0.45, 0.0, 0.75) * clamp(pbrNormStr, 0.0, 1.2));
}

float yoshikawaArchetypeBeamWave(vec2 pos, float dx, float dy, float kind, float animTime,
                                 vec3 col, out vec3 outBeamCol)
{
    if (kind >= 2.8)
    {
        // Dragon / Kaiser / Weretiger: helical ascending plume.
        outBeamCol = mix(col, vec3(1.0, 0.96, 0.86), 0.26);
        return 0.75 + 0.25 * sin(dy * 0.22 - animTime * 2.8 + dx * 0.25);
    }
    if (kind >= 1.8)
    {
        // Ward / Shield / Barrier: faceted prism wave.
        outBeamCol = mix(col, vec3(0.94, 0.98, 1.0), 0.22);
        return 0.77 + 0.23 * cos(dx * 0.52 + dy * 0.34 - animTime * 2.3);
    }
    // Focus / Learn / Examine / Stat Buff: soft watercolor breath wash.
    outBeamCol = mix(col, vec3(1.0, 0.97, 0.90), 0.20);
    return 0.78 + 0.22 * sin(pos.x * 0.42 + animTime * 2.1 - pos.y * 0.11);
}

float yoshikawaSacredCrestHalo(float dx, float dy, float animTime)
{
    float ed = length(vec2(dx / 19.0, (dy - 2.0) / 8.5));
    float runeMod = 0.74 + 0.26 * cos(atan(dy - 2.0, dx) * 8.0 + animTime * 1.85);
    float washRing = exp(-pow((ed - 1.0) / 0.16, 2.0)) * 0.58;
    float outerRing = max(1.0 - smoothstep(0.04, 0.14, abs(ed - 1.0)), washRing);
    float innerRing = (1.0 - smoothstep(0.025, 0.095, abs(ed - 0.68))) * 0.72;
    return max(outerRing, innerRing) * runeMod;
}

vec3 yoshikawaShadowGlaze(float styleLvl, int expShadow)
{
    if (expShadow == 1 || expShadow == 3)
        return vec3(1.06, 0.95, 0.77);
    if (styleLvl <= 0.001)
        return vec3(1.0, 0.98, 0.94);
    return mix(vec3(1.0, 0.98, 0.94), vec3(1.03, 0.96, 0.82), clamp(styleLvl * 0.65, 0.0, 1.0));
}

float yoshikawaBrushBeamMask(vec2 p)
{
    // Tapered vertical light pillar / aura ray with subtle brush-fiber texture.
    float vFade = smoothstep(-1.0, -0.28, p.y) * (1.0 - smoothstep(0.18, 1.0, p.y));
    float core = exp(-abs(p.x) * 5.6);
    float fiber = 0.88 + 0.12 * sin(p.x * 9.5 + p.y * 2.2);
    float sheath = (1.0 - smoothstep(0.12, 0.96, abs(p.x))) * 0.44 * fiber;
    float glow =
        exp(-dot(vec2(p.x * 1.8, p.y * 0.85), vec2(p.x * 1.8, p.y * 0.85)) * 3.2) * 0.35;
    return clamp((core * 0.78 + sheath + glow) * vFade, 0.0, 1.0);
}

float yoshikawaCelStarGlimmerMask(vec2 p)
{
    // Asymmetric cel-glint cross-needle star with delicate diagonal mineral facets.
    float d = length(p);
    float core = exp(-d * d * 14.0);
    float rayV = exp(-abs(p.x) * 16.5) * (1.0 - smoothstep(0.0, 1.0, abs(p.y)));
    float rayH = exp(-abs(p.y) * 14.5) * (1.0 - smoothstep(0.0, 0.86, abs(p.x)));
    float crossRays = max(rayV, rayH);
    float diagA = exp(-abs(p.x - p.y) * 13.0) * (1.0 - smoothstep(0.0, 0.70, d));
    float diagB = exp(-abs(p.x + p.y) * 13.0) * (1.0 - smoothstep(0.0, 0.70, d));
    return clamp(core * 0.92 + crossRays * 0.88 + max(diagA, diagB) * 0.48, 0.0, 1.0);
}
