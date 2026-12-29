// Radiance Cascades probe reconstruction, albedo GI bounce, silhouette rim, and shadow filters.
// Requires LightUbo/LightCompositeModUbo, scene/mask/radiance/gather/texDepth,
// color_space, light_surface.slang, and depth_normals.slang.

float3 lightAtSingle(float2 p, float2 radMax, float2 invRadSize)
{
    float2 c0 = clamp(p / params.x, float2(0.5, 0.5), radMax) * invRadSize;
    return radiance.SampleLevel(c0, 0.0).rgb;
}

float3 lightAt(float2 p, float2 radMax, float2 invRadSize, float3 centerLight,
               float surfaceZ = 0.0)
{
    float2 center = p / params.x;
    if (params.x < 2.0)
        return centerLight;
    if (!hasModernLighting())
    {
        float2 c1 = clamp(center + float2(0.5, 0.0), float2(0.5, 0.5), radMax) * invRadSize;
        float2 c2 = clamp(center + float2(-0.5, 0.0), float2(0.5, 0.5), radMax) * invRadSize;
        float2 c3 = clamp(center + float2(0.0, 0.5), float2(0.5, 0.5), radMax) * invRadSize;
        float2 c4 = clamp(center + float2(0.0, -0.5), float2(0.5, 0.5), radMax) * invRadSize;
        return centerLight * 0.44 +
               (radiance.SampleLevel(c1, 0.0).rgb + radiance.SampleLevel(c2, 0.0).rgb +
                radiance.SampleLevel(c3, 0.0).rgb + radiance.SampleLevel(c4, 0.0).rgb) *
                   0.14;
    }
    static const float2 kCross[4] = {
        float2(0.5, 0.0), float2(-0.5, 0.0), float2(0.0, 0.5), float2(0.0, -0.5)
    };
    float3 sum = centerLight * 0.44;
    float wSum = 0.44;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 q = p + kCross[i] * params.x;
        float w = (surfaceZ > 0.0) ? receiverWeight(q, surfaceZ)
                                   : (inLightView(q) && surface(q).a >= 0.1 ? 1.0 : 0.0);
        if (w <= 0.0)
            continue;
        float2 uv = clamp(center + kCross[i], float2(0.5, 0.5), radMax) * invRadSize;
        sum += radiance.SampleLevel(uv, 0.0).rgb * (0.14 * w);
        wSum += 0.14 * w;
    }
    return sum / wSum;
}

float3 bounce(float2 p, bool actor, float2 maskToSrc, float2 radMax, float2 invRadSize,
              float surfaceZ = 0.0)
{
    float3 reflected = float3(0.0, 0.0, 0.0);
    bool modern = hasModernLighting();
    for (int i = 0; i < 4; ++i)
    {
        float2 q = p + float2(i < 2 ? -2.0 : 2.0, (i & 1) == 0 ? -2.0 : 2.0);
        // A dark probe has no energy to return, even across a bright material.
        float3 incidentLin = lightAtSingle(q, radMax, invRadSize);
        if (all(incidentLin == 0.0))
            continue;
        float neighbor = surface(q).a;
        if (neighbor < 0.1 || surface((p + q) * 0.5).a < 0.1)
            continue;
        float3 albedo = colorAt(q, maskToSrc);
        if (modern)
        {
            float depthW = (surfaceZ > 0.0 && !actor) ? receiverWeight(q, surfaceZ) : 1.0;
            if (depthW <= 0.0)
                continue;
            float3 kIncident = incidentLin * karisWeight(incidentLin);
            float3 albedoLin = srgbToLinear(albedo);
            float maxAlb = max(max3(albedoLin), 0.10);
            float3 tint = lerp(float3(1.0, 1.0, 1.0), albedoLin / maxAlb, 0.55);
            reflected += kIncident * maxAlb * tint * depthW;
            if (actor && neighbor > 0.9)
                reflected += kIncident * lerp(float3(1.0, 1.0, 1.0), albedoLin, 0.45) * (0.12 * depthW);
            continue;
        }
        float3 albedoLin = albedo * albedo;
        float3 tint = lerp(float3(1.0, 1.0, 1.0), albedoLin * 1.35, 0.55);
        reflected += incidentLin * albedoLin * tint;
        if (actor && neighbor > 0.9)
            reflected += incidentLin * lerp(float3(1.0, 1.0, 1.0), albedoLin, 0.35) * 0.12;
    }
    return reflected * 0.04;
}

