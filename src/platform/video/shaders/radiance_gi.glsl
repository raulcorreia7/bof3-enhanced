// Radiance Cascades probe reconstruction, albedo GI bounce, silhouette rim, and shadow filters.
// Requires LightUbo/LightCompositeModUbo, scene/mask/radiance/gather/texDepth,
// color_space.glsl, light_surface.glsl, and depth_normals.glsl.

vec3 lightAtSingle(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 c0 = clamp(p / params.x, vec2(0.5), radMax) * invRadSize;
    return textureLod(radiance, c0, 0.0).rgb;
}

vec3 lightAt(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 center = p / params.x;
    vec2 c0 = clamp(center, vec2(0.5), radMax) * invRadSize;
    if (params.x < 2.0)
        return textureLod(radiance, c0, 0.0).rgb;
    vec2 c1 = clamp(center + vec2(0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c2 = clamp(center + vec2(-0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c3 = clamp(center + vec2(0.0, 0.5), vec2(0.5), radMax) * invRadSize;
    vec2 c4 = clamp(center + vec2(0.0, -0.5), vec2(0.5), radMax) * invRadSize;
    return textureLod(radiance, c0, 0.0).rgb * 0.44 +
           (textureLod(radiance, c1, 0.0).rgb + textureLod(radiance, c2, 0.0).rgb +
            textureLod(radiance, c3, 0.0).rgb + textureLod(radiance, c4, 0.0).rgb) *
               0.14;
}

vec3 bounce(vec2 p, bool actor, vec2 maskToSrc, vec2 radMax, vec2 invRadSize)
{
    vec3 reflected = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -2.0 : 2.0, (i & 1) == 0 ? -2.0 : 2.0);
        float neighbor = surface(q).a;
        if (neighbor < 0.1 || surface((p + q) * 0.5).a < 0.1)
            continue;
        vec3 albedo = colorAt(q, maskToSrc);
        vec3 albedoLin = albedo * albedo;
        vec3 incidentLin = lightAtSingle(q, radMax, invRadSize);
        vec3 tint = mix(vec3(1.0), albedoLin * 1.35, 0.55);
        reflected += incidentLin * albedoLin * tint;
        if (actor && neighbor > 0.9)
            reflected += incidentLin * mix(vec3(1.0), albedoLin, 0.35) * 0.12;
    }
    return reflected * 0.04;
}

vec3 rim(vec2 p, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax, vec3 baseSrgb, vec2 radMax,
         vec2 invRadSize)
{
    const vec2 taps[3] = vec2[3](vec2(-1.0, 0.0), vec2(0.0, -1.0), vec2(1.0, 0.0));
    const ivec2 itaps[3] = ivec2[3](ivec2(-1, 0), ivec2(0, -1), ivec2(1, 0));
    bool nearBoundary = surface(p + vec2(0.0, 1.0)).a > 0.9;
    for (int i = 0; i < 3; ++i)
        nearBoundary = nearBoundary || surface(p + taps[i]).a > 0.9;
    if (!nearBoundary)
        return vec3(0.0);

    vec3 edge = vec3(0.0);
    for (int i = 0; i < 3; ++i)
    {
        if (surface(p + taps[i]).a <= 0.9)
            continue;
        ivec2 nPx = clamp(fragPx + itaps[i], srcMin, srcMax);
        vec3 nCol = texelFetch(scene, nPx, 0).rgb;
        float contrast = max3(abs(baseSrgb - nCol));
        float sil = smoothstep(0.10, 0.28, contrast);
        if (sil <= 0.0)
            continue;
        vec3 sky = vec3(0.020, 0.026, 0.035) * (i == 1 ? 1.0 : 0.55);
        vec3 local = params.x > 0.0 ? lightAt(p + taps[i] * 5.0, radMax, invRadSize) * params.z
                                    : vec3(0.0);
        edge = max(edge, (sky + local * 0.18) * sil);
    }
    return min(edge, vec3(0.035));
}

float fetchShadowSample(ivec2 coord, ivec2 gatherMax)
{
    float s = texelFetch(gather, clamp(coord, ivec2(0), gatherMax), 0).a;
    return s > 0.9 ? 0.0 : s;
}

float filteredShadow(vec2 p, vec3 baseSrgb, vec2 maskToSrc, ivec2 gatherMax, float centerShadow)
{
    float baseLuma = luma709(baseSrgb);
    float darkGate = smoothstep(0.02, 0.08, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float soft = clamp(hdrShadowParams.z > 0.0 ? hdrShadowParams.z : 1.0, 0.25, 3.0);
    float invSoft2 = 1.0 / max(soft * soft, 0.0625);
    bool useDepthWeight = depthWetParams.y > 0.5 && modernParams.y > 0.001;
    float dCenter = useDepthWeight ? sampleViewDepth(p) : 0.0;
    bool upsample = srcRect.z > maskRect.z * 1.25;
    if (upsample)
    {
        vec2 base = floor(p - 0.5) + 0.5;
        ivec2 b0 = ivec2(base);
        float s00 = fetchShadowSample(b0, gatherMax);
        float s10 = fetchShadowSample(b0 + ivec2(1, 0), gatherMax);
        float s01 = fetchShadowSample(b0 + ivec2(0, 1), gatherMax);
        float s11 = fetchShadowSample(b0 + ivec2(1, 1), gatherMax);
        if (max(max(s00, s10), max(s01, s11)) <= 0.001)
            return 0.0;

        float samples[4] = float[4](s00, s10, s01, s11);
        const vec2 offsets[4] = vec2[4](
            vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
        float kSpatialLog2 = -(1.0 / 1.45) * invSoft2 * kLog2E;
        const float kLumaLog2 = -28.0 * kLog2E;
        float sum = 0.0;
        float wSum = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            vec2 q = base + offsets[i];
            if (surface(q).a <= 0.98)
                continue;
            vec2 spDelta = q - p;
            float qLuma = luma709(colorAt(q, maskToSrc));
            float dl = qLuma - baseLuma;
            float expTerm = dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2;
            if (useDepthWeight && dCenter > 0.0)
            {
                float dQ = sampleViewDepth(q);
                if (dQ > 0.0)
                    expTerm += -abs(dQ - dCenter) * 36.0 * kLog2E;
            }
            float w = exp2(expTerm);
            sum += samples[i] * w;
            wSum += w;
        }
        float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
        return raw * darkGate;
    }

    vec2 center = floor(p) + 0.5;
    float kSpatialLog2 = -0.5 * invSoft2 * kLog2E;
    const float kLumaLog2 = -28.0 * kLog2E;
    float sum = 0.0;
    float wSum = 0.0;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            vec2 off = vec2(float(dx), float(dy));
            vec2 q = center + off;
            if (surface(q).a <= 0.98)
                continue;
            float exponent = dot(off, off) * kSpatialLog2;
            if (dx != 0 || dy != 0)
            {
                float qLuma = luma709(colorAt(q, maskToSrc));
                float dl = qLuma - baseLuma;
                exponent += (dl * dl) * kLumaLog2;
            }
            float w = exp2(exponent);
            sum += fetchShadowSample(ivec2(q), gatherMax) * w;
            wSum += w;
        }
    }
    float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
    return raw * darkGate;
}

float evalFootContactShadow(vec2 p, float luma, float strength)
{
    float footOcc = 0.0;
    const vec2 cTaps[5] = vec2[5](vec2(0.0, -1.5), vec2(-1.5, -2.5), vec2(1.5, -2.5),
                                  vec2(0.0, -3.5), vec2(0.0, -5.0));
    const float cWeights[5] = float[5](0.40, 0.22, 0.22, 0.16, 0.10);
    for (int i = 0; i < 5; ++i)
    {
        float m = surface(p + cTaps[i]).a;
        if (m >= 0.1 && m < 0.9)
            footOcc += cWeights[i];
    }
    float depthWeight = 1.0;
    if (depthWetParams.y > 0.5)
    {
        float dG = sampleViewDepth(p);
        float dA = sampleViewDepth(p + vec2(0.0, -2.0));
        if (dG > 0.0 && dA > 0.0)
            depthWeight = 1.0 - smoothstep(0.02, 0.14, abs(dG - dA));
    }
    return clamp(footOcc * 0.32 * strength * depthWeight * smoothstep(0.03, 0.14, luma), 0.0, 0.32);
}

float evalSpriteDirectionalDropShadow(vec2 p, float luma, float sprLvl)
{
    vec2 stepDir = -normalize(vec2(sunDirPad.x, sunDirPad.y) + vec2(1e-4, 0.0));
    float castOcc = 0.0;
    for (int k = 1; k <= 4; ++k)
    {
        float m = surface(p + stepDir * (float(k) * 2.2)).a;
        if (m >= 0.1 && m < 0.9)
            castOcc += (1.0 - float(k - 1) * 0.22) * 0.30;
    }
    return clamp(castOcc * 0.24 * sprLvl * smoothstep(0.03, 0.14, luma), 0.0, 0.25);
}

void evalGiMultiBounceAndPenumbra(vec2 p, bool ground, float lumaGate, vec2 maskToSrc,
                                  vec2 radMax, vec2 invRadSize, inout vec3 litLin,
                                  inout float shadow)
{
    vec3 outerBounce = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -5.0 : 5.0, (i & 1) == 0 ? -5.0 : 5.0);
        if (surface(q).a < 0.1)
            continue;
        vec3 alb = colorAt(q, maskToSrc);
        outerBounce += lightAtSingle(q, radMax, invRadSize) * (alb * alb);
    }
    litLin += (1.0 - min(litLin, vec3(0.95))) * outerBounce *
              (0.032 * yoshikawaParams.z * lumaGate);
    if (ground && shadow > 0.001)
    {
        float nearOcc = (surface(p + vec2(0.0, -1.5)).a < 0.9 ||
                         surface(p + vec2(-1.5, 0.0)).a < 0.9 ||
                         surface(p + vec2(1.5, 0.0)).a < 0.9)
                            ? 1.0
                            : 0.0;
        float penumbraScale = mix(0.86, 1.12, nearOcc);
        shadow = clamp(shadow * mix(1.0, penumbraScale, min(yoshikawaParams.z * 0.55, 1.0)),
                       0.0, 0.40);
    }
}
