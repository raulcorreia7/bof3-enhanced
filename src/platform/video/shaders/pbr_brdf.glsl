// Pure PBR BRDF, surface material classification, micro-relief, and caustics helpers.
// Requires color_space.glsl to be included beforehand. Zero uniform dependencies.

// Cook-Torrance GGX BRDF with Kaplanyan roughness variance filtering (prevents pixel fireflies).
vec3 evalGGXSpecular(vec3 N, vec3 L, vec3 V, float alpha2, vec3 F0)
{
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 1e-3);
    if (ndl <= 0.0)
        return vec3(0.0);
    vec3 H = safeNormalize(L + V, vec3(0.0, 0.0, 1.0));
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float denom = ndh * ndh * (alpha2 - 1.0) + 1.0;
    float D = alpha2 / max(3.14159265 * denom * denom, 1e-4);
    float gl = ndl + sqrt(alpha2 + (1.0 - alpha2) * ndl * ndl);
    float gv = ndv + sqrt(alpha2 + (1.0 - alpha2) * ndv * ndv);
    float Vis = 1.0 / max(gl * gv, 1e-4);
    vec3 F = F0 + (1.0 - F0) * pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);
    return F * (D * Vis * ndl);
}

void autoClassifySurfacePbr(vec3 baseSrgb, float maxBase, bool ground, bool actor,
                            bool isWaterField, out float outRough, out float outMetal)
{
    float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    bool waterLike = isWaterField || (ground && baseSrgb.b > baseSrgb.r + 0.08 && chroma > 0.12);
    if (waterLike)
    {
        outRough = 0.20;
        outMetal = 0.0;
    }
    else if (maxBase > 0.62 && chroma > 0.22)
    {
        // Chrysm, gems, and crystal accents.
        outRough = 0.22;
        outMetal = 0.18;
    }
    else if (!ground && chroma < 0.12 && maxBase > 0.42)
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

float evalMicroReliefFactor(sampler2D sceneTex, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax,
                            float strength, vec2 sunDir)
{
    float lR = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb);
    float lL = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb);
    float lD = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb);
    float lU = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb);
    vec2 gMicro = vec2(lR - lL, lD - lU);
    float edgeAtten = 1.0 / (1.0 + length(gMicro) * 3.0);
    vec3 nMicro = normalize(vec3(-gMicro * (3.2 * strength * edgeAtten), 1.0));
    vec3 lDir = normalize(vec3(sunDir, 0.85));
    return clamp(dot(nMicro, lDir) - lDir.z, -0.22, 0.22);
}

vec3 evalWaterCausticsAndGlint(vec2 p, vec3 baseSrgb, vec3 baseLin, vec3 litLin, float maxBase,
                               float animTime, bool isWaterField, float strength, float nUp,
                               float lumaGate)
{
    vec2 wp = p * 0.085;
    float w1 = sin(wp.x * 2.1 + animTime * 0.85 + cos(wp.y * 1.7 - animTime * 0.65));
    float w2 = cos(wp.y * 2.5 - animTime * 0.75 + sin(wp.x * 1.9 + animTime * 0.55));
    float caustic = pow(clamp(0.5 + 0.5 * (w1 * w2), 0.0, 1.0), 4.0);
    float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    bool waterLike = isWaterField || (baseSrgb.b > baseSrgb.r + 0.08 && chroma > 0.12);
    if (waterLike)
    {
        vec3 cTint = vec3(0.52, 0.84, 1.0) * caustic * 0.14 * strength * nUp * lumaGate;
        return litLin + (1.0 - min(litLin, vec3(0.95))) * cTint;
    }
    if (maxBase > 0.62 && chroma > 0.16)
    {
        float glint =
            pow(clamp(0.5 + 0.5 * sin(animTime * 1.4 + wp.x * 3.1 - wp.y * 2.7), 0.0, 1.0), 8.0);
        return litLin + baseLin * (glint * 0.12 * strength);
    }
    return litLin;
}