static const float kFloorBounceSpreadPx = 1.5;
static const float kFloorBounceDepthTol = 0.035;
static const float kFloorBounceNeutralFloor = 0.14;
static const float kFloorBouncePigmentWeight = 0.86;
static const float kFloorBounceGain = 0.22;

// Sample the lit receiver below the sprite's anchor. A bright floor can return
// coloured light onto a boot, even when the sprite blocks its own probe.
float3 floorBounce(float2 p, float height, float2 maskToSrc, float2 radMax, float2 invRadSize)
{
    float2 foot = resolveSpriteFloorSupport(spriteSupport(p, height));
    if (!inLightView(foot))
        return 0.0;
    float supportZ = floorSupportDepth(foot);
    float3 sum = 0.0;
    float wSum = 0.0;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        float2 q = float2(
            clamp(foot.x + (i == 0 ? -kFloorBounceSpreadPx : kFloorBounceSpreadPx), 0.5,
                  maskRect.z - 0.5),
            foot.y);
        if (surface(q).a < 253.5 / 255.0)
            continue;
        if (supportZ > 0.0 && abs(sampleViewDepth(q) - supportZ) > supportZ * kFloorBounceDepthTol)
            continue;
        float3 pigment = srgbToLinear(colorAt(q, maskToSrc));
        float3 incident = lightAtSingle(q, radMax, invRadSize);
        sum += incident * (kFloorBounceNeutralFloor + kFloorBouncePigmentWeight * pigment) /
               (1.0 + 2.0 * max3(incident));
        wSum += 1.0;
    }
    if (wSum <= 0.0)
        return 0.0;
    float fade = 1.0 - smoothstep(0.0, 12.0, height);
    return (sum / wSum) * (kFloorBounceGain * fade);
}

float3 rim(float2 p, int2 fragPx, int2 srcMin, int2 srcMax, float3 baseSrgb, float2 radMax,
           float2 invRadSize)
{
    static const float2 taps[3] = { float2(-1.0, 0.0), float2(0.0, -1.0), float2(1.0, 0.0) };
    static const int2 itaps[3] = { int2(-1, 0), int2(0, -1), int2(1, 0) };
    bool nearBoundary = surface(p + float2(0.0, 1.0)).a > 0.9;
    for (int i = 0; i < 3; ++i)
        nearBoundary = nearBoundary || surface(p + taps[i]).a > 0.9;
    if (!nearBoundary)
        return float3(0.0, 0.0, 0.0);

    float3 edge = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 3; ++i)
    {
        if (surface(p + taps[i]).a <= 0.9)
            continue;
        int2 nPx = clamp(fragPx + itaps[i], srcMin, srcMax);
        float3 nCol = scene.Load(int3(nPx, 0)).rgb;
        float contrast = max3(abs(baseSrgb - nCol));
        float sil = smoothstep(0.10, 0.28, contrast);
        if (sil <= 0.0)
            continue;
        float3 sky = float3(0.020, 0.026, 0.035) * (i == 1 ? 1.0 : 0.55);
        float3 local = 0.0;
        if (params.x > 0.0)
        {
            float2 q = p + taps[i] * 5.0;
            local = lightAt(q, radMax, invRadSize, lightAtSingle(q, radMax, invRadSize)) * params.z;
        }
        edge = max(edge, (sky + local * 0.18) * sil);
    }
    return min(edge, float3(0.035, 0.035, 0.035));
}

float fetchShadowSample(int2 coord, int2 gatherMax)
{
    float s = gather.Load(int3(clamp(coord, int2(0, 0), gatherMax), 0)).a;
    return s > 0.9 ? 0.0 : s;
}

