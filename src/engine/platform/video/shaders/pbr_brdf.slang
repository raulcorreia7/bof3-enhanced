module pbr_brdf;

import color_space;

// Pure PBR BRDF, surface material classification, and micro-relief helpers.
// Zero uniform dependencies.

// Derivatives require a complete pixel quad. A missing neighbor has no surface
// normal and cannot widen the specular lobe of the visible receiver.
public float normalVariance(float3 normal, float extraVar, bool covered)
{
    float4 tagged = covered ? float4(normal, 1.0) : float4(0.0, 0.0, 0.0, 0.0);
    // The Slang float4 overload promotes this module to SPIR-V 1.4.
    float4 dx = spirv_asm { result:$$float4 = OpDPdx $tagged; };
    float4 dy = spirv_asm { result:$$float4 = OpDPdy $tagged; };
    float vx = dx.w == 0.0 ? dot(dx.xyz, dx.xyz) : 0.0;
    float vy = dy.w == 0.0 ? dot(dy.xyz, dy.xyz) : 0.0;
    return vx + vy + extraVar;
}

public static const float kDefaultMinGgxAlpha2 = 0.036;
public static const float kModernMinGgxAlpha2 = 0.004;

// Tokuyoshi & Kaplanyan (JCGT 2021) projected-space NDF filtering for specular AA.
public float filterGgxAlpha2(float roughness, float variance,
                             float minAlpha2 = kDefaultMinGgxAlpha2)
{
    float a2 = clamp(roughness * roughness * roughness * roughness, 0.002, 0.999);
    float proj = a2 / max(1.0 - a2, 1e-4);
    float filtered = proj + min(2.0 * variance, 0.25);
    return clamp(filtered / (filtered + 1.0), minAlpha2, 1.0);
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

// Cook-Torrance GGX BRDF with Tokuyoshi-Kaplanyan variance filtering (prevents pixel fireflies).
public float3 evalGGXSpecular(float3 N, float3 L, float3 V, float alpha2, float3 F0)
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
    float gl = ndl + sqrt(alpha2 + (1.0 - alpha2) * ndl * ndl);
    float gv = ndv + sqrt(alpha2 + (1.0 - alpha2) * ndv * ndv);
    float Vis = 1.0 / max(gl * gv, 1e-4);
    float3 F = F0 + (1.0 - F0) * pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);
    return F * (D * Vis * ndl);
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

// Burley (Disney, SIGGRAPH 2012) diffuse retro-reflection factor, bounded for stylized 2D-HD.
static const float kBurleyMin = 0.82;
static const float kBurleyMax = 1.18;

public float evalBurleyDiffuse(float ndl, float ndv, float vdh, float roughness)
{
    float fd90 = 0.5 + 2.0 * vdh * vdh * roughness;
    float fl = 1.0 + (fd90 - 1.0) * pow(1.0 - clamp(ndl, 0.0, 1.0), 5.0);
    float fv = 1.0 + (fd90 - 1.0) * pow(1.0 - clamp(ndv, 0.0, 1.0), 5.0);
    return clamp(fl * fv, kBurleyMin, kBurleyMax);
}

public void autoClassifySurfacePbr(float3 baseSrgb, float maxBase, bool ground, bool actor,
                                   bool isWaterField, bool details, bool luminous,
                                   out float outRough, out float outMetal)
{
    float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    // Diorama shares the reflection mask. Blue clothes, stone and canvas
    // retain a broad dielectric highlight, even on a map with water.
    bool waterLike = isWaterField ||
                     (!details && ground && baseSrgb.b > baseSrgb.r + 0.08 && chroma > 0.12);
    if (waterLike)
    {
        outRough = 0.20;
        outMetal = 0.0;
    }
    else if (maxBase > 0.62 && chroma > 0.22 && (!details || luminous))
    {
        // Chrysm, gems, and crystal accents.
        outRough = 0.22;
        outMetal = 0.18;
    }
    else if (!ground && chroma < 0.12 && maxBase > 0.42 && (!details || !actor || maxBase > 0.72))
    {
        // Metallic armor, blades, and mechanisms.
        outRough = 0.34;
        outMetal = 0.62;
    }
    else if (actor || (baseSrgb.g > baseSrgb.r + 0.08 && baseSrgb.g > baseSrgb.b))
    {
        // Foliage, cloth, and skin.
        outRough = 0.78;
        outMetal = 0.0;
    }
    else
    {
        outRough = 0.66;
        outMetal = 0.0;
    }
}

public float2 microReliefGradient(Sampler2D sceneTex, int2 fragPx, int2 srcMin, int2 srcMax)
{
    float lR = luma709(sceneTex.Load(int3(clamp(fragPx + int2(1, 0), srcMin, srcMax), 0)).rgb);
    float lL = luma709(sceneTex.Load(int3(clamp(fragPx + int2(-1, 0), srcMin, srcMax), 0)).rgb);
    float lD = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, 1), srcMin, srcMax), 0)).rgb);
    float lU = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, -1), srcMin, srcMax), 0)).rgb);
    return float2(lR - lL, lD - lU);
}

public float evalMicroReliefFactor(float2 gMicro, float strength, float2 sunDir)
{
    float edgeAtten = 1.0 / (1.0 + length(gMicro) * 3.0);
    float3 nMicro = normalize(float3(-gMicro * (3.2 * strength * edgeAtten), 1.0));
    float3 lDir = normalize(float3(sunDir, 0.85));
    return clamp(dot(nMicro, lDir) - lDir.z, -0.22, 0.22);
}
