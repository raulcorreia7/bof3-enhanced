module shadow_trace;

import color_space;
import depth_normals;
import scene_surface;
import shader_noise;

// Pure engine-core shadow projection, 1-ray boot-toe/raised-prop contact,
// compute-backed 1-tap sole contact, depth raymarching, and emitter volumetrics.
// Zero global bindings; dead !projectedActors 66-tap PCSS multi-ray fan removed.

public struct ShadowTraceParams
{
    public float4 srcRect;
    public float4 maskRect;
    public float4 params;
    public float4 extra;
    public float4 modParams;
    public float4 shadowParams;
    public float4 shadowMapParams;
    public float4 domLightParams;
    public float4 volume;
    public float4 viewParams;
    public float4 keyDirRadius;
    public float4 traceParams;
    public float4 localPosZR[3];
    public float4 localParams[3];
    public float3 groundAxis;
    public bool details;
    public bool modernShadows;
    public bool modernLighting;
};

static const float2 kIndoorDefaultDir = float2(0.32, 0.46);
static const float2 kIndoorDefaultSpriteCast = float2(0.40, 0.52);
static const float kIndoorShadowLenMin = 0.84;
static const float kIndoorShadowLenMax = 1.05;
static const float kIndoorAmbientSoftnessBoost = 1.38;
static const float kUmbraMinDepthFrac = 0.90;
static const float kRoomKeyLiftPx = 14.0;
static const int kRoomKeyGroups = 4;

public bool shadowHasKey(ShadowTraceParams cfg)
{
    return !cfg.modernShadows || any(cfg.keyDirRadius.xyz != 0.0);
}

float3 radianceAt(Sampler2D radiance, float probeSpacing, float2 p, float2 radMax, float2 invRadSize)
{
    float2 probe = clamp(p / probeSpacing, float2(0.5, 0.5), radMax);
    return radiance.SampleLevel(probe * invRadSize, 0.0).rgb;
}

float radianceEnergy(Sampler2D radiance, float probeSpacing, float2 p, float2 radMax,
                     float2 invRadSize)
{
    return max3(radianceAt(radiance, probeSpacing, p, radMax, invRadSize));
}

float2 awayFromEmitter(ShadowTraceParams cfg, float2 p, float3 delta)
{
    if (any(cfg.groundAxis != 0.0))
    {
        float3 away = cfg.groundAxis * dot(cfg.groundAxis, delta) - delta;
        return away.xy - (p - cfg.viewParams.xy) * (away.z / cfg.viewParams.z);
    }
    return float2(-delta.x, 0.55 * delta.z - 0.38 * delta.y);
}

float roomKeyWeight(ShadowTraceParams cfg, float2 toLamp, float range2, float spell)
{
    if (shadowHasKey(cfg) || spell > 0.5 || cfg.domLightParams.z > 0.5 || cfg.traceParams.y < 1.0)
        return 0.0;
    float reach = min(cfg.traceParams.y * float(4 * kRoomKeyGroups), 152.0);
    float d = max(abs(toLamp.x), abs(toLamp.y) + kRoomKeyLiftPx) / reach;
    float elevation = 1.0 - smoothstep(-kRoomKeyLiftPx, 0.0, toLamp.y);
    return elevation * (0.50 / (1.0 + 0.06 * range2)) * (1.0 - smoothstep(8.0, 16.0, range2)) *
           (1.0 - smoothstep(0.80, 1.0, d));
}

float localShadowDirection(ShadowTraceParams cfg, float2 p, float z, inout float2 dir,
                           inout float3 cast, float3 blocked, float day, out float strength)
{
    strength = 0.0;
    if (cfg.traceParams.x < 0.5 || cfg.viewParams.w <= 0.5 || z <= 0.0)
        return 0.0;
    float2 sum = float2(0.0, 0.0);
    float4 projection = float4(0.0);
    float rise = length(cfg.groundAxis.xy -
                        (p - cfg.viewParams.xy) * cfg.groundAxis.z / cfg.viewParams.z);
    float power = 0.0;
    float directedPower = 0.0;
    int count = min(int(cfg.traceParams.x + 0.5), 3);
    for (int i = 0; i < count; ++i)
    {
        float4 light = cfg.localPosZR[i];
        if (light.z <= 0.0 || light.w <= 0.0 || cfg.localParams[i].x <= 0.0)
            continue;
        float3 delta = toLocalLight(p, z, light, cfg.viewParams);
        float range2 = dot(delta, delta) / (light.w * light.w);
        float falloff = saturate(1.0 - range2);
        float room = roomKeyWeight(cfg, light.xy - p, range2, cfg.localParams[i].z);
        float response = max(falloff * falloff, room);
        float w = saturate(cfg.localParams[i].x) * response * (1.0 - blocked[i]);
        float2 away = awayFromEmitter(cfg, p, delta);
        float radius = max(8.0, light.w * 0.22);
        float2 heading = away * rsqrt(dot(away, away) + radius * radius);
        sum += heading * w;
        // Delta is in pixels at the emitter. Convert the inverse height to
        // pixels at the feet. Low wicks and indirect light retain a broad cast.
        float elevation = -dot(cfg.groundAxis, delta) * rise;
        float direct = smoothstep(8.0, 28.0, elevation) * smoothstep(0.0, 0.28, falloff);
        float3 slope = float3(away, z / light.z) / max(elevation, 1.0);
        projection += float4(slope, 1.0) * (w * direct);
        directedPower += length(heading) * w;
        power += w;
    }
    float2 local = sum / max(power, 0.001);
    float influence = saturate(power) * (cfg.volume.w > 0.5 ? 0.2 : 1.0);
    float blend = shadowHasKey(cfg) ? lerp(0.82, 0.12, day) * influence
                                    : smoothstep(0.0, 0.2, influence);
    if (count > 1 && power > 0.0)
    {
        float bias = 0.04 * power;
        float coherence = (length(sum) + bias) / (directedPower + bias);
        blend *= smoothstep(0.0, 0.55, coherence);
    }
    local.y += (1.0 - smoothstep(0.0, 0.42, dot(local, local))) * 0.48;
    dir = lerp(dir, local, blend);
    cast.xy = lerp(cast.xy, local * float2(0.58, 0.66), blend);
    if (projection.w > 0.0)
    {
        float3 slope = projection.xyz / projection.w;
        slope.xy /= max(length(slope.xy), 1.0);
        cast = lerp(cast, slope, blend * projection.w / power);
    }
    strength = min(blend, influence);
    return blend;
}