// Recover the source pixel centre before applying half-texel offsets.
// Interpolated UVs straddle texel boundaries at odd internal scales.
float2 shadowSampleCenter(float2 p)
{
    float2 scale = max(round(srcRect.zw / maskRect.zw), 1.0);
    return floor(p) + (floor(frac(p) * scale) + 0.5) / scale;
}

// A tap with no geometric support must not import a shadow from the
// opposite side of a depth break, even at native resolution.
float receiverWeight(float2 q, float depth, float2 slope = float2(0.0, 0.0),
                     float2 refP = float2(0.0, 0.0))
{
    if (!inLightView(q) || surface(q).a < 253.5 / 255.0)
        return 0.0;
    if (depth <= 0.0)
        return 1.0;
    float expectedZ = depth / max(1.0 - dot(slope, q - refP), 0.25);
    float dz = abs(sampleViewDepth(q) - expectedZ) / max(expectedZ, 1e-4);
    return 1.0 - smoothstep(0.008, 0.024, dz);
}

float filteredShadow(float2 p, float baseLuma, float2 maskToSrc, int2 gatherMax,
                     float centerShadow, float dCenter)
{
    float darkGate = smoothstep(0.02, 0.08, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float soft = clamp(hdrShadowParams.z > 0.0 ? hdrShadowParams.z : 1.0, 0.25, 3.0);
    float invSoft2 = 1.0 / max(soft * soft, 0.0625);
    if (depthWetParams.y > 0.5 && viewParams.w > 0.5 && dCenter <= 0.0)
        return 0.0;
    float2 slope = dCenter > 0.0 ? planeGradient(p, dCenter, 1.0) : float2(0.0, 0.0);
    bool upsample = srcRect.z > maskRect.z * 1.25;
    if (upsample)
    {
        p = shadowSampleCenter(p);
        float2 base = floor(p - 0.5) + 0.5;
        int2 b0 = int2(base);
        float s00 = fetchShadowSample(b0, gatherMax);
        float s10 = fetchShadowSample(b0 + int2(1, 0), gatherMax);
        float s01 = fetchShadowSample(b0 + int2(0, 1), gatherMax);
        float s11 = fetchShadowSample(b0 + int2(1, 1), gatherMax);
        if (max(max(s00, s10), max(s01, s11)) <= 0.001)
            return 0.0;

        float samples[4] = { s00, s10, s01, s11 };
        static const float2 offsets[4] = {
            float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0), float2(1.0, 1.0)
        };
        float kSpatialLog2 = -(1.0 / 1.45) * invSoft2 * kLog2E;
        static const float kLumaLog2 = -28.0 * kLog2E;
        float sum = 0.0;
        float wSum = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            float2 q = base + offsets[i];
            float weight = receiverWeight(q, dCenter, slope, p);
            if (weight <= 0.0)
                continue;
            float2 spDelta = q - p;
            float qLuma = luma709(colorAt(q, maskToSrc));
            float dl = qLuma - baseLuma;
            float expTerm = dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2;
            float w = exp2(expTerm) * weight;
            sum += samples[i] * w;
            wSum += w;
        }
        float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
        return raw * darkGate;
    }

    if (centerShadow == 0.0 &&
        !coverageNearby(gather, p, float4(0.0, 0.0, maskRect.zw), false))
        return 0.0;
    float2 center = floor(p) + 0.5;
    float kSpatialLog2 = -0.5 * invSoft2 * kLog2E;
    static const float kLumaLog2 = -28.0 * kLog2E;
    float sum = 0.0;
    float wSum = 0.0;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            float2 off = float2(float(dx), float(dy));
            float2 q = center + off;
            float weight = receiverWeight(q, dCenter, slope, center);
            if (weight <= 0.0)
                continue;
            float exponent = dot(off, off) * kSpatialLog2;
            if (dx != 0 || dy != 0)
            {
                float qLuma = luma709(colorAt(q, maskToSrc));
                float dl = qLuma - baseLuma;
                exponent += (dl * dl) * kLumaLog2;
            }
            float w = exp2(exponent) * weight;
            sum += fetchShadowSample(int2(q), gatherMax) * w;
            wSum += w;
        }
    }
    float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
    return raw * darkGate;
}

