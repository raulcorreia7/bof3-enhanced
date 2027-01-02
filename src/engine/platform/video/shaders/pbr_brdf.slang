module pbr_brdf;

import color_space;

// Pure PBR BRDF, surface material classification, and micro-relief helpers.
// Zero uniform dependencies.

// A rain film narrows the reflected lobe without turning polished metal
// and porous stone into the same material at full saturation.
public float wetRoughness(float roughness, float wetness)
{
    const float kRainRoughnessScale = 0.57;
    return lerp(roughness, max(0.05, roughness * kRainRoughnessScale), saturate(wetness));
}

// Derivatives require a complete pixel quad. A missing neighbor has no surface
// normal and cannot widen the specular lobe of the visible receiver.
public float normalVariance(float3 normal, float extraVar, bool covered)
{
    float4 tagged = covered ? float4(normal, 1.0) : float4(0.0, 0.0, 0.0, 0.0);
    float4 dx;
    float4 dy;
    __target_switch
    {
    case spirv:
        // The Slang float4 overload promotes this module to SPIR-V 1.4.
        dx = spirv_asm { result:$$float4 = OpDPdx $tagged; };
        dy = spirv_asm { result:$$float4 = OpDPdy $tagged; };
        break;
    default:
        dx = ddx(tagged);
        dy = ddy(tagged);
        break;
    }
    float vx = dx.w == 0.0 ? dot(dx.xyz, dx.xyz) : 0.0;
    float vy = dy.w == 0.0 ? dot(dy.xyz, dy.xyz) : 0.0;
    return vx + vy + extraVar;
}

public static const float kDefaultMinGgxAlpha2 = 0.036;
public static const float kModernMinGgxAlpha2 = 0.004;

// Tokuyoshi and Kaplanyan (I3D 2019), Eq. 5. A half-pixel standard deviation
// adds variance directly in GGX alpha squared. Limit broadening on polished facets.
public float filterGgxAlpha2(float roughness, float dsum,
                             float minAlpha2 = kDefaultMinGgxAlpha2)
{
    float alpha = roughness * roughness;
    float kappa = lerp(0.08, 0.18, smoothstep(0.2, 0.6, roughness));
    return clamp(alpha * alpha + min(0.25 * dsum, kappa), minAlpha2, 1.0);
}

// Toksvig (2004), Eq. 1. Only minified normal maps contain a filtered footprint.
public float mipAlpha2(float meanLength, float lod)
{
    float variance = (1.0 - meanLength) / max(meanLength, 1e-3);
    return saturate(2.0 * variance) * saturate(lod);
}

public float mipRoughness(float roughness, float extraAlpha2)
{
    float alpha = roughness * roughness;
    return sqrt(sqrt(saturate(alpha * alpha + extraAlpha2)));
}

// Heitz (JCGT 2014) height-correlated Smith GGX microfacet specular BRDF.
public float3 evalGGXSpecularCorrelated(float3 N, float3 L, float3 V, float alpha2, float3 F0)
{
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 1e-3);
    if (ndl <= 0.0)
        return float3(0.0, 0.0, 0.0);
    float3 H = safeNormalize(L + V, float3(0.0, 0.0, 1.0));
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float denom = ndh * ndh * (alpha2 - 1.0) + 1.0;
    float D = alpha2 / max(3.14159265 * denom * denom, 1e-4);
    float gl = ndl * sqrt(alpha2 + (1.0 - alpha2) * ndv * ndv);
    float gv = ndv * sqrt(alpha2 + (1.0 - alpha2) * ndl * ndl);
    float Vis = 0.5 / max(gl + gv, 1e-4);
    float m = 1.0 - clamp(vdh, 0.0, 1.0);
    float m2 = m * m;
    float3 F = F0 + (1.0 - F0) * (m2 * m2 * m);
    return F * (D * Vis * ndl);
}