float coneSteering(ShadowTraceParams cfg, Sampler2D radiance, Sampler2D cones,
                   float2 p, inout float2 dir, inout float3 cast, float scale)
{
    float2 coneSize = float2(texSize2D(cones));
    float2 radSize = float2(texSize2D(radiance));
    if (coneSize.y >= radSize.y)
        return 0.0;

    float2 logicalSize = ceil(cfg.maskRect.zw / cfg.params.x);
    float incident = radianceEnergy(radiance, cfg.params.x, p, logicalSize - 0.5, 1.0 / radSize);
    bool key = shadowHasKey(cfg);
    float low = key ? 0.00015 : 0.00003;
    if (incident <= low)
        return 0.0;
    float2 grid = ceil(logicalSize * 0.5);
    float2 uv = p / (2.0 * cfg.params.x);
    float aperture = key ? 0.0 : 1.0 - smoothstep(0.002, 0.012, incident);
    float spread = key ? 0.0 : -2.5 / cfg.params.x;
    static const float2 axes[4] = {
        float2(0.92387953, 0.38268343), float2(0.38268343, 0.92387953),
        float2(-0.38268343, 0.92387953), float2(-0.92387953, 0.38268343)
    };
    float2 invSize = 1.0 / coneSize;
    float2 moment = float2(0.0, 0.0);
    float total = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 delta = axes[i] * spread;
        float2 forwardUv = clamp(uv + delta, 0.5, grid - 0.5) + float2(grid.x * float(i), 0.0);
        float2 oppositeUv = clamp(uv - delta, 0.5, grid - 0.5) + float2(grid.x * float(i + 4), 0.0);
        float a = max3(cones.SampleLevel(forwardUv * invSize, 0.0).rgb);
        float b = max3(cones.SampleLevel(oppositeUv * invSize, 0.0).rgb);
        if (aperture > 0.0)
        {
            float2 outer = axes[i] * (8.0 / cfg.params.x);
            float2 left = clamp(uv + outer, 0.5, grid - 0.5) + float2(grid.x * float(i), 0.0);
            float2 right = clamp(uv - outer, 0.5, grid - 0.5) + float2(grid.x * float(i + 4), 0.0);
            float2 local = float2(a, b);
            float2 distant = float2(max3(cones.SampleLevel(left * invSize, 0.0).rgb),
                                    max3(cones.SampleLevel(right * invSize, 0.0).rgb));
            float2 transport = sqrt(local * distant);
            float2 pair = lerp(local, sqrt(transport * distant), aperture);
            a = pair.x;
            b = pair.y;
        }
        moment += axes[i] * (a - b);
        total += a + b;
    }
    float confidence = smoothstep(0.10, 0.55, length(moment) / (total + (key ? 0.006 : 0.001)));
    float transport = smoothstep(0.06, key ? 0.46 : 0.25, 8.0 * incident / max(total, 1e-5));
    float weight = scale * confidence * transport * smoothstep(low, key ? 0.0025 : 0.0002, incident);
    float2 away = -moment * float2(1.0, 0.65);
    away *= rsqrt(max(dot(away, away), 1e-8));
    weight *= smoothstep(-0.15, 0.45, away.y);
    dir = lerp(dir, away, weight);
    cast = lerp(cast, float3(away * float2(0.58, 0.66), 0.0), weight);
    return weight;
}

