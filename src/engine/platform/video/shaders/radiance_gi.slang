module radiance_gi;

import color_space;
import depth_normals;
import scene_surface;

// Pure engine-core Radiance Cascades probe reconstruction, albedo GI bounce,
// silhouette rim, and bilateral shadow filters. Zero global bindings.

public struct ProbeLight
{
    public float3 incident;
    public float3 bounce;
    public float2 gradient;
};

static const float kIndirectGain = 0.32;
static const float kIndirectTint = 0.72;
static const float kMinReflectance = 0.10;
static const float kMinProbeWeight = 1e-4;

public ProbeLight sampleProbeLight(Sampler2D scene, Sampler2D mask, Sampler2D radiance,
                                   Sampler2D texDepth, float4 srcRect, float4 maskRect,
                                   float probeSpacing, float2 p, float tag, float depth,
                                   float2 maskToSrc, bool reflect)
{
    ProbeLight light = {};
    float2 last = ceil(maskRect.zw / probeSpacing) - 1.0;
    float2 grid = clamp(p / probeSpacing - 0.5, 0.0, last);
    float2 f = frac(grid);
    float3 corners[4];
    float3 peakFlux = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        int2 texel = min(int2(grid) + int2(j & 1, j >> 1), int2(last));
        corners[j] = radiance.Load(int3(texel, 0)).rgb;
        peakFlux = max(peakFlux, abs(corners[j]));
    }
    if (max(peakFlux.r, max(peakFlux.g, peakFlux.b)) < 1e-4)
        return light;
    float2 moment = float2(0.0, 0.0);
    float energy = 0.0;
    float total = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 corner = float2(float(i & 1), float(i >> 1));
        float2 weights = lerp(1.0 - f, f, corner);
        float w = weights.x * weights.y;
        float2 cell = floor(grid) + corner;
        float2 q = min((cell + 0.5) * probeSpacing, maskRect.zw - 0.5);
        if (w <= 0.0 || !sameReceiver(mask, texDepth, maskRect, p, tag, depth, q) ||
            !sameReceiver(mask, texDepth, maskRect, p, tag, depth, (p + q) * 0.5))
            continue;
        float3 incident = corners[i];
        light.incident += w * incident;
        total += w;
        float peak = max3(incident);
        energy += w * peak;
        moment += w * corner;
        light.gradient += w * peak * corner;
        if (reflect && peak > 0.0)
        {
            float4 paint = scene.Load(int3(int2(srcRect.xy + q * maskToSrc), 0));
            if (!matchesSceneSample(paint.a, false))
                continue;
            float3 albedo = srgbToLinear(paint.rgb);
            float value = max(max3(albedo), kMinReflectance);
            light.bounce += w * incident * karisWeight(incident) * lerp(value, albedo, kIndirectTint);
        }
    }
    float inv = rcp(max(total, kMinProbeWeight));
    light.incident *= inv;
    light.bounce *= inv * kIndirectGain;
    light.gradient = (light.gradient - moment * (energy * inv)) * inv;
    return light;
}

static const float kFloorBounceSpreadPx = 1.5;
static const float kFloorBounceDepthTol = 0.035;
static const float kFloorBounceNeutralFloor = 0.14;
static const float kFloorBouncePigmentWeight = 0.86;
static const float kFloorBounceGain = 0.40;

public float3 evalFloorBounce(Sampler2D scene, Sampler2D mask, Sampler2D radiance,
                              Sampler2D texDepth, float4 srcRect, float4 maskRect,
                              float probeSpacing, float2 p, float height, float2 maskToSrc)
{
    float2 foot = resolveSpriteFloorSupport(mask, texDepth, maskRect, spriteSupport(p, height));
    if (!inLightView(maskRect, foot))
        return float3(0.0, 0.0, 0.0);
    float supportZ = floorSupportDepth(mask, texDepth, maskRect, foot);
    float actorZ = sampleActorDepth(texDepth, maskRect, p);
    if (actorZ > 0.0 && abs(supportZ - actorZ) > actorZ * kReceiverDepthBreak)
        return float3(0.0, 0.0, 0.0);
    float3 sum = float3(0.0, 0.0, 0.0);
    float wSum = 0.0;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        float2 q = float2(
            clamp(foot.x + (i == 0 ? -kFloorBounceSpreadPx : kFloorBounceSpreadPx), 0.5,
                  maskRect.z - 0.5),
            foot.y);
        float qTag = loadMaskSurface(mask, maskRect, q).a;
        if (qTag < 253.5 / 255.0)
            continue;
        float qDepth = sampleViewDepth(texDepth, maskRect, q);
        if (supportZ > 0.0 && abs(qDepth - supportZ) > supportZ * kFloorBounceDepthTol)
            continue;
        float4 paint = scene.Load(int3(int2(srcRect.xy + q * maskToSrc), 0));
        if (!matchesSceneSample(paint.a, false))
            continue;
        float3 pigment = srgbToLinear(paint.rgb);
        float3 incident = sampleProbeLight(scene, mask, radiance, texDepth, srcRect, maskRect,
                                           probeSpacing, q, qTag, qDepth, maskToSrc, false).incident;
        sum += incident * (kFloorBounceNeutralFloor + kFloorBouncePigmentWeight * pigment) /
               (1.0 + 2.0 * max3(incident));
        wSum += 1.0;
    }
    if (wSum <= 0.0)
        return float3(0.0, 0.0, 0.0);
    float fade = 1.0 - smoothstep(0.0, 12.0, height);
    return (sum / wSum) * (kFloorBounceGain * fade);
}

