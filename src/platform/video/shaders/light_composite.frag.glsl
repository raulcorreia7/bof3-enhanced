#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 2, binding = 3) uniform sampler2D gather;
layout(set = 3, binding = 0) uniform LightUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 result;

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

vec4 surface(vec2 p)
{
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, maskRect.zw)))
        return vec4(0.0);
    return texelFetch(mask, ivec2(maskRect.xy + p), 0);
}

vec4 surfaceClamped(vec2 p)
{
    vec2 c = clamp(p, vec2(0.0), maskRect.zw - vec2(1.0));
    return texelFetch(mask, ivec2(maskRect.xy + c), 0);
}

vec3 colorAt(vec2 p, vec2 maskToSrc)
{
    return texelFetch(scene, ivec2(srcRect.xy + p * maskToSrc), 0).rgb;
}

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
    // Smooth 5-tap tent reconstruction eliminates C0 probe diamond artifacts at 2x/4x spacing.
    vec2 c1 = clamp(center + vec2(0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c2 = clamp(center + vec2(-0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c3 = clamp(center + vec2(0.0, 0.5), vec2(0.5), radMax) * invRadSize;
    vec2 c4 = clamp(center + vec2(0.0, -0.5), vec2(0.5), radMax) * invRadSize;
    return textureLod(radiance, c0, 0.0).rgb * 0.44 +
           (textureLod(radiance, c1, 0.0).rgb + textureLod(radiance, c2, 0.0).rgb +
            textureLod(radiance, c3, 0.0).rgb + textureLod(radiance, c4, 0.0).rgb) * 0.14;
}

// Gentle linear-space GI bounce avoiding over-bright actor halos.
// Uses single bilinear radiance taps and quadratic sRGB approximation since the 4-neighbor
// sum is already low-frequency and scaled by 0.04.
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
        reflected += incidentLin * albedoLin;
        if (actor && neighbor > 0.9)
            reflected += incidentLin * 0.10;
    }
    return reflected * 0.04;
}

// Opt-in rim light weighted strictly by high-res scene silhouette edges (never chunky 1x mask
// bands) and capped to <= 0.035 linear so sprites never develop bright halos.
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
        float contrast = max(abs(baseSrgb.r - nCol.r),
                             max(abs(baseSrgb.g - nCol.g), abs(baseSrgb.b - nCol.b)));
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

// Edge-preserving cross-bilateral filter/upsample of the 1x AO + soft shadow buffer.
// Uses a 2x2 bilinear-footprint bilateral upsample at >1x internal resolution with a fast
// zero-shadow early-out across the 1x gather buffer to avoid strided high-res scene fetches.
float filteredShadow(vec2 p, vec3 baseSrgb, vec2 maskToSrc, ivec2 gatherMax, float centerShadow)
{
    float baseLuma = dot(baseSrgb, vec3(0.2126, 0.7152, 0.0722));
    // Protect pure-black retail oval shadows without double-gating light_ao's luma roll-off.
    float darkGate = smoothstep(0.02, 0.08, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    // log2(e) for hardware-native exp2 bilateral weights.
    const float kLog2E = 1.44269504;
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
        const float kSpatialLog2 = -(1.0 / 1.45) * kLog2E;
        const float kLumaLog2 = -28.0 * kLog2E;
        float sum = 0.0;
        float wSum = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            vec2 q = base + offsets[i];
            if (surface(q).a <= 0.98)
                continue;
            vec2 spDelta = q - p;
            float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
            float dl = qLuma - baseLuma;
            float w = exp2(dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2);
            sum += samples[i] * w;
            wSum += w;
        }
        float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
        return raw * darkGate;
    }

    vec2 center = floor(p) + 0.5;
    const float kSpatialLog2 = -0.5 * kLog2E;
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
                float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
                float dl = qLuma - baseLuma;
                exponent += (dl * dl) * kLumaLog2;
            }
            float w = exp2(exponent);
            float s = fetchShadowSample(ivec2(q), gatherMax);
            sum += s * w;
            wSum += w;
        }
    }

    float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
    return raw * darkGate;
}