// Depth- and luma-aware 2x2 bilateral upsample for 1x logical texLightVis on HD targets.
float4 filteredLightVis(float2 p, float baseLuma, float2 maskToSrc, int2 visMax, float dCenter)
{
    float2 sp = shadowSampleCenter(p);
    float2 base = floor(sp - 0.5) + 0.5;
    int2 b0 = int2(base);
    float4 v00 = texLightVis.Load(int3(clamp(b0, int2(0, 0), visMax), 0));
    float4 v10 = texLightVis.Load(int3(clamp(b0 + int2(1, 0), int2(0, 0), visMax), 0));
    float4 v01 = texLightVis.Load(int3(clamp(b0 + int2(0, 1), int2(0, 0), visMax), 0));
    float4 v11 = texLightVis.Load(int3(clamp(b0 + int2(1, 1), int2(0, 0), visMax), 0));
    if (all(min(min(v00, v10), min(v01, v11)) >= 0.999))
        return float4(1.0, 1.0, 1.0, 1.0);

    float2 slope = dCenter > 0.0 ? planeGradient(sp, dCenter, 1.0) : float2(0.0, 0.0);
    float soft = clamp(hdrShadowParams.z > 0.0 ? hdrShadowParams.z : 1.0, 0.25, 3.0);
    float invSoft2 = 1.0 / max(soft * soft, 0.0625);
    float kSpatialLog2 = -(1.0 / 1.45) * invSoft2 * kLog2E;
    static const float kLumaLog2 = -28.0 * kLog2E;
    float4 samples[4] = { v00, v10, v01, v11 };
    static const float2 offsets[4] = {
        float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0), float2(1.0, 1.0)
    };
    float4 sum = 0.0;
    float wSum = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 q = base + offsets[i];
        float weight = receiverWeight(q, dCenter, slope, sp);
        if (weight <= 0.0)
            continue;
        float2 spDelta = q - sp;
        float qLuma = luma709(colorAt(q, maskToSrc));
        float dl = qLuma - baseLuma;
        float expTerm = dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2;
        float w = exp2(expTerm) * weight;
        sum += samples[i] * w;
        wSum += w;
    }
    if (wSum > 1e-4)
        return sum / wSum;
    return texLightVis.Load(int3(clamp(int2(p), int2(0, 0), visMax), 0));
}

float evalFootContactShadow(float2 p, float luma, float strength)
{
    p = shadowSampleCenter(p);
    float footOcc = 0.0;
    float nearest = 0.0;
    float2 support = p;
    float2 caster = p;
    static const float2 cTaps[5] = {
        float2(0.0, -1.5), float2(-1.5, -2.5), float2(1.5, -2.5),
        float2(0.0, -3.5), float2(0.0, -5.0)
    };
    static const float cWeights[5] = { 0.40, 0.22, 0.22, 0.16, 0.10 };
    for (int i = 0; i < 5; ++i)
    {
        float m = surface(p + cTaps[i]).a;
        if (m >= 0.1 && m < 0.9)
        {
            float contact = 1.0;
            if (hasModernShadows())
            {
                // Only a receiver at the foot plane should darken. Uniform sprite
                // coverage would print a second contour around heads and weapons.
                float distance = p.y - spriteFootRow(p.y + cTaps[i].y, actorHeight(m));
                contact = smoothstep(-1.0, 0.25, distance) * (1.0 - smoothstep(0.5, 4.5, distance));
            }
            float weight = cWeights[i] * contact;
            if (weight > nearest)
            {
                caster = p + cTaps[i];
                support = spriteSupport(caster, actorHeight(m));
                nearest = weight;
            }
            footOcc += weight;
        }
    }
    if (footOcc <= 0.0)
        return 0.0;
    float depthWeight = lightViewFade(support, 3.0);
    if (depthWetParams.y > 0.5 && viewParams.w > 0.5)
        depthWeight = floorVisibility(p, sampleViewDepth(p), support, viewParams.z, sampleActorDepth(caster));
    if (localCtrl.z > 0.5)
        strength *= 0.58;
    return clamp(footOcc * 0.38 * strength * depthWeight * smoothstep(0.03, 0.14, luma), 0.0, 0.38);
}