public float3 evalSilhouetteRim(Sampler2D mask, float4 maskRect, float2 p, float3 incident,
                                float giGain)
{
    static const float3 kSkyRim = float3(0.020, 0.026, 0.035);
    static const float kSideRim = 0.55;
    static const float kRimResponse = 0.24;
    static const float kRimLimit = 0.045;
    bool top = loadMaskSurface(mask, maskRect, p - float2(0.0, 1.0)).a >= kRaisedCoverage;
    bool side = max(loadMaskSurface(mask, maskRect, p - float2(1.0, 0.0)).a,
                    loadMaskSurface(mask, maskRect, p + float2(1.0, 0.0)).a) >= kRaisedCoverage;
    if (!top && !side)
        return float3(0.0, 0.0, 0.0);
    return min(kSkyRim * (top ? 1.0 : kSideRim) + incident * (giGain * kRimResponse), kRimLimit);
}

float fetchShadowSample(Sampler2D gather, int2 coord, int2 gatherMax)
{
    float s = gather.Load(int3(clamp(coord, int2(0, 0), gatherMax), 0)).a;
    return s > 0.9 ? 0.0 : s;
}

public float2 shadowSampleCenter(float4 srcRect, float4 maskRect, float2 p)
{
    float2 scale = max(round(srcRect.zw / maskRect.zw), 1.0);
    return floor(p) + (floor(frac(p) * scale) + 0.5) / scale;
}

float receiverWeight(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                     float2 q, float depth, float2 slope = float2(0.0, 0.0),
                     float2 refP = float2(0.0, 0.0), bool deck = false)
{
    if (!all(bool2(inLightView(maskRect, q), supportTexel(receiverTag(mask, maskRect, q), deck))))
        return 0.0;
    if (depth <= 0.0)
        return 1.0;
    float expectedZ = depth / max(1.0 - dot(slope, q - refP), 0.25);
    float dz = abs(sampleViewDepth(texDepth, maskRect, q) - expectedZ) / max(expectedZ, 1e-4);
    return 1.0 - smoothstep(0.008, 0.024, dz);
}

float shadowTent(float2 delta)
{
    float2 w = saturate(1.0 - abs(delta));
    return w.x * w.y;
}

public float evalFilteredShadow(Sampler2D scene, Sampler2D mask, Sampler2D gather,
                                Sampler2D texDepth, float4 srcRect, float4 maskRect,
                                float2 p, float baseLuma, float2 maskToSrc, int2 gatherMax,
                                float centerShadow, float dCenter, bool deck,
                                bool modernShadows, float shadowSoftness, bool hasDepth,
                                bool hasView)
{
    float darkGate = modernShadows ? 1.0 : smoothstep(0.02, 0.08, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float soft = clamp(shadowSoftness > 0.0 ? shadowSoftness : 1.0, 0.25, 3.0);
    float invSoft2 = 1.0 / max(soft * soft, 0.0625);
    if (hasDepth && hasView && dCenter <= 0.0)
        return 0.0;
    bool upsample = srcRect.z > maskRect.z * 1.25;
    if (!upsample && centerShadow == 0.0 &&
        !coverageNearby(gather, p, float4(0.0, 0.0, maskRect.zw), false))
        return 0.0;
    float2 slope = dCenter > 0.0 ? planeGradient(texDepth, maskRect, p, dCenter, 1.0)
                                 : float2(0.0, 0.0);
    if (upsample)
    {
        p = shadowSampleCenter(srcRect, maskRect, p);
        float2 base = floor(p - 0.5) + 0.5;
        int2 b0 = int2(base);
        float s00 = fetchShadowSample(gather, b0, gatherMax);
        float s10 = fetchShadowSample(gather, b0 + int2(1, 0), gatherMax);
        float s01 = fetchShadowSample(gather, b0 + int2(0, 1), gatherMax);
        float s11 = fetchShadowSample(gather, b0 + int2(1, 1), gatherMax);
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
            float weight = receiverWeight(mask, texDepth, maskRect, q, dCenter, slope, p, deck);
            if (weight <= 0.0)
                continue;
            float2 spDelta = q - p;
            float kernel = shadowTent(spDelta);
            if (dCenter <= 0.0)
            {
                float dl = luma709(sampleSceneColorAt(scene, srcRect, q, maskToSrc)) - baseLuma;
                kernel = exp2(dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2);
            }
            float w = kernel * weight;
            sum += samples[i] * w;
            wSum += w;
        }
        float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
        return raw * darkGate;
    }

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
            float weight = receiverWeight(mask, texDepth, maskRect, q, dCenter, slope, center, deck);
            if (weight <= 0.0)
                continue;
            float exponent = dot(off, off) * kSpatialLog2;
            if (dCenter <= 0.0 && (dx != 0 || dy != 0))
            {
                float qLuma = luma709(sampleSceneColorAt(scene, srcRect, q, maskToSrc));
                float dl = qLuma - baseLuma;
                exponent += (dl * dl) * kLumaLog2;
            }
            float w = exp2(exponent) * weight;
            sum += fetchShadowSample(gather, int2(q), gatherMax) * w;
            wSum += w;
        }
    }
    float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
    return raw * darkGate;
}