// Lagarde & de Rousiers (Frostbite, SIGGRAPH 2014 Eq. 70) roughness-aware specular occlusion.
public float evalSpecOcclusion(float ndv, float ao, float roughness)
{
    return saturate(pow(max(ndv, 0.0) + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao);
}

// Jimenez et al. (Activision, SIGGRAPH 2016) multi-bounce colored indirect occlusion fit.
static const float2 kMultiBounceFitA = float2(2.0404, -0.3324);
static const float2 kMultiBounceFitB = float2(-4.7951, 0.6417);
static const float2 kMultiBounceFitC = float2(2.7552, 0.6903);

public float3 evalMultiBounceAo(float visibility, float3 albedo)
{
    float3 a = kMultiBounceFitA.x * albedo + kMultiBounceFitA.y;
    float3 b = kMultiBounceFitB.x * albedo + kMultiBounceFitB.y;
    float3 c = kMultiBounceFitC.x * albedo + kMultiBounceFitC.y;
    return clamp(max(float3(visibility, visibility, visibility),
                     ((visibility * a + b) * visibility + c) * visibility),
                 0.0, 1.0);
}

// Turquin (ILM 2019) / Fdez-Aguera analytic microfacet multiple-scattering energy boost.
static const float kMultiScatterBase = 0.28;
static const float kMultiScatterQuad = 0.22;
static const float kMultiScatterFresnel = 0.45;
static const float kMultiScatterMinEss = 0.35;

public float3 evalGgxMultiScatterComp(float ndv, float roughness, float3 F0)
{
    float r = clamp(roughness, 0.05, 1.0);
    float fresnel = pow(1.0 - clamp(ndv, 0.0, 1.0), 5.0);
    float ess = clamp(
        1.0 - r * (kMultiScatterBase + kMultiScatterQuad * r) * (1.0 - kMultiScatterFresnel * fresnel),
        kMultiScatterMinEss, 1.0);
    return 1.0 + F0 * ((1.0 / ess) - 1.0);
}

// Burley (Disney, SIGGRAPH 2012) diffuse retro-reflection factor, bounded for stylized shading.
static const float kBurleyMin = 0.82;
static const float kBurleyMax = 1.18;

public float evalBurleyDiffuse(float ndl, float ndv, float vdh, float roughness)
{
    float fd90 = 0.5 + 2.0 * vdh * vdh * roughness;
    float fl = 1.0 + (fd90 - 1.0) * pow(1.0 - clamp(ndl, 0.0, 1.0), 5.0);
    float fv = 1.0 + (fd90 - 1.0) * pow(1.0 - clamp(ndv, 0.0, 1.0), 5.0);
    return clamp(fl * fv, kBurleyMin, kBurleyMax);
}

// Subtle micro-cavity ambient occlusion derived from surface normal variance (zero extra fetches).
public float evalMicroCavityAo(float normVar, float strength = 0.12)
{
    return 1.0 - saturate(strength) * saturate(normVar * 2.5);
}

// Physically consistent diffuse energy conservation kD = (1 - F) * (1 - metal).
public float3 evalDiffuseEnergyFactor(float3 fresnel, float metallic)
{
    return (float3(1.0, 1.0, 1.0) - saturate(fresnel)) * (1.0 - saturate(metallic));
}

public float3 evalDiffuseEnergyFactor(float vdh, float3 F0, float metallic)
{
    float m = 1.0 - saturate(vdh);
    float m2 = m * m;
    float3 F = F0 + (float3(1.0, 1.0, 1.0) - F0) * (m2 * m2 * m);
    return evalDiffuseEnergyFactor(F, metallic);
}

// Smooth C-infinity Reinhard specular knee avoiding hard highlight clipping.
public float3 applyReinhardSpecKnee(float3 spec, float cap)
{
    float3 s = max(spec, float3(0.0, 0.0, 0.0));
    float c = max(cap, 1e-4);
    return s / (float3(1.0, 1.0, 1.0) + s / c);
}

// Continuous smoothstep-blended material classification (stone, wood, foliage, cloth,
// metallic armor, crystal, and water) without hard bucket contour artifacts.
public void autoClassifySurfacePbr(float3 baseSrgb, float maxBase, bool ground, bool actor,
                                   bool isWaterField, bool details, bool luminous,
                                   out float outRough, out float outMetal)
{
    float minBase = min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    float chroma = max(maxBase - minBase, 0.0);
    float groundW = ground ? 1.0 : 0.0;
    float actorW = actor ? 1.0 : 0.0;

    // Neutral matte stone/masonry baseline.
    float rough = 0.72;
    float metal = 0.0;

    // Warm wood surfaces (r > g > b with moderate chroma).
    float woodW = smoothstep(0.03, 0.14, baseSrgb.r - baseSrgb.g) *
                  smoothstep(0.02, 0.12, baseSrgb.g - baseSrgb.b) *
                  smoothstep(0.06, 0.18, chroma) * smoothstep(0.55, 0.30, chroma);
    rough = lerp(rough, 0.62, woodW);

    // Organic foliage (green-dominant albedo).
    float foliageW = smoothstep(0.03, 0.12, baseSrgb.g - baseSrgb.r) *
                     smoothstep(0.01, 0.10, baseSrgb.g - baseSrgb.b);
    rough = lerp(rough, 0.74, foliageW);

    // Cloth and skin on actor geometry.
    rough = lerp(rough, 0.78, actorW);

    // Metallic armor, blades, and mechanisms (low chroma, bright, non-ground).
    float metalLo = (details && actor) ? 0.62 : 0.36;
    float metalHi = (details && actor) ? 0.78 : 0.56;
    float metalW = (1.0 - groundW) * smoothstep(0.16, 0.06, chroma) *
                   smoothstep(metalLo, metalHi, maxBase);
    rough = lerp(rough, 0.34, metalW);
    metal = lerp(metal, 0.62, metalW);

    // Crystalline, gem, and vitreous accents.
    float crystalGate = (!details || luminous) ? 1.0 : 0.0;
    float crystalW = crystalGate * smoothstep(0.54, 0.72, maxBase) *
                     smoothstep(0.16, 0.30, chroma);
    rough = lerp(rough, 0.20, crystalW);
    metal = lerp(metal, 0.16, crystalW);

    if (isWaterField)
    {
        rough = 0.20;
        metal = 0.0;
    }

    outRough = rough;
    outMetal = metal;
}

public void autoClassifySurfacePbr(float3 baseSrgb, float maxBase, bool ground, bool actor,
                                   bool isWaterField, bool details, bool luminous, float normVar,
                                   out float outRough, out float outMetal, out float outMicroAo)
{
    autoClassifySurfacePbr(baseSrgb, maxBase, ground, actor, isWaterField, details, luminous,
                           outRough, outMetal);
    outMicroAo = evalMicroCavityAo(normVar);
}

public float evalMicroReliefFactor(float2 gMicro, float strength, float2 sunDir)
{
    float edgeAtten = 1.0 / (1.0 + length(gMicro) * 3.0);
    float3 nMicro = normalize(float3(-gMicro * (3.2 * strength * edgeAtten), 1.0));
    float3 lDir = normalize(float3(sunDir, 0.85));
    return clamp(dot(nMicro, lDir) - lDir.z, -0.22, 0.22);
}