void main()
{
    vec2 p = vUv * maskRect.zw;
    ivec2 srcMin = ivec2(srcRect.xy);
    ivec2 srcMax = max(ivec2(srcRect.xy + srcRect.zw) - ivec2(1), srcMin);
    ivec2 fragPx = clamp(ivec2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    result = textureLod(scene, sceneUv, 0.0);
    vec4 material = surface(p);
    if (material.a < 0.1)
        return;

    // light_ao precomputes the 1-texel UI/overlay guard band at 1x resolution into gather.a > 0.9.
    ivec2 gatherSize = textureSize(gather, 0);
    ivec2 gatherMax = max(gatherSize - ivec2(1), ivec2(0));
    float centerGatherA = texelFetch(gather, clamp(ivec2(p), ivec2(0), gatherMax), 0).a;
    if (centerGatherA > 0.9)
        return;

    vec3 baseSrgb = result.rgb;
    vec3 baseLin = srgbToLinear(baseSrgb);
    int flags = int(params.w);
    bool actor = material.a < 0.9;
    bool ground = material.a > 0.98;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
    vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);

    float maxBase = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b));
    // Keep dark sprite outlines and masonry seams readable under coloured light.
    float luma = dot(baseSrgb, vec3(0.2126, 0.7152, 0.0722));
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, luma);

    float shadow = 0.0;
    if (ground && (params.y > 0.0 || (flags & 2) != 0))
        shadow = filteredShadow(p, baseSrgb, maskToSrc, gatherMax, centerGatherA);

    vec3 litLin = baseLin;
    if (params.x > 0.0)
    {
        // Linear-space Radiance Cascades GI + gentle bounce + hue-preserving soft-knee ceiling.
        // Restrained gain so 100% intensity never floods the screen in field or battle.
        vec3 incomingLin = lightAt(p, radMax, invRadSize) +
                           bounce(p, actor, maskToSrc, radMax, invRadSize);
        float qualityGain = params.x == 2.0 ? 1.12 : 1.0;
        // Sprites and raised models retain more of their painted surface colour.
        vec3 reflectance = ground ? 0.34 + 0.52 * baseLin : 0.22 + 0.64 * baseLin;
        vec3 rawLight = incomingLin * reflectance * max(params.z, 0.0) * qualityGain;
        float peak = max(rawLight.r, max(rawLight.g, rawLight.b));
        float ceiling = (flags & 16) != 0 ? 0.10 : 0.18;
        float softPeak = (peak * ceiling) / (peak + ceiling);
        vec3 exposure = rawLight * (softPeak / max(peak, 1e-5));
        litLin += (1.0 - litLin) * exposure * lumaGate;
    }

    if ((flags & 4) != 0 && actor)
    {
        litLin += (1.0 - litLin) * rim(p, fragPx, srcMin, srcMax, baseSrgb, radMax, invRadSize) *
                  smoothstep(0.04, 0.22, maxBase);
    }

    if ((flags & 8) != 0)
    {
        vec2 gatherUv = clamp(p, vec2(0.5), vec2(gatherSize) - 0.5) / vec2(gatherSize);
        vec3 shaftLin = textureLod(gather, gatherUv, 0.0).rgb;
        litLin += (1.0 - litLin) * shaftLin * lumaGate;
    }

    if ((flags & 16) != 0)
    {
        // Hue-preserving linear battle limiter (<= 0.10 linear) for overlapping spells, rims and
        // shafts.
        vec3 added = max(litLin - baseLin, vec3(0.0));
        float peak = max(added.r, max(added.g, added.b));
        float highlight = max(baseLin.r, max(baseLin.g, baseLin.b));
        float gain = 1.0 - smoothstep(0.45, 0.95, highlight);
        float battleCap = 0.10 * gain;
        float limited = (peak * battleCap) / max(peak + battleCap, 1e-5);
        litLin = baseLin + added * (limited / max(peak, 1e-5));
    }

    // Apply restrained shadow/AO in linear light space and convert back to sRGB.
    vec3 outLin = litLin * (1.0 - vec3(1.0, 0.96, 0.86) * shadow);
    if (shadow <= 0.0 && all(equal(litLin, baseLin)))
        return;
    vec3 outSrgb = linearToSrgb(outLin);
    result.rgb = mix(baseSrgb, outSrgb, vec3(notEqual(outLin, baseLin)));
}
