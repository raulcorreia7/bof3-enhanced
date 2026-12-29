module yoshikawa_stylize;

import color_space;
import light_coverage;

// Reusable Yoshikawa watercolor/gouache stylization and particle SDF helpers.
// Declares no uniforms so any fragment shader can import it directly.

public float yoshikawaInkGate(float luma)
{
    // Preserve warm sepia/sumi hand-inked linework and character eyes (luma < 0.18).
    return smoothstep(0.10, 0.24, luma);
}

public struct YoshikawaSurfaceInfo
{
    public bool applicable;
    public bool isSprite;
    public bool isRaised;
    public bool isGround;
    public bool isLuminousSpell;
    public bool isSpriteAccent;
    public float luma;
    public float maxBase;
    public float chroma;
    public float inkGate;
    public float spriteHeight;
    public float footWeight;
    public float crownWeight;
    public float toweringWeight;
};

public YoshikawaSurfaceInfo classifyYoshikawaSurface(float4 material, float3 baseSrgb, bool isWater)
{
    YoshikawaSurfaceInfo s;
    s.luma = luma709(baseSrgb);
    s.maxBase = max3(baseSrgb);
    float minBase = min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    s.chroma = s.maxBase - minBase;
    s.isSprite = material.a >= 0.1 && material.a < 0.9;
    s.isRaised = material.a >= 0.9 && material.a <= 0.98;
    s.isGround = material.a > 0.98;
    s.isLuminousSpell = any(material.rgb > float3(0.04, 0.04, 0.04));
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

// The scene works in units of paper white, including on an HDR display.
// Lighting may shade any pigment. Reserve the small positive response for
// cool garment edges and neutral hems, away from ink, skin and interior detail.
public float3 boundActorLight(YoshikawaSurfaceInfo s, float3 paint, float3 lit,
                              bool contour, float shadow)
{
    float3 shaded = min(lit, paint);
    bool accent = contour && s.isSpriteAccent;
    bool hem = s.spriteHeight < 12.0 && s.chroma < 0.12;
    bool warm = paint.r > max(paint.g, paint.b);
    if ((!accent && !hem) || warm || shadow > 0.0 || s.luma < 0.24 || s.maxBase > 0.92)
        return shaded;
    // One budget after all lobes. A saturated dye cannot reflect a missing
    // channel, and the strongest response cannot grow with display headroom.
    static const float kPaperWhiteGain = 0.025;
    static const float kPigmentGain = 0.06;
    float3 limit = min(kPaperWhiteGain, paint * kPigmentGain);
    float3 added = max(lit - paint, 0.0);
    return shaded + added * limit / max(added + limit, 1e-6);
}

public float3 yoshikawaGouachePigmentBoost(float3 linCol, float baseMax, float inkGate,
                                           float litFactor, float strength)
{
    float midBand = inkGate * (1.0 - smoothstep(0.66, 0.90, baseMax));
    float lum = luma709(linCol);
    return max(lerp(float3(lum, lum, lum), linCol, 1.0 + strength * midBand * litFactor),
               float3(0.0, 0.0, 0.0));
}

public static const int kSpellElemFire = 1;
public static const int kSpellElemFrost = 2;
public static const int kSpellElemThunder = 3;
public static const int kSpellElemWind = 4;
public static const int kSpellElemEarth = 5;
public static const int kSpellElemHoly = 6;

public float2 yoshikawaSpellPrismOffset(int retailElem, float2 p, float t)
{
    static const float kFireFreqY = 0.55;
    static const float kFireSpeed = 3.8;
    static const float kFireAmpX = 0.40;
    static const float kFireRiseY = -0.20;
    static const float kThunderFreqY = 1.15;
    static const float kThunderSpeed = 6.5;
    static const float kThunderAmpX = 0.35;
    static const float kWindFreqY = 0.35;
    static const float kWindFreqX = 0.25;
    static const float kWindSpeedY = 4.2;
    static const float kWindSpeedX = 3.4;
    static const float kWindAmp = 0.32;
    static const float kEarthFreqX = 0.40;
    static const float kEarthSpeed = 3.2;
    static const float kEarthAmpY = 0.30;

    if (retailElem == kSpellElemFire)
        return float2(sin(p.y * kFireFreqY - t * kFireSpeed) * kFireAmpX, kFireRiseY);
    if (retailElem == kSpellElemThunder)
        return float2(sin(p.y * kThunderFreqY + t * kThunderSpeed) * kThunderAmpX, 0.0);
    if (retailElem == kSpellElemWind)
        return float2(cos(p.y * kWindFreqY - t * kWindSpeedY),
                      sin(p.x * kWindFreqX - t * kWindSpeedX)) *
               kWindAmp;
    if (retailElem == kSpellElemEarth)
        return float2(0.0, sin(p.x * kEarthFreqX + t * kEarthSpeed) * kEarthAmpY);
    return float2(0.0, 0.0);
}

public float3 yoshikawaChrysmInterference(float ndv, float baseMax)
{
    // Curated 3-stop mineral phase curve: amethyst -> cerulean -> dragon amber-gold.
    float phase = frac(1.15 * (1.0 - ndv) + baseMax * 0.45);
    return phase < 0.5
               ? lerp(float3(0.76, 0.54, 1.00), float3(0.44, 0.86, 1.00), phase * 2.0)
               : lerp(float3(0.44, 0.86, 1.00), float3(1.00, 0.84, 0.48), (phase - 0.5) * 2.0);
}

public float3 yoshikawaAnisoCelAndVelvet(float3 pbrN, float3 Lkey, float3 V, float3 F0,
                                         float3 lightCol, float pbrMetal, bool actor, float inkG)
{
    if (pbrMetal > 0.35)
    {
        float3 Hk = safeNormalize(Lkey + V, float3(0.0, 0.0, 1.0));
        float3 T = safeNormalize(float3(-pbrN.y, pbrN.x, 0.0), float3(1.0, 0.0, 0.0));
        float tdh = dot(T, Hk);
        float sinTH = sqrt(max(1.0 - tdh * tdh, 0.0));
        float aniso = pow(sinTH, 18.0);
        float celBand = floor(aniso * 3.0 + 0.35) / 3.0 *
                        smoothstep(0.0, 0.25, max(dot(pbrN, Lkey), 0.0));
        return lightCol * F0 * (celBand * 0.42);
    }
    if (actor)
    {
        float m = clamp(1.0 - max(dot(pbrN, V), 0.0), 0.0, 1.0);
        float velvet = m * m * m;
        float3 velvetTint = lerp(float3(0.88, 0.95, 1.08), float3(1.06, 0.95, 0.80),
                                 clamp(0.5 * pbrN.y + 0.5, 0.0, 1.0));
        return lightCol * velvetTint * (velvet * 0.046 * inkG);
    }
    return float3(0.0, 0.0, 0.0);
}

public float3 yoshikawaPbrDiffuseTint(float ndlWrap, float pbrStr, float pbrNormStr)
{
    return lerp(float3(1.0, 1.0, 1.0),
                lerp(float3(0.90, 0.93, 0.98), float3(1.08, 1.06, 1.01), ndlWrap),
                clamp(pbrStr * 0.45, 0.0, 0.75) * clamp(pbrNormStr, 0.0, 1.2));
}

public float yoshikawaArchetypeBeamWave(float2 pos, float dx, float dy, float kind, float animTime,
                                        float3 col, out float3 outBeamCol)
{
    if (kind >= 2.8)
    {
        // Dragon / Kaiser / Weretiger: helical ascending plume.
        outBeamCol = lerp(col, float3(1.0, 0.96, 0.86), 0.26);
        return 0.75 + 0.25 * sin(dy * 0.22 - animTime * 2.8 + dx * 0.25);
    }
    if (kind >= 1.8)
    {
        // Ward / Shield / Barrier: faceted prism wave.
        outBeamCol = lerp(col, float3(0.94, 0.98, 1.0), 0.22);
        return 0.77 + 0.23 * cos(dx * 0.52 + dy * 0.34 - animTime * 2.3);
    }
    // Focus / Learn / Examine / Stat Buff: soft watercolor breath wash.
    outBeamCol = lerp(col, float3(1.0, 0.97, 0.90), 0.20);
    return 0.78 + 0.22 * sin(pos.x * 0.42 + animTime * 2.1 - pos.y * 0.11);
}

public float yoshikawaSacredCrestHalo(float dx, float dy, float animTime)
{
    float ed = length(float2(dx / 19.0, (dy - 2.0) / 8.5));
    if (ed < 0.5 || ed > 1.48)
        return 0.0;
    float runeMod = 0.74 + 0.26 * cos(atan2(dy - 2.0, dx) * 8.0 + animTime * 1.85);
    float offset = (ed - 1.0) / 0.16;
    float washRing = exp(-offset * offset) * 0.58;
    float outerRing = max(1.0 - smoothstep(0.04, 0.14, abs(ed - 1.0)), washRing);
    float innerRing = (1.0 - smoothstep(0.025, 0.095, abs(ed - 0.68))) * 0.72;
    return max(outerRing, innerRing) * runeMod;
}

public float3 yoshikawaShadowGlaze(int expShadow)
{
    if (expShadow == 1 || expShadow == 3)
        return float3(1.06, 0.95, 0.77);
    return float3(1.0, 0.98, 0.94);
}

public float yoshikawaBrushBeamMask(float2 p)
{
    // Tapered vertical light pillar / aura ray with subtle brush-fiber texture.
    float vFade = smoothstep(-1.0, -0.28, p.y) * (1.0 - smoothstep(0.18, 1.0, p.y));
    float core = exp(-abs(p.x) * 5.6);
    float fiber = 0.88 + 0.12 * sin(p.x * 9.5 + p.y * 2.2);
    float sheath = (1.0 - smoothstep(0.12, 0.96, abs(p.x))) * 0.44 * fiber;
    float glow =
        exp(-dot(float2(p.x * 1.8, p.y * 0.85), float2(p.x * 1.8, p.y * 0.85)) * 3.2) * 0.35;
    return clamp((core * 0.78 + sheath + glow) * vFade, 0.0, 1.0);
}

public float yoshikawaCelStarGlimmerMask(float2 p)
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