public float2 evalShadowDirection(ShadowTraceParams cfg, Sampler2D radiance, Sampler2D cones,
                                  float2 p, float z, int flags, bool projectedActors,
                                  float3 blocked, out float strength, out float shadowLen,
                                  out float3 spriteCast)
{
    bool longShadow = (flags & 1) != 0;
    bool map = cfg.volume.w > 0.5;
    bool sun = shadowHasKey(cfg);
    float yaw = cfg.extra.y;
    shadowLen = longShadow ? 1.05 : 0.72;
    float2 worldDir = float2(0.92, 0.10);
    if ((sun || !cfg.modernShadows) && (cfg.modParams.w > 0.5 || cfg.extra.x >= 0.0))
    {
        float sunAz = cfg.modParams.w > 0.5 ? cfg.modParams.z : cfg.extra.x * kTwoPi;
        float sunAlt = sin(sunAz);
        worldDir = float2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= lerp(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    float cy = cos(yaw);
    float sy = sin(yaw);
    float2 dir = sun ? float2(worldDir.x * cy - worldDir.y * sy,
                              (worldDir.x * sy + worldDir.y * cy) * 0.64)
                     : kIndoorDefaultDir;
    spriteCast = float3(sun ? float2(dir.x * 0.60, 0.54 * abs(dir.x) + dir.y * 0.87)
                            : kIndoorDefaultSpriteCast, 0.0);
    float day = sun ? 1.0 : 0.0;
    if (sun && cfg.extra.x >= 0.0 && cfg.modParams.w <= 0.5)
        day = smoothstep(-0.42, 0.46, sin(cfg.extra.x * kTwoPi));
    strength = 0.0;
    if (cfg.modernShadows)
    {
        float blend = localShadowDirection(cfg, p, z, dir, spriteCast, blocked, day, strength);
        float coneWeight = (1.0 - day) * (1.0 - blend) * 0.85;
        if (!map && cfg.domLightParams.z < 0.5 && cfg.params.x > 0.0 && coneWeight > 0.0)
            strength = max(strength, coneSteering(cfg, radiance, cones, p, dir, spriteCast, coneWeight));
    }
    if (!sun)
        shadowLen *= lerp(kIndoorShadowLenMin, kIndoorShadowLenMax, strength);
    if (map)
        shadowLen *= 0.56;
    spriteCast.xy *= shadowLen;
    if (!projectedActors && !map && sun && cfg.params.x > 0.0 && cfg.domLightParams.z < 0.5)
    {
        float2 radMax = ceil(cfg.maskRect.zw / cfg.params.x) - 0.5;
        float2 invRadSize = 1.0 / float2(texSize2D(radiance));
        float2 dxNear = float2(6.0, 0.0);
        float2 dyNear = float2(0.0, 6.0);
        float2 dxFar = float2(14.0, 0.0);
        float2 dyFar = float2(0.0, 12.0);
        float2 gNear = float2(
            radianceEnergy(radiance, cfg.params.x, p - dxNear, radMax, invRadSize) -
                radianceEnergy(radiance, cfg.params.x, p + dxNear, radMax, invRadSize),
            radianceEnergy(radiance, cfg.params.x, p - dyNear, radMax, invRadSize) -
                radianceEnergy(radiance, cfg.params.x, p + dyNear, radMax, invRadSize));
        float2 gFar = float2(
            radianceEnergy(radiance, cfg.params.x, p - dxFar, radMax, invRadSize) -
                radianceEnergy(radiance, cfg.params.x, p + dxFar, radMax, invRadSize),
            radianceEnergy(radiance, cfg.params.x, p - dyFar, radMax, invRadSize) -
                radianceEnergy(radiance, cfg.params.x, p + dyFar, radMax, invRadSize));
        float2 gradient = gNear * 0.60 + gFar * 0.40;
        float contrast = length(gradient);
        float2 localDir = gradient / max(contrast, 1e-4);
        localDir.y *= 0.55;
        dir = lerp(dir, localDir, smoothstep(0.0015, 0.025, contrast) * 0.75);
    }
    return dir;
}

float4 footprintWeights(float2 f)
{
    return float4(1.0 - f.x, f.x, f.x, 1.0 - f.x) *
           float4(f.y, f.y, 1.0 - f.y, 1.0 - f.y);
}

float4 poseFootprint(float4 tags, float top, float foot)
{
    float4 h = float4(decodeLegacyPositiveActorHeight(tags.x),
                      decodeLegacyPositiveActorHeight(tags.y),
                      decodeLegacyPositiveActorHeight(tags.z),
                      decodeLegacyPositiveActorHeight(tags.w));
    float4 rows = top + float4(2.0, 2.0, 1.0, 1.0) + floor(h);
    float4 match = 1.0 - smoothstep(2.0, 5.0, abs(rows - foot));
    return select((tags >= 0.1) & (tags < 0.9), match, 0.0);
}

float casterCoverage(Sampler2D mask, float4 maskRect, float2 q, float foot)
{
    if (!inLightView(maskRect, q))
        return 0.0;
    float2 at = q - 0.5;
    float2 corner = floor(at) + 1.0;
    float2 uv = (floor(maskRect.xy + 0.5) + corner) / float2(texSize2D(mask));
    float4 tags = gatherChannel(mask, uv, 3);
    float4 weights = footprintWeights(frac(at));
    return dot(weights, poseFootprint(tags, corner.y - 1.0, foot)) * lightViewFade(maskRect, q, 3.0);
}

float floorContinuity(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                      float2 p, float receiverZ, float2 support, float2 caster)
{
    if (cfg.shadowMapParams.y > 0.5 && (cfg.viewParams.w > 0.5 || receiverZ > 0.0))
    {
        return floorVisibility(mask, texDepth, cfg.maskRect, p, receiverZ, support,
                               cfg.shadowMapParams.x, sampleActorDepth(texDepth, cfg.maskRect, caster),
                               decodeLegacyStanceOffset(loadMaskSurface(mask, cfg.maskRect, caster).a));
    }
    return lightViewFade(cfg.maskRect, support, 3.0);
}

// Compute-backed 1-tap soleContact() replacing the 80-gather / 40-VGPR search loop.
// Preserves exact floorContinuity() and boss below-anchor stance shadows.
public float evalSoleContact(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                             Sampler2D texSoleContact, float2 p, float receiverZ)
{
    int2 scSize = texSize2D(texSoleContact);
    if (scSize.x <= 1 || scSize.y <= 1)
        return 0.0;
    int2 px = clamp(int2(floor(p)), int2(0, 0), scSize - int2(1, 1));
    float4 cand = texSoleContact.Load(int3(px, 0));
    if (cand.w <= 0.5)
        return 0.0;
    float h = fmod(cand.w, 8.0) - 1.0;
    float belowAnchor = floor(cand.w / 8.0);
    float2 extent = float2(10.0, shadowHasKey(cfg) ? 4.0 : 6.0);
    float2 d = (p - cand.xy) / extent;
    float a = saturate(1.0 - dot(d, d));
    float best = a * a * a * (1.0 - smoothstep(1.0, 5.0, h));
    if (best <= 0.0)
        return 0.0;
    if (cfg.shadowMapParams.y > 0.5 && (cfg.viewParams.w > 0.5 || receiverZ > 0.0))
    {
        return best * floorVisibility(mask, texDepth, cfg.maskRect, p, receiverZ, cand.xy,
                                      cfg.shadowMapParams.x, cand.z, belowAnchor);
    }
    return best * lightViewFade(cfg.maskRect, cand.xy, 3.0);
}

float filteredSilhouette(ShadowTraceParams cfg, Sampler2D mask, float2 q, float foot, float height,
                         float2 axis, float castMag, float reach, float lightStrength)
{
    float softness = clamp(cfg.shadowParams.y > 0.0 ? cfg.shadowParams.y : 1.0, 0.25, 3.0);
    if (!shadowHasKey(cfg))
        softness *= lerp(kIndoorAmbientSoftnessBoost, 1.0, clamp(lightStrength, 0.0, 1.0));
    float radius = min(0.30 + height * (0.018 * softness), 1.55);
    float2 across = float2(radius, 0.0);
    float2 along = axis * (radius * 0.68 / max(castMag, 0.25));
    float cover = casterCoverage(mask, cfg.maskRect, q, foot) * 0.36;
    cover += 0.16 * (casterCoverage(mask, cfg.maskRect, q + along, foot) +
                     casterCoverage(mask, cfg.maskRect, q - along, foot) +
                     casterCoverage(mask, cfg.maskRect, q + across, foot) +
                     casterCoverage(mask, cfg.maskRect, q - across, foot));
    float falloff = (1.0 - 0.24 * smoothstep(3.0, min(reach, 60.0), height)) *
                    (1.0 - smoothstep(0.84 * reach, reach, height));
    return cover * falloff * smoothstep(0.012, 0.10, castMag);
}

float evalProjectedCandidate(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth, float2 p,
                             float2 axis, float castMag, float inverse, float confidence,
                             float reach, float receiverZ, float lightStrength, float foot,
                             float bestH, float2 caster)
{
    if (foot < 0.0)
        return 0.0;
    float height = lerp(bestH, 0.0, confidence) + (p.y - foot) * inverse;
    if (height < 0.0 || height >= reach)
        return 0.0;
    float2 q = p - axis * height;
    float tag = loadMaskSurface(mask, cfg.maskRect, caster).a;
    float2 support = spriteSupport(float2(q.x, caster.y), decodeLegacyPositiveActorHeight(tag));
    float visibility = floorContinuity(cfg, mask, texDepth, p, receiverZ, support, caster);
    if (visibility <= 0.0)
        return 0.0;
    return visibility * filteredSilhouette(cfg, mask, q, foot, height, axis, castMag, reach,
                                            lightStrength);
}

float determinant2(float2 a, float2 b)
{
    return a.x * b.y - a.y * b.x;
}

// A billboard's two screen axes become two ground tangents. Keeping its
// width horizontal makes a side-lit pose singular as cast.y crosses zero.
public float evalFieldCaster(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                             float2 p, float receiverZ, float4 pose, float2 extent, float3 projection,
                             float strength)
{
    float2 cast = projection.xy;
    float3 eye = float3((pose.xy - cfg.viewParams.xy) / cfg.viewParams.z, 1.0);
    float facing = dot(cfg.groundAxis, eye);
    if (abs(facing) < 0.05 || dot(cast, cast) < 0.000144)
        return 0.0;
    float3 forward = float3(cast, 0.0) - eye * (dot(cfg.groundAxis.xy, cast) / facing);
    float3 side = normalize(cross(forward, cfg.groundAxis));
    float2 across = side.xy - eye.xy * side.z;
    float det = determinant2(across, cast);
    // Project the receiver back onto the support's depth plane. Removing
    // the height component in world space would fold raised lips onto it.
    float2 offset = (p - pose.xy) * (receiverZ / pose.z);
    float height = determinant2(across, offset) / det;
    float width = determinant2(offset, cast) / det;
    // Inverse point-light projection. Cap enlargement at two for sprites
    // reaching the emitter plane, where the pinhole projection diverges.
    float scale = 1.0 + saturate(height * projection.z);
    height /= scale;
    width /= scale;
    float reach = kLegacyMaxActorHeight + 1.0;
    if (height < 0.0 || height >= reach || abs(width) > extent.x || height > extent.y)
        return 0.0;
    float2 q = pose.xy + float2(width, -height);
    float coverage = filteredSilhouette(cfg, mask, q, pose.y, height, float2(0.0, 1.0),
                                        length(cast), reach, strength);
    if (coverage <= 0.0 || cfg.shadowMapParams.y <= 0.5)
        return coverage;
    float2 foot = floor(pose.xy + float2(0.0, 0.5)) + 0.5;
    return coverage * floorVisibility(mask, texDepth, cfg.maskRect, p, receiverZ, foot,
                                      cfg.shadowMapParams.x, pose.z);
}

public float evalProjectedSprite(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                                 float2 p, float2 cast, float receiverZ, float lightStrength)
{
    float castMag = length(cast);
    if (castMag < 0.012)
        return 0.0;
    float vertical = abs(cast.y);
    float regularizer = 0.20 * (1.0 - smoothstep(0.0, 0.40, vertical));
    float inverse = cast.y / (cast.y * cast.y + regularizer * regularizer);
    float confidence = cast.y * inverse;
    float2 axis = float2(cast.x, 1.0 + cast.y);
    float reach = cfg.volume.w > 0.5 ? 24.0 : kLegacyMaxActorHeight + 1.0;
    float stride = 4.0 / max(max(abs(axis.x), axis.y), 0.25);
    int steps = int(ceil(reach / stride));
    float maxErr = lerp(0.65, vertical, confidence) * stride + 1.0;
    float best = maxErr;
    float foot = -1.0;
    float2 caster = p;
    float bestH = -1.0;
    float best2 = maxErr;
    float foot2 = -1.0;
    float2 caster2 = p;
    float bestH2 = -1.0;
    float2 invMask = 1.0 / float2(texSize2D(mask));
    for (int i = 0; i < steps; ++i)
    {
        float h0 = (float(i) + 0.25) * stride;
        float2 q0 = p - axis * h0;
        if (!inLightView(cfg.maskRect, q0))
            break;
        [unroll]
        for (int j = 0; j < 2; ++j)
        {
            float h = h0 + float(j) * (0.5 * stride);
            float2 q = p - axis * h;
            if (!inLightView(cfg.maskRect, q))
                continue;
            float2 corner = clamp(floor(q + 0.5), 1.0, cfg.maskRect.zw - 1.0);
            float4 tags = gatherChannel(mask, (floor(cfg.maskRect.xy + 0.5) + corner) * invMask, 3);
            if (all(tags >= 0.9))
                continue;
            float4 hits = select(tags < 0.9, tags, 0.0);
            float lower = max(hits.x, hits.y);
            float upper = max(hits.z, hits.w);
            if (lower >= 0.1)
            {
                float sh = decodeLegacyPositiveActorHeight(lower);
                float row = spriteFootRow(corner.y, sh);
                float error = lerp(abs(sh - h) * 0.5 + abs(p.y - cast.y * sh - row),
                                   abs(p.y - cast.y * h - row), confidence);
                float2 candCaster = corner + float2(hits.x >= hits.y ? -0.5 : 0.5, 0.5);
                if (error < best)
                {
                    if (foot >= 0.0 && abs(row - foot) >= 3.0 && best < best2)
                    {
                        best2 = best;
                        foot2 = foot;
                        bestH2 = bestH;
                        caster2 = caster;
                    }
                    caster = candCaster;
                    foot = row;
                    best = error;
                    bestH = sh;
                }
                else if (error < best2 && abs(row - foot) >= 3.0)
                {
                    caster2 = candCaster;
                    foot2 = row;
                    best2 = error;
                    bestH2 = sh;
                }
            }
            if (upper >= 0.1)
            {
                float sh = decodeLegacyPositiveActorHeight(upper);
                float row = spriteFootRow(corner.y, sh) - 1.0;
                float error = lerp(abs(sh - h) * 0.5 + abs(p.y - cast.y * sh - row),
                                   abs(p.y - cast.y * h - row), confidence);
                float2 candCaster = corner + float2(hits.w >= hits.z ? -0.5 : 0.5, -0.5);
                if (error < best)
                {
                    if (foot >= 0.0 && abs(row - foot) >= 3.0 && best < best2)
                    {
                        best2 = best;
                        foot2 = foot;
                        bestH2 = bestH;
                        caster2 = caster;
                    }
                    foot = row;
                    best = error;
                    bestH = sh;
                    caster = candCaster;
                }
                else if (error < best2 && abs(row - foot) >= 3.0)
                {
                    foot2 = row;
                    best2 = error;
                    bestH2 = sh;
                    caster2 = candCaster;
                }
            }
        }
        float earlyStop = lerp(0.50, vertical, confidence) * stride * 0.25;
        if (best <= earlyStop && foot2 >= 0.0 && best2 <= earlyStop)
            break;
    }
    float cov1 = evalProjectedCandidate(cfg, mask, texDepth, p, axis, castMag, inverse, confidence,
                                        reach, receiverZ, lightStrength, foot, bestH, caster);
    float cov2 = evalProjectedCandidate(cfg, mask, texDepth, p, axis, castMag, inverse, confidence,
                                        reach, receiverZ, lightStrength, foot2, bestH2, caster2);
    return max(cov1, cov2);
}

// Keep 1-ray 8-tap boot-toe (hit.x) and raised-prop relief (hit.y).
bool contactFootprint(Sampler2D mask, float4 maskRect, float2 q, float h, float progress,
                      float falloff, bool projectedActors, inout float2 support,
                      inout float2 caster, inout float strongest, inout float rayCov,
                      inout float rayRel)
{
    if (!inLightView(maskRect, q))
        return false;
    float2 at = q - 0.5;
    float2 corner = floor(at) + 1.0;
    float2 uv = (floor(maskRect.xy + 0.5) + corner) / float2(texSize2D(mask));
    float4 tags = gatherChannel(mask, uv, 3);
    if (all(tags >= 0.98))
        return true;
    if (any(tags < 0.1))
        return false;
    float4 w = footprintWeights(frac(at));
    float4 raised = select((tags > 0.9) & (tags < 0.98), 1.0, 0.0);
    rayRel += dot(w, raised) * max(0.0, 1.0 - progress * 1.15);
    if ((projectedActors && h >= 9.0) || all(tags > 0.9))
        return true;

    float4 heights = floor(float4(decodeLegacyPositiveActorHeight(tags.x),
                                  decodeLegacyPositiveActorHeight(tags.y),
                                  decodeLegacyPositiveActorHeight(tags.z),
                                  decodeLegacyPositiveActorHeight(tags.w))) + 0.5;
    float4 band = 1.0 - smoothstep(0.55 + progress, 2.4 + 2.4 * progress, abs(heights - h));
    float4 amount = select(tags <= 0.9, w * band, 0.0);
    float toeFade = projectedActors ? (1.0 - smoothstep(3.0, 9.0, h)) : 1.0;
    float v = dot(amount, 1.0) * falloff * toeFade;
    if (v > strongest)
    {
        int south = amount.x > amount.y ? 0 : 1;
        int north = amount.w > amount.z ? 3 : 2;
        int i = amount[south] > amount[north] ? south : north;
        caster = corner + float2((i == 0 || i == 3) ? -0.5 : 0.5, i < 2 ? 0.5 : -0.5);
        support = spriteSupport(caster, heights[i]);
        strongest = v;
    }
    rayCov += v;
    return true;
}

// Unified 1-ray contact kernel: X holds boot-toe coverage, Y holds raised-prop relief.
public float2 evalContactShadow(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                                float2 p, float receiverZ, int flags, float2 baseDir,
                                float strength, float shadowLen, int budget, bool projectedActors)
{
    bool longShadow = (flags & 1) != 0;
    bool map = cfg.volume.w > 0.5;
    bool shortCast = map || !shadowHasKey(cfg);
    int taps = shortCast ? 6 : (projectedActors ? 8 : (longShadow ? 22 : 12));
    int steps = budget > 0 ? min(taps, budget) : taps;
    float stride = float(taps) / float(steps);
    taps = steps;
    float invTaps = 1.0 / float(taps);
    float stepStride = (shortCast ? 0.85 : (longShadow ? 1.35 : 1.05)) * stride;
    float strongest = 0.0;
    float2 support = p;
    float2 caster = p;
    float rayCov = 0.0;
    float rayRel = 0.0;

    for (int i = 1; i <= taps; ++i)
    {
        float fracH = float(i) * invTaps;
        float h = max(0.35, (float(i) - 0.5) * stepStride);
        float2 slope = float2(baseDir.x * shadowLen, max(0.32, 1.0 + baseDir.y * shadowLen));
        float2 q = p - slope * h;
        float falloff = (1.0 - fracH) * lightViewFade(cfg.maskRect, q, 3.0);
        if (!contactFootprint(mask, cfg.maskRect, q, h, fracH, falloff, projectedActors, support,
                              caster, strongest, rayCov, rayRel))
            break;
    }

    float density = longShadow ? 0.56 : 0.42;
    float silhouette = smoothstep(0.0, shortCast ? 1.7 : 2.8, rayCov);
    if (silhouette > 0.0)
        silhouette *= floorContinuity(cfg, mask, texDepth, p, receiverZ, support, caster);
    if (!shadowHasKey(cfg))
        density = 0.24;
    return (density + 0.08 * strength) * float2(silhouette, 0.55 * smoothstep(0.0, 3.2, rayRel));
}

public bool isWaveSurface(float tag, float3 paint)
{
    return tag > 254.5 / 255.0 && evalWaterMaskSimple(paint) > 0.02;
}

bool isWaveBlocker(ShadowTraceParams cfg, Sampler2D scene, float2 p, float tag)
{
    float2 maskToSrc = cfg.srcRect.zw / max(cfg.maskRect.zw, float2(1.0, 1.0));
    return inLightView(cfg.maskRect, p) &&
           isWaveSurface(tag, sampleSceneColorAt(scene, cfg.srcRect, floor(p) + 0.5, maskToSrc));
}

public float evalRaymarchUmbra(ShadowTraceParams cfg, Sampler2D scene, Sampler2D mask,
                               Sampler2D texDepth, float2 p, float centerDepth, float2 baseDir,
                               float shadowLen, int budget, bool projectedActors, bool water)
{
    float2 dirStep = -baseDir * rsqrt(max(dot(baseDir, baseDir), 1e-8));
    bool hasDepth = cfg.shadowMapParams.y > 0.5 && centerDepth > 0.0;
    int steps = budget > 0 ? min(budget, 12) : 12;
    float invSteps = 1.0 / float(steps);
    float occ = 0.0;
    for (int c = 0; c < 2; ++c)
    {
        float ang = c == 0 ? -0.22 : 0.22;
        float cs = cos(ang);
        float sn = sin(ang);
        float2 cdir = float2(dirStep.x * cs - dirStep.y * sn, dirStep.x * sn + dirStep.y * cs);
        float coneOcc = 0.0;
        for (int i = 1; i <= steps; ++i)
        {
            float dist = float(i) * invSteps * 18.6 * max(shadowLen, 0.55);
            float2 q = p + cdir * dist;
            float tag = loadMaskSurface(mask, cfg.maskRect, q).a;
            if (tag < 0.1)
                break;
            bool hit = (tag > 0.9 && tag < 0.98) ||
                       (tag <= 0.9 && !projectedActors &&
                        decodeLegacyPositiveActorHeight(tag) <= dist * 1.7 + 3.0);
            if (!hit && hasDepth)
            {
                float dS = sampleViewDepth(texDepth, cfg.maskRect, q);
                if (dS > 0.0 && dS < centerDepth * (1.0 - 0.010) &&
                    dS > centerDepth * kUmbraMinDepthFrac &&
                    !(water && isWaveBlocker(cfg, scene, q, tag)))
                    hit = true;
            }
            if (hit)
                coneOcc += (1.0 - float(i) * invSteps) * lightViewFade(cfg.maskRect, q, 3.0);
        }
        occ += coneOcc * invSteps;
    }
    return clamp(occ * 0.28 * 0.55, 0.0, 0.30);
}

float shadowBlocker(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth, float2 q, float tag,
                    float rayZ, float pixelZ, float thickness, float receiverFoot, float receiverZ,
                    float planeInvZ, inout int budget)
{
    if (int(tag * 255.0 + 0.5) == 253)
        return 0.0;
    if (tag < 0.9)
    {
        float height = decodeLegacyPositiveActorHeight(tag);
        float2 center = q + (0.5 - frac(q + cfg.maskRect.xy));
        float support = sampleActorDepth(texDepth, cfg.maskRect, center);
        if (support > 0.0 ? support == receiverZ : abs(center.y + height - receiverFoot) < 1.5)
            return 0.0;
        if (support <= 0.0)
            support = floorSupportDepth(
                mask, texDepth, cfg.maskRect,
                resolveSpriteFloorSupport(mask, texDepth, cfg.maskRect,
                                          spriteSupport(center, height)));
        if (support <= 0.0)
            return 0.0;
        float delta = abs(rayZ - support);
        return (1.0 - smoothstep(2.0 * pixelZ, max(5.0 * pixelZ, thickness), delta)) *
               (1.0 - smoothstep(0.84 * kLegacyMaxActorHeight, kLegacyMaxActorHeight, height));
    }

    float z = sampleViewDepth(texDepth, cfg.maskRect, q);
    float bias = max(cfg.traceParams.z * pixelZ, rayZ * 0.001);
    float dz = rayZ - z;
    if (z <= 0.0 || dz <= bias || dz >= thickness || z * planeInvZ >= 0.999)
        return 0.0;
    --budget;
    dz = rayZ - continuousDepth(texDepth, cfg.maskRect, q, z);
    return smoothstep(bias, bias + 0.75 * pixelZ, dz) *
           (1.0 - smoothstep(thickness * 0.75, thickness, dz));
}

float shadowCoverage(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth,
                     float2 q, float tag, float foot, float rayZ, float pixelZ, float thickness)
{
    if (!inLightView(cfg.maskRect, q))
        return 0.0;
    float2 at = q - 0.5;
    float2 base = floor(at);
    float2 uv = (floor(cfg.maskRect.xy + 0.5) + base + 1.0) / float2(texSize2D(mask));
    float4 coverage = gatherChannel(mask, uv, 3);
    float4 w = footprintWeights(frac(at));
    if (tag < 0.9)
        return dot(w, poseFootprint(coverage, base.y, foot));
    float4 z = gatherChannel(texDepth, uv, 0);
    float4 dz = rayZ - z;
    float bias = max(cfg.traceParams.z * pixelZ, rayZ * 0.001);
    float4 block = smoothstep(bias, bias + 0.75 * pixelZ, dz) *
                   (1.0 - smoothstep(0.75 * thickness, thickness, dz));
    bool4 solid = (coverage >= 0.9) & (abs(coverage * 255.0 - 253.0) > 0.5) & (z > 0.0);
    return dot(w, select(solid, block, 0.0));
}

struct LightRay
{
    float2 axis;
    float lengthPx;
    float invZSlope;
    float spread;
    float emitterDistance;
};

static const uint kEndOfRay = 1u << 4u;
static const uint kMissingSurface = 1u << 5u;

uint solidStepMask(ShadowTraceParams cfg, Sampler2D mask, Sampler2D texDepth, float2 p,
                   LightRay ray, float invZ, float planeSlope, float first, float stride,
                   float width)
{
    float4 t = first + stride * float4(0.0, 1.0, 2.0, 3.0);
    float4 x = p.x + t * ray.axis.x;
    float4 y = p.y + t * ray.axis.y;
    float4 z = float4(sampleViewDepth(texDepth, cfg.maskRect, float2(x.x, y.x)),
                      sampleViewDepth(texDepth, cfg.maskRect, float2(x.y, y.y)),
                      sampleViewDepth(texDepth, cfg.maskRect, float2(x.z, y.z)),
                      sampleViewDepth(texDepth, cfg.maskRect, float2(x.w, y.w)));
    float4 rayInvZ = invZ + ray.invZSlope * t;
    float4 testInvZ = max(rayInvZ, invZ + planeSlope * t);
    float4 dz = (1.0 - z * testInvZ) * rayInvZ;
    float4 bias = testInvZ * max(cfg.traceParams.z / cfg.viewParams.z, 0.001);
    float4 limit = testInvZ * width;
    if (all(z > 0.0) && all((dz <= bias) | (dz >= limit)))
        return t.w >= ray.lengthPx ? kEndOfRay : 0u;
    uint4 hits = select((t < ray.lengthPx) & (z > 0.0) & (dz > bias) & (dz < limit),
                        uint4(1, 2, 4, 8), uint4(0));
    uint hitMask = hits.x | hits.y | hits.z | hits.w;
    if (any(z <= 0.0))
    {
        [unroll]
        for (int j = 0; j < 4; ++j)
        {
            if (z[j] <= 0.0 && t[j] < ray.lengthPx)
            {
                if (loadMaskSurface(mask, cfg.maskRect, float2(x[j], y[j])).a < 0.1)
                    return (hitMask & ((1u << uint(j)) - 1u)) | kMissingSurface;
            }
        }
    }
    return t.w >= ray.lengthPx ? (hitMask | kEndOfRay) : hitMask;
}

float traceLightRay(ShadowTraceParams cfg, Sampler2D scene, Sampler2D mask, Sampler2D texDepth,
                    float2 p, float z, float receiverFoot, float2 slope, LightRay ray, int budget,
                    bool solidReceiver, bool water, bool steering = false)
{
    if (ray.lengthPx < 1.0)
        return 0.0;
    float major = max(abs(ray.axis.x), abs(ray.axis.y));
    float cell = 1.0 / major;
    int steps = solidReceiver ? min((steering ? kRoomKeyGroups : 3) * budget,
                                    int(ceil(ray.lengthPx * major * 0.25)))
                              : min(budget, int(ceil(ray.lengthPx)));
    float stride = ray.lengthPx / float(steps);
    float invZ = 1.0 / z;
    float invFocal = 1.0 / cfg.viewParams.z;
    float2 edge = min(p, cfg.maskRect.zw - p);
    float2 span = select(edge < 2.0, float2(2.0), float2(4.0));
    float quantization = dot(abs(ray.axis), 1.0 / span) * (1.0 / 1024.0);
    if (steering)
        quantization = min(quantization, 0.004 / ray.lengthPx);
    float widthLimit = steering ? 0.18 : 0.06;
    float planeSlope = (quantization - dot(slope, ray.axis)) * invZ;
    float previous = z;
    for (int i = 0; i < steps; ++i)
    {
        uint hitMask = 1u;
        float base = (float(i) + 0.75) * stride;
        if (solidReceiver)
        {
            if (budget <= 0)
                break;
            base = (float(i * 4) + 1.0) * cell;
            hitMask = solidStepMask(cfg, mask, texDepth, p, ray, invZ, planeSlope, base, cell,
                                    widthLimit);
        }
        while (hitMask != 0u)
        {
            if (hitMask == kMissingSurface)
                return steering ? 1.0 : 0.0;
            if (hitMask == kEndOfRay || (solidReceiver && budget <= 0))
                return 0.0;
            uint j = uint(firstbitlow(hitMask));
            hitMask &= hitMask - 1u;
            float travel = solidReceiver ? base + float(j) * cell : base;
            float2 q = p + ray.axis * travel;
            float invRayZ = invZ + ray.invZSlope * travel;
            if (any(q < 0.5) || any(q > cfg.maskRect.zw - 0.5) || invRayZ <= 0.0)
                return 0.0;
            float rayZ = 1.0 / invRayZ;
            float pixelZ = rayZ * invFocal;
            float thickness = steering
                ? rayZ * widthLimit
                : min(rayZ * 0.06, max(12.0 * pixelZ, abs(rayZ - previous) + 3.0 * pixelZ));
            previous = rayZ;
            float tag = loadMaskSurface(mask, cfg.maskRect, q).a;
            if (tag < 0.1)
                return 0.0;
            if (tag < 0.9 && solidReceiver)
                continue;
            if (tag >= 0.9)
                receiverFoot = -1000.0;
            float compareZ = tag < 0.9 ? rayZ : 1.0 / max(invRayZ, invZ + planeSlope * travel);
            float2 sampleOffset = 0.5 - frac(cfg.maskRect.xy + q);
            float nearestPlane =
                invZ * (1.0 - dot(slope, q + sampleOffset - p) + quantization * travel);
            float hit = shadowBlocker(cfg, mask, texDepth, q, tag, compareZ, pixelZ, thickness,
                                      receiverFoot, z, nearestPlane, budget);
            if (hit <= 0.0)
                continue;
            if (water && isWaveBlocker(cfg, scene, q, tag))
                continue;
            if (steering)
                return hit * smoothstep(0.0, 2.0, ray.lengthPx - travel);
            float width = ray.emitterDistance > 0.0
                              ? ray.spread * travel / max(ray.emitterDistance - travel, 0.5)
                              : ray.spread * travel * rayZ * invZ;
            float radius = min(width * clamp(cfg.shadowParams.y, 0.25, 3.0), 5.0);
            float fade = lightViewFade(cfg.maskRect, q, 3.0) *
                         (1.0 - smoothstep(0.78 * ray.lengthPx, ray.lengthPx, travel));
            float2 side = float2(-ray.axis.y, ray.axis.x) * sqrt(0.25 + 0.55 * radius * radius);
            float foot = spriteFootRow(q.y, decodeLegacyPositiveActorHeight(tag));
            float2 at = q + (cfg.maskRect.xy - floor(cfg.maskRect.xy + 0.5));
            float middle = shadowCoverage(cfg, mask, texDepth, at, tag, foot, compareZ, pixelZ,
                                          thickness);
            float flank =
                shadowCoverage(cfg, mask, texDepth, at + side, tag, foot, compareZ, pixelZ,
                               thickness) +
                shadowCoverage(cfg, mask, texDepth, at - side, tag, foot, compareZ, pixelZ,
                               thickness);
            float shoulder = lerp(0.18, 0.30, smoothstep(0.0, 1.75, radius));
            return min(hit, middle + (flank - 2.0 * middle) * shoulder) * fade;
        }
    }
    return 0.0;
}

public float4 evalLightBlockers(ShadowTraceParams cfg, Sampler2D scene, Sampler2D mask,
                                Sampler2D texDepth, float2 p, float z, float tag, int budget,
                                bool water, out float3 steeringBlockers)
{
    steeringBlockers = float3(0.0, 0.0, 0.0);
    float receiverFoot = -1000.0;
    if (tag < 0.9)
    {
        float height = decodeLegacyPositiveActorHeight(tag);
        receiverFoot = p.y + height;
        if (z <= 0.0)
            z = spriteSupportDepth(mask, texDepth, cfg.maskRect, p, height);
    }
    if (z <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);

    float4 blocked = float4(0.0, 0.0, 0.0, 0.0);
    float reach = min(cfg.traceParams.w, length(cfg.maskRect.zw));
    if (cfg.volume.w > 0.5)
        reach = min(reach, 16.0);
    float2 slope = tag < 0.9 ? float2(0.0, 0.0) : planeGradient(texDepth, cfg.maskRect, p, z, 2.0);
    float2 projected = cfg.viewParams.z * cfg.keyDirRadius.xy -
                       (p - cfg.viewParams.xy) * cfg.keyDirRadius.z;
    float speed = length(projected);
    if (speed > 0.001)
    {
        LightRay ray;
        ray.axis = projected / speed;
        ray.lengthPx = reach;
        ray.invZSlope = -cfg.keyDirRadius.z / (speed * z);
        ray.spread = max(cfg.keyDirRadius.w, 0.0) * cfg.viewParams.z / speed;
        ray.emitterDistance = 0.0;
        blocked.x = traceLightRay(cfg, scene, mask, texDepth, p, z, receiverFoot, slope, ray,
                                  budget, tag >= 0.9, water);
    }
    int count = clamp(int(cfg.traceParams.x + 0.5), 0, 3);
    for (int i = 0; i < count; ++i)
    {
        float4 light = cfg.localPosZR[i];
        if (light.z <= 0.0 || light.w <= 0.0 || cfg.localParams[i].x <= 0.0)
            continue;
        float3 delta = toLocalLight(p, z, light, cfg.viewParams);
        float range2 = dot(delta, delta) / (light.w * light.w);
        float2 toSource = light.xy - p;
        bool room = tag >= 0.9 && roomKeyWeight(cfg, toSource, range2, cfg.localParams[i].z) > 0.0;
        if (range2 >= 1.0 && !room)
            continue;
        bool steering = room && range2 >= 1.0;
        float2 start = p;
        if (steering)
        {
            float lift = min(min(p.y - 0.5, kRoomKeyLiftPx), 0.2 * length(toSource));
            start.y -= lift * smoothstep(1.0, 2.0, range2);
            toSource = light.xy - start;
        }
        float dist = length(toSource);
        if (dist < 1.0)
            continue;
        LightRay ray;
        ray.axis = toSource / dist;
        ray.lengthPx = steering ? dist : min(dist, reach);
        ray.invZSlope = (1.0 / light.z - 1.0 / z) / dist;
        ray.spread = max(cfg.localParams[i].y, 0.0);
        ray.emitterDistance = dist;
        float hit = traceLightRay(cfg, scene, mask, texDepth, start, z, receiverFoot, slope, ray,
                                  budget, tag >= 0.9, water, steering);
        blocked[i + 1] = hit * (1.0 - smoothstep(0.70, 1.0, range2));
        steeringBlockers[i] = room ? hit : blocked[i + 1];
    }
    return blocked;
}

public float4 evalLightVisibility(ShadowTraceParams cfg, float4 blocked, float2 p, float z,
                                  float cast, float fade, float2 direction, float silhouette)
{
    if (cfg.volume.w > 0.5)
        cast *= 0.58;
    if (shadowHasKey(cfg))
        blocked.x = max(blocked.x, silhouette);
    if (silhouette > 0.0 && z > 0.0)
    {
        int count = clamp(int(cfg.traceParams.x + 0.5), 0, 3);
        for (int i = 0; i < count; ++i)
        {
            float4 light = cfg.localPosZR[i];
            if (light.z <= 0.0 || light.w <= 0.0 || cfg.localParams[i].x <= 0.0 ||
                length(light.xy - p) < 1.0)
                continue;
            float3 delta = toLocalLight(p, z, light, cfg.viewParams);
            float range2 = dot(delta, delta) / (light.w * light.w);
            float2 away = awayFromEmitter(cfg, p, delta);
            float norm2 = dot(away, away) * dot(direction, direction);
            float alignment = saturate(dot(away, direction) * rsqrt(max(norm2, 1e-4)));
            float hit = silhouette * alignment;
            blocked[i + 1] = max(blocked[i + 1], hit * (1.0 - smoothstep(0.70, 1.0, range2)));
        }
    }
    return 1.0 - saturate(blocked * cast) * fade;
}

float beamDust(ShadowTraceParams cfg, float2 p)
{
    float t = cfg.extra.z * (1.0 / 30.0);
    float2 anchor = cfg.volume.xy - float2(cfg.extra.y * 60.0, 0.0);
    float2 q = (p - anchor + float2(-1.25, 2.5) * t) / 13.0;
    float2 rnd = hash22(floor(q));
    float phase = rnd.y * kTwoPi + t * 0.72;
    float2 center = 0.22 + 0.56 * rnd + float2(0.11 * sin(phase), 0.06 * cos(phase));
    float2 d = (frac(q) - center) * 13.0;
    return (1.0 - smoothstep(0.04, 1.5, dot(d, d))) * (0.7 + 0.3 * sin(phase));
}

public float3 evalEmitterVolumetrics(ShadowTraceParams cfg, Sampler2D mask, Sampler2D radiance,
                                     Sampler2D texDepth, float2 p, float centerDepth)
{
    bool hasDepth = cfg.shadowMapParams.y > 0.5 && centerDepth > 0.0;
    bool local = cfg.domLightParams.y > 0.01 &&
                 (!cfg.details || distance(p, cfg.shadowMapParams.zw) < cfg.domLightParams.x);
    float2 target = local ? cfg.shadowMapParams.zw : (p + float2(0.0, -18.0));
    float2 toE = target - p;
    float dE = length(toE);
    float2 dir = dE > 1.0 ? (toE / dE) : float2(0.0, -1.0);
    float maxLen = local ? min(dE, 28.0) : 20.0;
    static const float g = 0.62;
    float mu = clamp(-dir.y, -1.0, 1.0);
    float hg = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 0.12), 1.5);
    float phaseW = clamp(hg * 0.35, 0.25, 1.35);
    float3 acc = float3(0.0, 0.0, 0.0);
    float vis = 1.0;
    for (int i = 1; i <= 8; ++i)
    {
        float f = float(i) / 8.0;
        float2 q = p + dir * (f * maxLen);
        float4 tap = loadMaskSurface(mask, cfg.maskRect, q);
        if (tap.a < 0.1)
            break;
        if (tap.a < 0.9 || (cfg.details && tap.a < 0.98 && max3(tap.rgb) < 0.02))
            vis *= 0.62;
        if (hasDepth)
        {
            float dS = sampleViewDepth(texDepth, cfg.maskRect, q);
            if (dS > 0.0 && dS < centerDepth * (1.0 - 0.018))
                vis *= 0.55;
        }
        float peak = max3(tap.rgb);
        float emitW = weightedEmission(tap.a) ? 1.0 : smoothstep(0.65, 0.95, peak);
        acc += srgbToLinear(tap.rgb) * windowTransmission(tap) * emitW * vis * (1.0 - f * 0.45);
    }
    float3 beam = min(acc * (0.016 * phaseW), float3(0.042, 0.042, 0.042));
    if (cfg.details && cfg.params.x > 0.0)
    {
        float2 radMax = ceil(cfg.maskRect.zw / cfg.params.x) - 0.5;
        float2 uv = clamp(p / cfg.params.x, 0.5, radMax) / float2(texSize2D(radiance));
        float3 incident = radiance.SampleLevel(uv, 0.0).rgb;
        float peak = max3(incident);
        float falloff = local ? 1.0 - smoothstep(0.4, 1.0, dE / max(cfg.domLightParams.x, 1.0)) : 0.0;
        float phase = lerp(0.28, phaseW, falloff) * vis * smoothstep(0.008, 0.09, peak);
        beam += incident * (phase * 0.08 / (1.0 + 2.0 * peak));
        if (cfg.volume.z > 0.0 && max3(beam) > 0.0005)
            beam *= 1.0 + 2.4 * cfg.volume.z * beamDust(cfg, p);
    }
    return beam;
}