float3 receiverKernel(float d)
{
    float2 w = float2(0.5 - d, 0.5 + d);
    w *= 0.5 * w;
    return float3(w.x, 1.0 - w.x - w.y, w.y);
}

public float2 receiverPosition(float4 maskRect, float2 p)
{
    return p + (maskRect.xy - floor(maskRect.xy + 0.5));
}

public void reconstructShadows(Sampler2D mask, Sampler2D gather, Sampler2D texDepth,
                               Sampler2D texLightVis, float4 maskRect, float2 p, int2 hi, float z,
                               bool deck, float focal, bool useVis, inout float shadow,
                               inout float4 visibility)
{
    float2 at = receiverPosition(maskRect, p);
    int2 cell = clamp(int2(at), int2(0, 0), hi);
    float2 center = float2(cell) + 0.5;
    if (!useVis && shadow == 0.0 &&
        !coverageNearby(gather, center, float4(0.0, 0.0, maskRect.zw), false))
        return;
    float2 phase = clamp(at - center, -0.5, 0.5);
    float3 wx = receiverKernel(phase.x);
    float3 wy = receiverKernel(phase.y);
    float2 slope = planeGradient(texDepth, maskRect, center, z);
    float4 edge;
    static const int2 axes[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [unroll]
    for (int i = 0; i < 4; ++i)
        edge[i] = receiverWeight(mask, texDepth, maskRect, center + float2(axes[i]), z, slope,
                                 center, deck);

    float sum = 0.0;
    float4 vis = float4(0.0, 0.0, 0.0, 0.0);
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 atCell = cell + int2(x, y);
            float across = edge[int(x > 0)];
            float along = edge[2 + int(y > 0)];
            float w = wx[x + 1] * wy[y + 1];
            if (x != 0 && y != 0)
                w *= max(across, along) *
                     receiverWeight(mask, texDepth, maskRect, center + float2(float(x), float(y)),
                                    z, slope, center, deck);
            else if (x != 0 || y != 0)
                w *= x != 0 ? across : along;
            float tap = gather.Load(int3(clamp(atCell, int2(0, 0), hi), 0)).a;
            w *= float(tap <= 0.9);
            sum += tap * w;
            if (useVis)
                vis += texLightVis.Load(int3(clamp(atCell, int2(0, 0), hi), 0)) * w;
            weight += w;
        }
    }
    if (weight > 1e-4)
    {
        shadow = !deck || deckReceiver(slope, focal) ? sum / weight : 0.0;
        if (useVis)
            visibility = vis / weight;
    }
}

public float evalFootContactShadow(Sampler2D mask, Sampler2D texDepth, float4 srcRect,
                                   float4 maskRect, float2 p, float luma, float strength,
                                   bool modernShadows, bool hasDepth, bool hasView, float focal,
                                   bool isWorldMap)
{
    p = shadowSampleCenter(srcRect, maskRect, p);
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
        float m = loadMaskSurface(mask, maskRect, p + cTaps[i]).a;
        if (m >= 0.1 && m < 0.9)
        {
            float contact = 1.0;
            if (modernShadows)
            {
                float distance =
                    p.y - spriteFootRow(p.y + cTaps[i].y, decodeLegacyPositiveActorHeight(m));
                contact = smoothstep(-1.0, 0.25, distance) * (1.0 - smoothstep(0.5, 4.5, distance));
            }
            float weight = cWeights[i] * contact;
            if (weight > nearest)
            {
                caster = p + cTaps[i];
                support = spriteSupport(caster, decodeLegacyPositiveActorHeight(m));
                nearest = weight;
            }
            footOcc += weight;
        }
    }
    if (footOcc <= 0.0)
        return 0.0;
    float depthWeight = lightViewFade(maskRect, support, 3.0);
    if (hasDepth && hasView)
        depthWeight = floorVisibility(mask, texDepth, maskRect, p,
                                      sampleViewDepth(texDepth, maskRect, p), support, focal,
                                      sampleActorDepth(texDepth, maskRect, caster),
                                      decodeLegacyStanceOffset(loadMaskSurface(mask, maskRect, caster).a));
    if (isWorldMap)
        strength *= 0.58;
    float lumaGate = modernShadows ? 1.0 : smoothstep(0.03, 0.14, luma);
    return clamp(footOcc * 0.38 * strength * depthWeight * lumaGate, 0.0, 0.38);
}
