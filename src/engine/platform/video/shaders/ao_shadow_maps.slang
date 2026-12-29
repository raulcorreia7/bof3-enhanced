// Ambient occlusion, contact shadows, raymarch umbra, and emitter volumetrics.
// Requires LightAoUbo/LightAoModUbo, radiance/cones/mask/scene/texDepth, light_coverage,
// color_space, shader_noise, light_surface.slang, and depth_normals.slang.

float horizonOccluder(float d, float center, float radius, float span, bool modern)
{
    if (d <= 0.0)
        return 0.0;
    // One half-float quantisation step of bias prevents flat surfaces from self-shadowing.
    float dz = max(center - d - center * 0.001, 0.0);
    float atten = 1.0 - smoothstep(radius, radius * 3.5, dz);
    if (modern)
    {
        float dz2 = dz * dz;
        return (dz2 / max(dz2 + span * span, 1e-8)) * atten;
    }
    return dz * rsqrt(dz * dz + span * span) * atten;
}

static const float kGtaoWaterSlopeTol = 0.018;
static const float kGtaoSolidSlopeTol = 0.002;
static const float2 kIndoorDefaultDir = float2(0.32, 0.46);
static const float2 kIndoorDefaultSpriteCast = float2(0.40, 0.52);
static const float kIndoorShadowLenMin = 0.84;
static const float kIndoorShadowLenMax = 1.05;
static const float kIndoorAmbientSoftnessBoost = 1.38;
static const float kUmbraMinDepthFrac = 0.90;

// Opposing-slice horizon visibility in linear view depth.
float horizonGtao(float2 p, float centerDepth, bool water)
{
    // Fixed axes follow the same receivers through camera scroll. Rotating
    // individual pixels in screen space makes a shallow hill sparkle.
    static const float2 axes[4] = {
        float2(1.0, 0.0), float2(0.707107, 0.707107),
        float2(0.0, 1.0), float2(-0.707107, 0.707107)
    };
    float occ = 0.0;
    float aoRadiusMul = shadowParams.z > 0.0 ? clamp(shadowParams.z, 0.5, 2.0) : 1.0;
    bool modern = hasModernLighting();
    // Animated wave facets form shallow valleys, not occlusion creases.
    float continuity = water ? 1.982 : 1.998;
    float slopeTol = water ? kGtaoWaterSlopeTol : kGtaoSolidSlopeTol;
    float radiusScale = max(centerDepth * 0.08 * aoRadiusMul, 1e-3);
    for (int i = 0; i < 4; ++i)
    {
        float2 dir = axes[i];
        float maxSinPos = 0.0;
        float maxSinNeg = 0.0;
        for (int s = 1; s <= 2; ++s)
        {
            float dist = float(s) * 2.0 * aoRadiusMul;
            float2 offset = round(dir * dist);
            float realDist = modern ? length(offset) : dist;
            if (modern && realDist < 0.5)
                continue;
            float span = realDist * centerDepth / max(shadowMapParams.x, 1.0);
            if (water && (!inLightView(p + offset) || !inLightView(p - offset)))
                continue;
            float dPos = sampleViewDepth(p + offset);
            float dNeg = sampleViewDepth(p - offset);
            // A continuous incline produces equal and opposite depth changes.
            if (dPos > 0.0 && dNeg > 0.0)
            {
                if (modern ? (abs(centerDepth / dPos + centerDepth / dNeg - 2.0) <= slopeTol)
                           : (dPos + dNeg >= centerDepth * continuity))
                    continue;
            }
            maxSinPos = max(maxSinPos, horizonOccluder(dPos, centerDepth, radiusScale, span, modern));
            maxSinNeg = max(maxSinNeg, horizonOccluder(dNeg, centerDepth, radiusScale, span, modern));
        }
        occ += 0.5 * (maxSinPos + maxSinNeg);
    }
    return min(occ * 0.07, 0.28);
}

float3 lightAt(float2 p, float2 radMax, float2 invRadSize)
{
    float2 probe = clamp(p / params.x, float2(0.5, 0.5), radMax);
    return radiance.SampleLevel(probe * invRadSize, 0.0).rgb;
}

float energy(float2 p, float2 radMax, float2 invRadSize)
{
    return max3(lightAt(p, radMax, invRadSize));
}

bool hasKey()
{
    // An enclosed set can have a local light without an outdoor sun.
    return !hasModernShadows() || any(keyDirRadius.xyz != 0.0);
}

float2 awayFromEmitter(float3 delta)
{
    return float2(-delta.x, 0.55 * delta.z - 0.38 * delta.y);
}

static const float kRoomKeyLiftPx = 14.0;
static const int kRoomKeyGroups = 4;

// An indoor fixture can still be the room's key beyond its bright pool.
// Its angular weight fades before the depth search runs out of cells.
// This never extends the illumination radius or the lifetime of a spell.
float roomKeyWeight(float2 toLamp, float range2, float spell)
{
#if LIGHT_AO_VIS_MRT
    if (hasKey() || spell > 0.5 || domLightParams.z > 0.5 || traceParams.y < 1.0)
        return 0.0;
    // Four groups of four adjacent depth cells per refinement cover
    // a distant fixture without skipping narrow walls.
    float reach = min(traceParams.y * (4 * kRoomKeyGroups), 152.0);
    float d = max(abs(toLamp.x), abs(toLamp.y) + kRoomKeyLiftPx) / reach;
    // Outside the direct pool, only a fixture high in the scene can
    // plausibly light a standing figure. A foreground prop otherwise
    // projects the head backwards onto the floor behind the actor.
    float elevation = 1.0 - smoothstep(-kRoomKeyLiftPx, 0.0, toLamp.y);
    return elevation * (0.50 / (1.0 + 0.06 * range2)) * (1.0 - smoothstep(8.0, 16.0, range2)) *
           (1.0 - smoothstep(0.80, 1.0, d));
#else
    return 0.0;
#endif
}

// A single weighted direction keeps all limbs in one silhouette. The analytic
// emitter radius softens rotation near a source and during handoffs between lights.
float localShadowDirection(float2 p, float z, inout float2 dir, inout float2 cast,
                           float3 blocked, float day, out float strength)
{
    strength = 0.0;
    if (traceParams.x < 0.5 || viewParams.w <= 0.5 || z <= 0.0)
        return 0.0;
    float2 sum = 0.0;
    float power = 0.0;
    float directedPower = 0.0;
    int count = min(int(traceParams.x + 0.5), 3);
    for (int i = 0; i < count; ++i)
    {
        float4 light = localPosZR[i];
        if (light.z <= 0.0 || light.w <= 0.0 || localParams[i].x <= 0.0)
            continue;
        float3 delta = toLocalLight(p, z, light, viewParams);
        float range2 = dot(delta, delta) / (light.w * light.w);
        float falloff = saturate(1.0 - range2);
        float room = roomKeyWeight(light.xy - p, range2, localParams[i].z);
        float response = max(falloff * falloff, room);
        float w = saturate(localParams[i].x) * response * (1.0 - blocked[i]);
        float2 away = awayFromEmitter(delta);
        float radius = max(8.0, light.w * 0.22);
        float2 heading = away * rsqrt(dot(away, away) + radius * radius);
        sum += heading * w;
        directedPower += length(heading) * w;
        power += w;
    }
    float2 local = sum / max(power, 0.001);
    float influence = saturate(power) * (volume.w > 0.5 ? 0.2 : 1.0);
    float blend = hasKey() ? lerp(0.82, 0.12, day) * influence
                           : smoothstep(0.0, 0.2, influence);
    // Equally strong lamps on opposite sides have no dominant direction.
    // Keep the room light in that limit instead of collapsing the cast.
    if (count > 1 && power > 0.0)
    {
        float bias = 0.04 * power;
        float coherence = (length(sum) + bias) / (directedPower + bias);
        blend *= smoothstep(0.0, 0.55, coherence);
    }
    // A close point source passes overhead. Keep the cast short and
    // centred through the crossing to avoid a sudden change in heading.
    local.y += (1.0 - smoothstep(0.0, 0.42, dot(local, local))) * 0.48;
    dir = lerp(dir, local, blend);
    cast = lerp(cast, local * float2(0.58, 0.66), blend);
    strength = min(blend, influence);
    return blend;
}

// C1 retains eight equal angular sectors. Each sector is the average of
// two consecutive rays. Opposite sectors cancel exactly under uniform fill.
float coneSteering(float2 p, inout float2 dir, inout float2 cast, float scale)
{
    float2 coneSize = float2(texSize2D(cones));
    float2 radSize = float2(texSize2D(radiance));
    // A missing C1 aliases C0. Valid C1 tiles have half as many rows.
    if (coneSize.y >= radSize.y)
        return 0.0;

    // C1 begins beyond the first interval. A wall at the receiver can hide
    // the whole fan even when its outer segments contain a bright source.
    float2 logicalSize = ceil(maskRect.zw / params.x);
    float incident = energy(p, logicalSize - 0.5, 1.0 / radSize);
    float low = hasKey() ? 0.00015 : 0.00003;
    if (incident <= low)
        return 0.0;
    float2 grid = ceil(logicalSize * 0.5);
    float2 uv = p / (2.0 * params.x);
    // The inner sample looks back across the missing first interval.
    // Bright lights already give a stable direction at that distance.
    float aperture = hasKey() ? 0.0 : 1.0 - smoothstep(0.002, 0.012, incident);
    float spread = hasKey() ? 0.0 : -2.5 / params.x;
    static const float2 axes[4] = {
        float2(0.92387953, 0.38268343), float2(0.38268343, 0.92387953),
        float2(-0.38268343, 0.92387953), float2(-0.92387953, 0.38268343)
    };
    float2 invSize = 1.0 / coneSize;
    float2 moment = 0.0;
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
            float2 outer = axes[i] * (8.0 / params.x);
            float2 left = clamp(uv + outer, 0.5, grid - 0.5) + float2(grid.x * float(i), 0.0);
            float2 right = clamp(uv - outer, 0.5, grid - 0.5) + float2(grid.x * float(i + 4), 0.0);
            float2 local = float2(a, b);
            float2 distant = float2(max3(cones.SampleLevel(left * invSize, 0.0).rgb),
                                    max3(cones.SampleLevel(right * invSize, 0.0).rgb));
            // The outer footprint steadies a dim window. Its contribution
            // vanishes when the same sector is blocked at the receiver.
            float2 transport = sqrt(local * distant);
            float2 pair = lerp(local, sqrt(transport * distant), aperture);
            a = pair.x;
            b = pair.y;
        }
        moment += axes[i] * (a - b);
        total += a + b;
    }
    // Require local transmission as well as a coherent incoming direction.
    // A weak remnant beside an occluder cannot turn the whole silhouette.
    float confidence = smoothstep(0.10, 0.55, length(moment) / (total + (hasKey() ? 0.006 : 0.001)));
    float transport = smoothstep(0.06, hasKey() ? 0.46 : 0.25, 8.0 * incident / max(total, 1e-5));
    float weight = scale * confidence * transport * smoothstep(low, hasKey() ? 0.0025 : 0.0002, incident);
    float2 away = -moment * float2(1.0, 0.65);
    away *= rsqrt(max(dot(away, away), 1e-8));
    // A screen-space glow has no measured elevation. A beam on the floor
    // can light the boots but cannot turn the pose back up over the actor.
    // Reserve that reversal for a sun or a fixture with a known position.
    weight *= smoothstep(-0.15, 0.45, away.y);
    dir = lerp(dir, away, weight);
    cast = lerp(cast, away * float2(0.58, 0.66), weight);
    return weight;
}

float2 shadowDirection(float2 p, float z, int flags, bool projectedActors, float3 blocked,
                       out float strength, out float shadowLen, out float2 spriteCast)
{
    bool longShadow = (flags & 1) != 0;
    bool map = volume.w > 0.5;
    bool sun = hasKey();
    float yaw = extra.y;
    shadowLen = longShadow ? 1.05 : 0.72;
    float2 worldDir = float2(0.92, 0.10);
    // The solar clock must not stretch an indoor cast around a fixed lamp.
    if ((sun || !hasModernShadows()) && (modParams.w > 0.5 || extra.x >= 0.0))
    {
        float sunAz = modParams.w > 0.5 ? modParams.z : extra.x * kTwoPi;
        float sunAlt = sin(sunAz);
        worldDir = float2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= lerp(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    float cy = cos(yaw);
    float sy = sin(yaw);
    float2 dir = sun ? float2(worldDir.x * cy - worldDir.y * sy,
                              (worldDir.x * sy + worldDir.y * cy) * 0.64)
                     : kIndoorDefaultDir;
    spriteCast = sun ? float2(dir.x * 0.60, 0.54 * abs(dir.x) + dir.y * 0.87)
                     : kIndoorDefaultSpriteCast;
    // The daylight key wins over distant glow. At dusk the room's angular
    // light field takes over continuously. Nearby 3D emitters keep priority.
    float day = sun ? 1.0 : 0.0;
    if (sun && extra.x >= 0.0 && modParams.w <= 0.5)
        day = smoothstep(-0.42, 0.46, sin(extra.x * kTwoPi));
    strength = 0.0;
    if (hasModernShadows())
    {
        float blend = localShadowDirection(p, z, dir, spriteCast, blocked, day, strength);
        float coneWeight = (1.0 - day) * (1.0 - blend) * 0.85;
        // Battle cascades include attack particles, even between spell casts.
        // Only the stable key and mounted lamps can aim the arena silhouette.
        if (!map && domLightParams.z < 0.5 && params.x > 0.0 && coneWeight > 0.0)
            strength = max(strength, coneSteering(p, dir, spriteCast, coneWeight));
    }
    if (!sun)
        shadowLen *= lerp(kIndoorShadowLenMin, kIndoorShadowLenMax, strength);
    if (map)
        shadowLen *= 0.56;
    spriteCast *= shadowLen;
    // The fallback gradient is useful for legacy mask-only scenes. A moving
    // probe grid must not jitter a projected actor or overpower a combat spell.
    if (!projectedActors && !map && sun && params.x > 0.0 && domLightParams.z < 0.5)
    {
        float2 radMax = ceil(maskRect.zw / params.x) - 0.5;
        float2 invRadSize = 1.0 / float2(texSize2D(radiance));
        float2 dxNear = float2(6.0, 0.0);
        float2 dyNear = float2(0.0, 6.0);
        float2 dxFar = float2(14.0, 0.0);
        float2 dyFar = float2(0.0, 12.0);
        float2 gNear = float2(energy(p - dxNear, radMax, invRadSize) -
                                  energy(p + dxNear, radMax, invRadSize),
                              energy(p - dyNear, radMax, invRadSize) -
                                  energy(p + dyNear, radMax, invRadSize));
        float2 gFar = float2(energy(p - dxFar, radMax, invRadSize) -
                                 energy(p + dxFar, radMax, invRadSize),
                             energy(p - dyFar, radMax, invRadSize) -
                                 energy(p + dyFar, radMax, invRadSize));
        float2 gradient = gNear * 0.60 + gFar * 0.40;
        float contrast = length(gradient);
        float2 localDir = gradient / max(contrast, 1e-4);
        localDir.y *= 0.55;
        dir = lerp(dir, localDir, smoothstep(0.0015, 0.025, contrast) * 0.75);
    }
    return dir;
}

// Gather returns SW, SE, NE, NW in image coordinates. Resolve the caster
// identity at each centre before interpolating. The coverage codes include
// both actor height and material tags and cannot themselves be filtered.
float4 footprintWeights(float2 f)
{
    return float4(1.0 - f.x, f.x, f.x, 1.0 - f.x) *
           float4(f.y, f.y, 1.0 - f.y, 1.0 - f.y);
}

float4 poseFootprint(float4 tags, float top, float foot)
{
    float4 h = float4(actorHeight(tags.x), actorHeight(tags.y),
                      actorHeight(tags.z), actorHeight(tags.w));
    float4 rows = top + float4(2.0, 2.0, 1.0, 1.0) + floor(h);
    float4 match = 1.0 - smoothstep(1.0, 3.0, abs(rows - foot));
    return select((tags >= 0.1) & (tags < 0.9), match, 0.0);
}

float casterCoverage(float2 q, float foot)
{
    if (!inLightView(q))
        return 0.0;
    float2 at = q - 0.5;
    float2 corner = floor(at) + 1.0;
    float2 uv = (floor(maskRect.xy + 0.5) + corner) / float2(texSize2D(mask));
    float4 tags = gatherCoverage(mask, uv);
    float4 weights = footprintWeights(frac(at));
    return dot(weights, poseFootprint(tags, corner.y - 1.0, foot)) * lightViewFade(q, 3.0);
}

// Large combatants can cover many rows below the anchor. Those rows all
// encode zero height and the anchor's depth. Only a continuous run on the
// same billboard can extend the stance down a receding floor.
float stanceDepth(float2 p, float receiverZ, float2 sole)
{
    float z = sampleActorDepth(sole);
    if (receiverZ >= z * 0.99 || receiverZ <= 0.0 || actorHeight(surface(sole).a) >= 1.0)
        return z;
    for (int rows = 1; rows <= 60; ++rows)
    {
        float2 above = sole - float2(0.0, float(rows));
        if (!inLightView(above) || sampleActorDepth(above) != z)
            break;
        float h = floor(actorHeight(surface(above).a));
        if (h == 0.0)
            continue;
        if (h != 1.0 || rows < 3)
            break;
        float slope = min(planeGradient(p, receiverZ, 4.0).y, 0.0);
        return z / (1.0 - slope * float(rows - 1));
    }
    return z;
}

float floorContinuity(float2 p, float receiverZ, float2 support, float2 caster, bool sole = false)
{
    if (shadowMapParams.y > 0.5 && (viewParams.w > 0.5 || receiverZ > 0.0))
    {
        float z = sole && domLightParams.z > 0.5 ? stanceDepth(p, receiverZ, caster)
                                                 : sampleActorDepth(caster);
        return floorVisibility(p, receiverZ, support, shadowMapParams.x, z);
    }
    return lightViewFade(support, 3.0);
}

// The last opaque rows of each shoe spread ambient occlusion in every
// direction. The closest sole owns the sample, so a two-foot stance has
// one continuous contact patch without double-darkening the centre.
float soleContact(float2 p, float receiverZ)
{
    float2 extent = float2(10.0, hasKey() ? 4.0 : 6.0);
    float2 invMask = 1.0 / float2(texSize2D(mask));
    float2 center = floor(p);
    float2 support = p;
    float2 caster = p;
    float best = 0.0;
    // Gather a contiguous row before decoding the boot heights. Both
    // authored and ordinary codes for the first five rows fit below this limit.
    static const float kAboveBoot = 37.0 / 128.0;
    static const int kSpan = 10;
    for (int row = 0; row < 8; ++row)
    {
        float2 start = center + float2(-8.0, float(row * 2 - 9));
        float4 group[kSpan];
        float4 minimum = 1.0;
        [unroll]
        for (int col = 0; col < kSpan; ++col)
        {
            float2 c = clamp(start + float2(float(2 * col), 0.0), 1.0, maskRect.zw - 1.0);
            group[col] = gatherCoverage(mask, (floor(maskRect.xy + 0.5) + c) * invMask);
            minimum = min(minimum, group[col]);
        }
        if (all(minimum >= kAboveBoot))
            continue;
        [loop]
        for (int col = 0; col < kSpan; ++col)
        {
            float2 corner = clamp(start + float2(float(2 * col), 0.0), 1.0, maskRect.zw - 1.0);
            float4 tags = group[col];
            if (all(tags >= kAboveBoot))
                continue;
            [unroll]
            for (int j = 0; j < 4; ++j)
            {
                if (tags[j] < 0.1 || tags[j] >= kAboveBoot)
                    continue;
                float h = floor(actorHeight(tags[j]));
                if (h > 4.0)
                    continue;
                float2 q = corner + float2((j == 0 || j == 3) ? -0.5 : 0.5, j < 2 ? 0.5 : -0.5);
                float2 foot = spriteSupport(q, h);
                float2 d = (p - foot) / extent;
                float a = saturate(1.0 - dot(d, d));
                float w = a * a * a * (1.0 - smoothstep(1.0, 5.0, h));
                if (w > best)
                {
                    best = w;
                    support = foot;
                    caster = q;
                }
            }
        }
    }
    if (best <= 0.0)
        return 0.0;
    return best * floorContinuity(p, receiverZ, support, caster, true);
}

// A sprite texel at q, h rows above its feet, projects to
// q + (cast.x, 1 + cast.y) * h. Find the caster row on that line, then
// invert the shear to sample the opaque pose, including holes between limbs.
float projectedSprite(float2 p, float2 cast, float receiverZ, float lightStrength)
{
    float castMag = length(cast);
    if (castMag < 0.012)
        return 0.0;
    // Near a side light, a one-row error on the floor would expand to
    // many rows of pose. Blend toward the measured mask height as the
    // vertical shear vanishes, without dividing by zero on a horizontal cast.
    float vertical = abs(cast.y);
    float regularizer = 0.20 * (1.0 - smoothstep(0.0, 0.40, vertical));
    float inverse = cast.y / (cast.y * cast.y + regularizer * regularizer);
    float confidence = cast.y * inverse;
    float2 axis = float2(cast.x, 1.0 + cast.y);
    float reach = volume.w > 0.5 ? 24.0 : 60.0;
    // Each interval covers two 2x2 footprints. Bound their separation on
    // the dominant axis so a thin row cannot slip between probes as the
    // camera turns. Depth ray quality is independent of sprite coverage.
    float stride = 4.0 / max(max(abs(axis.x), axis.y), 0.25);
    int steps = int(ceil(reach / stride));
    float best = lerp(0.65, vertical, confidence) * stride + 1.0;
    float foot = -1.0;
    float2 caster = p;
    float bestH = -1.0;
    float2 invMask = 1.0 / float2(texSize2D(mask));
    for (int i = 0; i < steps; ++i)
    {
        float h0 = (float(i) + 0.25) * stride;
        float2 q0 = p - axis * h0;
        if (!inLightView(q0))
            break;
        [unroll]
        for (int j = 0; j < 2; ++j)
        {
            float h = h0 + float(j) * (0.5 * stride);
            float2 q = p - axis * h;
            if (!inLightView(q))
                continue;
            float2 corner = clamp(floor(q + 0.5), 1.0, maskRect.zw - 1.0);
            float4 tags = gatherCoverage(mask, (floor(maskRect.xy + 0.5) + corner) * invMask);
            if (all(tags >= 0.9))
                continue;
            float4 hits = select(tags < 0.9, tags, 0.0);
            float lower = max(hits.x, hits.y);
            float upper = max(hits.z, hits.w);
            if (lower >= 0.1)
            {
                float sh = actorHeight(lower);
                float row = spriteFootRow(corner.y, sh);
                float error = lerp(abs(sh - h) * 0.5 + abs(p.y - cast.y * sh - row),
                                   abs(p.y - cast.y * h - row), confidence);
                if (error < best)
                {
                    caster = corner + float2(hits.x >= hits.y ? -0.5 : 0.5, 0.5);
                    foot = row;
                    best = error;
                    bestH = sh;
                }
            }
            if (upper >= 0.1)
            {
                float sh = actorHeight(upper);
                float row = spriteFootRow(corner.y, sh) - 1.0;
                float error = lerp(abs(sh - h) * 0.5 + abs(p.y - cast.y * sh - row),
                                   abs(p.y - cast.y * h - row), confidence);
                if (error < best)
                {
                    foot = row;
                    best = error;
                    bestH = sh;
                    caster = corner + float2(hits.w >= hits.z ? -0.5 : 0.5, -0.5);
                }
            }
        }
        if (best <= lerp(0.50, vertical, confidence) * stride * 0.25)
            break;
    }
    if (foot < 0.0)
        return 0.0;
    float height = lerp(bestH, 0.0, confidence) + (p.y - foot) * inverse;
    if (height < 0.0 || height >= reach)
        return 0.0;
    float2 q = p - axis * height;
    float visibility = floorContinuity(p, receiverZ, float2(floor(q.x) + 0.5, foot + 0.5), caster);
    if (visibility <= 0.0)
        return 0.0;
    // The penumbra grows away from the boot. Sample in receiver space so
    // thin shoulders, weapons and tails survive the vertical compression.
    float softness = clamp(shadowParams.y > 0.0 ? shadowParams.y : 1.0, 0.25, 3.0);
    if (!hasKey())
        softness *= lerp(kIndoorAmbientSoftnessBoost, 1.0, clamp(lightStrength, 0.0, 1.0));
    float radius = min(0.30 + height * (0.018 * softness), 1.55);
    float2 across = float2(radius, 0.0);
    float2 along = axis * (radius * 0.68 / max(castMag, 0.25));
    float cover = casterCoverage(q, foot) * 0.36;
    cover += 0.16 * (casterCoverage(q + along, foot) + casterCoverage(q - along, foot) +
                     casterCoverage(q + across, foot) + casterCoverage(q - across, foot));
    float falloff = (1.0 - 0.24 * smoothstep(3.0, reach, height)) *
                    (1.0 - smoothstep(0.84 * reach, reach, height));
    return cover * visibility * falloff * smoothstep(0.012, 0.10, castMag);
}

// Integrate heel contact and raised edges in the same footprint as the pose.
// Only the dominant contribution needs a separate support-plane test.
bool contactFootprint(float2 q, float h, float progress, float falloff,
                      inout float2 support, inout float2 caster, inout float strongest,
                      inout float rayCov, inout float rayRel)
{
    if (!inLightView(q))
        return false;
    float2 at = q - 0.5;
    float2 corner = floor(at) + 1.0;
    float2 uv = (floor(maskRect.xy + 0.5) + corner) / float2(texSize2D(mask));
    float4 tags = gatherCoverage(mask, uv);
    if (all(tags >= 0.98))
        return true;
    if (any(tags < 0.1))
        return false;
    float4 w = footprintWeights(frac(at));
    float4 raised = select((tags > 0.9) & (tags < 0.98), 1.0, 0.0);
    rayRel += dot(w, raised) * max(0.0, 1.0 - progress * 1.15);
    if (h >= 9.0 || all(tags > 0.9))
        return true;

    float4 heights = floor(float4(actorHeight(tags.x), actorHeight(tags.y),
                                  actorHeight(tags.z), actorHeight(tags.w))) + 0.5;
    float4 band = 1.0 - smoothstep(0.55 + progress, 2.4 + 2.4 * progress, abs(heights - h));
    float4 amount = select(tags <= 0.9, w * band, 0.0);
    float v = dot(amount, 1.0) * falloff * (1.0 - smoothstep(3.0, 9.0, h));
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

// X holds boot coverage. Y holds the relief cast by raised objects.
float2 contact(float2 p, float receiverZ, int flags, float2 baseDir, float strength,
               float shadowLen, int budget, bool projectedActors)
{
    bool longShadow = (flags & 1) != 0;
    float shadowSoftness = clamp(shadowParams.y > 0.0 ? shadowParams.y : 1.0, 0.25, 3.0);
    bool map = volume.w > 0.5;
    bool shortCast = map || !hasKey();
    // With both silhouette projection and depth tracing, only the boot
    // kernel remains. Unprojected casters still need the wider PCSS fan.
    bool toe = projectedActors && viewParams.w > 0.5 && budget > 0;
    int rays = shortCast || toe ? 1 : (longShadow ? 3 : 2) - int(projectedActors);
    int taps = shortCast ? 6 : (toe ? 8 : (longShadow ? 22 : 12));
    int steps = budget > 0 ? min(taps, budget) : taps;
    float stride = float(taps) / float(steps);
    taps = steps;
    float invTaps = 1.0 / float(taps);
    float stepStride = (shortCast ? 0.85 : (longShadow ? 1.35 : 1.05)) * stride;
    float strongest = 0.0;
    float2 support = p;
    float2 caster = p;
    float coverage = 0.0;
    float relief = 0.0;

    for (int r = 0; r < rays; ++r)
    {
        float rayAngle = (float(r) + 0.5) / float(rays) - 0.5;
        float rayCov = 0.0;
        float rayRel = 0.0;

        float spread0 = rayAngle * 0.14 * shadowSoftness;
        float dSpread = rayAngle * 0.36 * shadowSoftness * invTaps;
        float c0 = cos(spread0);
        float s0 = sin(spread0);
        float cStep = cos(dSpread);
        float sStep = sin(dSpread);
        float2 rdir = float2(baseDir.x * c0 - baseDir.y * s0, baseDir.x * s0 + baseDir.y * c0);

        for (int i = 1; i <= taps; ++i)
        {
            float fracH = float(i) * invTaps;
            float h = max(0.35, (float(i) - 0.5) * stepStride);
            rdir = float2(rdir.x * cStep - rdir.y * sStep, rdir.x * sStep + rdir.y * cStep);
            float2 slope = float2(rdir.x * shadowLen, max(0.32, 1.0 + rdir.y * shadowLen));
            float2 q = p - slope * h;
            float falloff = (1.0 - fracH) * lightViewFade(q, 3.0);
            if (projectedActors)
            {
                if (!contactFootprint(q, h, fracH, falloff, support, caster, strongest, rayCov, rayRel))
                    break;
                continue;
            }
            float tag = surface(q).a;
            if (tag < 0.1)
                break;
            if (tag > 0.9 && tag < 0.98)
            {
                rayRel += max(0.0, 1.0 - fracH * 1.15);
            }
            else if (tag <= 0.9)
            {
                float height = actorHeight(tag);
                float bandLo = 0.55 + 1.0 * fracH;
                float bandHi = 2.4 + 2.4 * fracH;
                float weight = (1.0 - smoothstep(bandLo, bandHi, abs(height - h))) * falloff;
                if (weight > strongest)
                {
                    support = spriteSupport(q, height);
                    caster = q;
                    strongest = weight;
                }
                rayCov += weight;
            }
        }
        coverage += rayCov;
        relief += rayRel;
    }

    float invRays = 1.0 / float(rays);
    coverage *= invRays;
    relief *= invRays;
    float density = longShadow ? 0.56 : 0.42;
    // Only the strongest boot sample needs a depth test. Testing the
    // unprojected sprite pixel itself always reads zero.
    float silhouette = smoothstep(0.0, shortCast ? 1.7 : 2.8, coverage);
    if (silhouette > 0.0)
        silhouette *= floorContinuity(p, receiverZ, support, caster);
    if (!hasKey())
        density = 0.24;
    return (density + 0.08 * strength) * float2(silhouette, 0.55 * smoothstep(0.0, 3.2, relief));
}

float occlusion(float2 p, float3 base, float2 maskToSrc)
{
    static const float2 dirs[8] = {
        float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0, -1.0), float2( 0.0,  1.0),
        float2( 0.7071, -0.7071), float2(-0.7071, -0.7071),
        float2( 0.7071,  0.7071), float2(-0.7071,  0.7071)
    };
    float baseLuma = luma709(base);
    float darkGate = smoothstep(0.05, 0.22, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float shade = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        float2 d = dirs[i];
        float radialW = (i < 4) ? 1.0 : 0.65;
        for (int r = 1; r <= 2; ++r)
        {
            float dist = float(r) * 1.25;
            float2 q = p + d * dist;
            float tag = surface(q).a;
            if (tag < 0.1 || tag > 0.98)
                continue;

            float w = radialW * (r == 1 ? 1.0 : 0.50);
            if (tag > 0.9)
            {
                float qLuma = luma709(colorAt(q, maskToSrc));
                float edgeAtten = smoothstep(0.08, 0.30, qLuma);
                shade += 0.026 * w * edgeAtten;
            }
            else if (d.y <= 0.1)
            {
                float height = actorHeight(tag);
                float footWeight = 1.0 - smoothstep(0.0, 5.0, height);
                shade += 0.052 * w * footWeight;
            }
        }
    }
    return min(shade, 0.18) * darkGate * max(modParams.x, 0.0);
}

// A wave cannot cast a wall shadow on the next wave. Require opaque
// ground and the reflection palette at both ends, preserving silhouettes,
// deck planks and raised posts even on the same shoreline.
bool waveSurface(float tag, float3 paint)
{
    return tag > 254.5 / 255.0 && evalWaterMask(paint) > 0.02;
}

bool waveBlocker(float2 p, float tag)
{
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    return inLightView(p) && waveSurface(tag, colorAt(floor(p) + 0.5, maskToSrc));
}

float traceRaymarchUmbra(float2 p, float centerDepth, float2 baseDir, float shadowLen, int budget,
                         bool projectedActors, bool water)
{
    float2 dirStep = -baseDir * rsqrt(max(dot(baseDir, baseDir), 1e-8));
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    // Symmetric cones follow the scene without screen-space dither.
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
            float tag = surface(q).a;
            if (tag < 0.1)
                break;
            bool hit = (tag > 0.9 && tag < 0.98) ||
                       (tag <= 0.9 && !projectedActors &&
                        actorHeight(tag) <= dist * 1.7 + 3.0);
            if (!hit && hasDepth)
            {
                float dS = sampleViewDepth(q);
                if (dS > 0.0 && dS < centerDepth * (1.0 - 0.010) &&
                    dS > centerDepth * kUmbraMinDepthFrac && !(water && waveBlocker(q, tag)))
                    hit = true;
            }
            if (hit)
                coneOcc += (1.0 - float(i) * invSteps) * lightViewFade(q, 3.0);
        }
        occ += coneOcc * invSteps;
    }
    return clamp(occ * 0.28 * 0.55, 0.0, 0.30);
}

#if LIGHT_AO_VIS_MRT
// A depth buffer measures the front surface only. Bound its thickness to keep a
// foreground ledge from extending indefinitely behind a ray through another floor.
float shadowBlocker(float2 q, float tag, float rayZ, float pixelZ, float thickness,
                    float receiverFoot, float receiverZ, float planeInvZ, inout int budget)
{
    if (int(tag * 255.0 + 0.5) == 253)
        return 0.0;
    if (tag < 0.9)
    {
        float height = clamp(actorHeight(tag), 0.0, 60.0);
        float2 center = q + (0.5 - frac(q + maskRect.xy));
        // A ray may leave and reenter a painted limb. Parts of one flat
        // billboard share an exact R16 depth, even when their foot rows differ.
        float support = sampleActorDepth(center);
        if (support > 0.0 ? support == receiverZ : abs(center.y + height - receiverFoot) < 1.5)
            return 0.0;
        if (support <= 0.0)
            support = floorSupportDepth(resolveSpriteFloorSupport(spriteSupport(center, height)));
        if (support <= 0.0)
            return 0.0;
        // A billboard has coverage up to its painted silhouette and a thin foot plane.
        float delta = abs(rayZ - support);
        return (1.0 - smoothstep(2.0 * pixelZ, max(5.0 * pixelZ, thickness), delta)) *
               (1.0 - smoothstep(48.0, 60.0, height));
    }

    float z = sampleViewDepth(q);
    // Both endpoints can round away from one another in R16_FLOAT.
    float bias = max(traceParams.z * pixelZ, rayZ * 0.001);
    float dz = rayZ - z;
    // A neighbouring centre can sit in front of the ray on the same
    // incline, especially near the viewport boundary where fitting stops.
    if (z <= 0.0 || dz <= bias || dz >= thickness || z * planeInvZ >= 0.999)
        return 0.0;
    // Only the continuous surface fit spends a refinement. A spell or a
    // rejected candidate must leave the wall behind it testable.
    --budget;
    dz = rayZ - continuousDepth(q, z);
    return smoothstep(bias, bias + 0.75 * pixelZ, dz) *
           (1.0 - smoothstep(thickness * 0.75, thickness, dz));
}

// The two flanks of the penumbra reuse the central hit's support plane.
// A sample crossing a texel boundary gradually exchanges blocker coverage.
// Never interpolate depth through a wall or a gap.
float shadowCoverage(float2 q, float tag, float foot, float rayZ, float pixelZ, float thickness)
{
    if (!inLightView(q))
        return 0.0;
    float2 at = q - 0.5;
    float2 base = floor(at);
    float2 uv = (floor(maskRect.xy + 0.5) + base + 1.0) / float2(texSize2D(mask));
    float4 coverage = gatherCoverage(mask, uv);
    float4 w = footprintWeights(frac(at));
    if (tag < 0.9)
        return dot(w, poseFootprint(coverage, base.y, foot));
    const int channel = 0;
    float4 z = spirv_asm { result:$$float4 = OpImageGather $texDepth $uv $channel; };
    float4 dz = rayZ - z;
    float bias = max(traceParams.z * pixelZ, rayZ * 0.001);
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

// Four adjacent depth cells form one broad-phase test. March along the dominant
// image axis so a narrow wall cannot fall between equally spaced ray centres.
// A depth candidate still needs the mask, slope and penumbra checks below.
uint solidStepMask(float2 p, LightRay ray, float invZ, float planeSlope, float first, float stride, float width)
{
    float4 t = first + stride * float4(0.0, 1.0, 2.0, 3.0);
    float4 x = p.x + t * ray.axis.x;
    float4 y = p.y + t * ray.axis.y;
    float4 z = float4(sampleViewDepth(float2(x.x, y.x)), sampleViewDepth(float2(x.y, y.y)),
                      sampleViewDepth(float2(x.z, y.z)), sampleViewDepth(float2(x.w, y.w)));
    float4 rayInvZ = invZ + ray.invZSlope * t;
    float4 testInvZ = max(rayInvZ, invZ + planeSlope * t);
    float4 dz = (1.0 - z * testInvZ) * rayInvZ;
    float4 bias = testInvZ * max(traceParams.z / viewParams.z, 0.001);
    float4 limit = testInvZ * width;
    if (all(z > 0.0) && all((dz <= bias) | (dz >= limit)))
        return t.w >= ray.lengthPx ? kEndOfRay : 0u;
    uint4 hits = select((t < ray.lengthPx) & (z > 0.0) & (dz > bias) & (dz < limit),
                        uint4(1, 2, 4, 8), uint4(0));
    uint mask = hits.x | hits.y | hits.z | hits.w;
    if (any(z <= 0.0))
    {
        [unroll]
        for (int j = 0; j < 4; ++j)
        {
            if (z[j] <= 0.0 && t[j] < ray.lengthPx)
            {
                if (surface(float2(x[j], y[j])).a < 0.1)
                    return (mask & ((1u << uint(j)) - 1u)) | kMissingSurface;
            }
        }
    }
    return t.w >= ray.lengthPx ? (mask | kEndOfRay) : mask;
}

float traceLightRay(float2 p, float z, float receiverFoot, float2 slope, LightRay ray, int budget,
                    bool solidReceiver, bool water, bool steering = false)
{
    if (ray.lengthPx < 1.0)
        return 0.0;
    float major = max(abs(ray.axis.x), abs(ray.axis.y));
    float cell = 1.0 / major;
    // Each group checks four adjacent cells. Flat floor spends no
    // refinement budget. Only a distant indoor key needs the extra reach.
    int steps = solidReceiver ? min((steering ? kRoomKeyGroups : 3) * budget,
                                     int(ceil(ray.lengthPx * major * 0.25)))
                              : min(budget, int(ceil(ray.lengthPx)));
    float stride = ray.lengthPx / float(steps);
    float invZ = 1.0 / z;
    float invFocal = 1.0 / viewParams.z;
    // The camera-facing half-space of the receiver bounds the depth comparison.
    // A ray entering the back of a wall must not turn that entire wall into a
    // blocker. Reciprocal depth is affine across a projected planar surface.
    // Two R16_FLOAT samples can round apart by one unit across the four-pixel
    // baseline. A viewport edge shortens one side. Include both projected axes.
    float2 edge = min(p, maskRect.zw - p);
    float2 span = select(edge < 2.0, float2(2.0), float2(4.0));
    float quantization = dot(abs(ray.axis), 1.0 / span) * (1.0 / 1024.0);
    // The lifted room key can cross many more cells than a contact ray.
    // Bound the fit error so it cannot hide a wall at the far end of that path.
    if (steering)
        quantization = min(quantization, 0.004 / ray.lengthPx);
    float widthLimit = steering ? 0.18 : 0.06;
    float planeSlope = (quantization - dot(slope, ray.axis)) * invZ;
    float previous = z;
    for (int i = 0; i < steps; ++i)
    {
        uint mask = 1u;
        float base = (float(i) + 0.75) * stride;
        if (solidReceiver)
        {
            if (budget <= 0)
                break;
            base = (float(i * 4) + 1.0) * cell;
            mask = solidStepMask(p, ray, invZ, planeSlope, base, cell, widthLimit);
        }
        // Visit candidates in ray order. A gap terminates the search after
        // all valid samples on the near side have been considered.
        while (mask != 0u)
        {
            if (mask == kMissingSurface)
                return steering ? 1.0 : 0.0;
            if (mask == kEndOfRay || (solidReceiver && budget <= 0))
                return 0.0;
            uint j = uint(firstbitlow(mask));
            mask &= mask - 1u;
            float travel = solidReceiver ? base + float(j) * cell : base;
            float2 q = p + ray.axis * travel;
            float invRayZ = invZ + ray.invZSlope * travel;
            if (any(q < 0.5) || any(q > maskRect.zw - 0.5) || invRayZ <= 0.0)
                return 0.0;
            float rayZ = 1.0 / invRayZ;
            float pixelZ = rayZ * invFocal;
            float thickness = steering
                ? rayZ * widthLimit
                : min(rayZ * 0.06, max(12.0 * pixelZ, abs(rayZ - previous) + 3.0 * pixelZ));
            previous = rayZ;
            float tag = surface(q).a;
            if (tag < 0.1)
                return 0.0;
            if (tag < 0.9 && solidReceiver)
                continue;
            // Once the ray leaves this silhouette, another actor at the same
            // screen Y can still occlude it.
            if (tag >= 0.9)
                receiverFoot = -1000.0;
            float compareZ = tag < 0.9 ? rayZ : 1.0 / max(invRayZ, invZ + planeSlope * travel);
            float2 sampleOffset = 0.5 - frac(maskRect.xy + q);
            float nearestPlane = invZ * (1.0 - dot(slope, q + sampleOffset - p) + quantization * travel);
            float hit = shadowBlocker(q, tag, compareZ, pixelZ, thickness, receiverFoot, z, nearestPlane, budget);
            if (hit <= 0.0)
                continue;
            if (water && waveBlocker(q, tag))
                continue;

            // The broad indoor key has no direct penumbra beyond the lamp pool.
            // Keep the entire depth path valid up to the face of the emitter.
            if (steering)
                return hit * smoothstep(0.0, 2.0, ray.lengthPx - travel);
            // Projected blocker search. The local radius grows with receiver-to-blocker
            // distance divided by blocker-to-light distance. The sun uses its angular size.
            float width = ray.emitterDistance > 0.0
                              ? ray.spread * travel / max(ray.emitterDistance - travel, 0.5)
                              : ray.spread * travel * rayZ * invZ;
            float radius = min(width * clamp(shadowParams.y, 0.25, 3.0), 5.0);
            float fade = lightViewFade(q, 3.0) *
                         (1.0 - smoothstep(0.78 * ray.lengthPx, ray.lengthPx, travel));
            // Integrate over the receiver pixel even at contact. There is no
            // point-sampled interval as the emitter approaches the caster.
            float2 side = float2(-ray.axis.y, ray.axis.x) * sqrt(0.25 + 0.55 * radius * radius);
            float foot = spriteFootRow(q.y, actorHeight(tag));
            // A depth test identifies a possible occluder. Its projected
            // coverage, including the middle of the penumbra, varies continuously.
            float2 at = q + (maskRect.xy - floor(maskRect.xy + 0.5));
            float middle = shadowCoverage(at, tag, foot, compareZ, pixelZ, thickness);
            float flank = shadowCoverage(at + side, tag, foot, compareZ, pixelZ, thickness) +
                          shadowCoverage(at - side, tag, foot, compareZ, pixelZ, thickness);
            float shoulder = lerp(0.18, 0.30, smoothstep(0.0, 1.75, radius));
            return min(hit, middle + (flank - 2.0 * middle) * shoulder) * fade;
        }
    }
    return 0.0;
}

// Blockers are independent of shadow opacity and of the caster pose.
// The same depth rays attenuate the steering weights and the final lamp light.
float4 traceLightBlockers(float2 p, float z, float tag, int budget, bool water,
                          out float3 steeringBlockers)
{
    steeringBlockers = 0.0;
    float receiverFoot = -1000.0;
    if (tag < 0.9)
    {
        float height = clamp(actorHeight(tag), 0.0, 60.0);
        receiverFoot = p.y + height;
        if (z <= 0.0)
            z = spriteSupportDepth(p, height);
    }
    if (z <= 0.0)
        return 0.0;

    float4 blocked = 0.0;
    float reach = min(traceParams.w, length(maskRect.zw));
    if (volume.w > 0.5)
        reach = min(reach, 16.0);
    float2 slope = tag < 0.9 ? float2(0.0, 0.0) : planeGradient(p, z, 2.0);
    // For a unit view-space direction D, screen displacement is
    // (f * D.xy - (p - principal) * D.z) * travelView / Z(travelView).
    float2 projected = viewParams.z * keyDirRadius.xy - (p - viewParams.xy) * keyDirRadius.z;
    float speed = length(projected);
    if (speed > 0.001)
    {
        LightRay ray;
        ray.axis = projected / speed;
        ray.lengthPx = reach;
        ray.invZSlope = -keyDirRadius.z / (speed * z);
        ray.spread = max(keyDirRadius.w, 0.0) * viewParams.z / speed;
        ray.emitterDistance = 0.0;
        blocked.x = traceLightRay(p, z, receiverFoot, slope, ray, budget, tag >= 0.9, water);
    }
    int count = clamp(int(traceParams.x + 0.5), 0, 3);
    for (int i = 0; i < count; ++i)
    {
        float4 light = localPosZR[i];
        if (light.z <= 0.0 || light.w <= 0.0 || localParams[i].x <= 0.0)
            continue;
        float3 delta = toLocalLight(p, z, light, viewParams);
        float range2 = dot(delta, delta) / (light.w * light.w);
        float2 toSource = light.xy - p;
        bool room = tag >= 0.9 && roomKeyWeight(toSource, range2, localParams[i].z) > 0.0;
        if (range2 >= 1.0 && !room)
            continue;
        bool steering = room && range2 >= 1.0;
        // A table can shadow the floor without hiding its candle from the
        // standing actor. Probe the room key at the lower part of the torso.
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
        ray.spread = max(localParams[i].y, 0.0);
        ray.emitterDistance = dist;
        // Solid receivers share the grounded silhouette. Tracing a billboard
        // again would paint a second upright shape across walls and ledges.
        float hit = traceLightRay(start, z, receiverFoot, slope, ray, budget, tag >= 0.9,
                                  water, steering);
        blocked[i + 1] = hit * (1.0 - smoothstep(0.70, 1.0, range2));
        steeringBlockers[i] = room ? hit : blocked[i + 1];
    }
    return blocked;
}

float4 lightVisibility(float4 blocked, float2 p, float z, float cast, float fade,
                       float2 direction, float silhouette)
{
    if (volume.w > 0.5)
        cast *= 0.58;
    if (hasKey())
        blocked.x = max(blocked.x, silhouette);
    if (silhouette > 0.0 && z > 0.0)
    {
        int count = clamp(int(traceParams.x + 0.5), 0, 3);
        for (int i = 0; i < count; ++i)
        {
            float4 light = localPosZR[i];
            if (light.z <= 0.0 || light.w <= 0.0 || localParams[i].x <= 0.0 ||
                length(light.xy - p) < 1.0)
                continue;
            float3 delta = toLocalLight(p, z, light, viewParams);
            float range2 = dot(delta, delta) / (light.w * light.w);
            float2 away = awayFromEmitter(delta);
            float norm2 = dot(away, away) * dot(direction, direction);
            float alignment = saturate(dot(away, direction) * rsqrt(max(norm2, 1e-4)));
            float hit = silhouette * alignment;
            blocked[i + 1] = max(blocked[i + 1], hit * (1.0 - smoothstep(0.70, 1.0, range2)));
        }
    }
    return 1.0 - saturate(blocked * cast) * fade;
}
#endif

float beamDust(float2 p)
{
    // One stable particle per cell, advected with the map and the guest clock.
    float t = extra.z * (1.0 / 30.0);
    float2 anchor = volume.xy - float2(extra.y * 60.0, 0.0);
    float2 q = (p - anchor + float2(-1.25, 2.5) * t) / 13.0;
    float2 rnd = hash22(floor(q));
    float phase = rnd.y * kTwoPi + t * 0.72;
    float2 center = 0.22 + 0.56 * rnd + float2(0.11 * sin(phase), 0.06 * cos(phase));
    float2 d = (frac(q) - center) * 13.0;
    return (1.0 - smoothstep(0.04, 1.5, dot(d, d))) * (0.7 + 0.3 * sin(phase));
}

float3 traceEmitterVolumetrics(float2 p, float centerDepth)
{
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    bool details = hasDioramaDetails();
    bool local = domLightParams.y > 0.01 &&
                 (!details || distance(p, shadowMapParams.zw) < domLightParams.x);
    float2 target = local ? shadowMapParams.zw : (p + float2(0.0, -18.0));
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
        float4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        if (tap.a < 0.9 || (details && tap.a < 0.98 && max3(tap.rgb) < 0.02))
            vis *= 0.62;
        if (hasDepth)
        {
            float dS = sampleViewDepth(q);
            if (dS > 0.0 && dS < centerDepth * (1.0 - 0.018))
                vis *= 0.55;
        }
        float peak = max3(tap.rgb);
        float emitW = weightedEmission(tap.a) ? 1.0 : smoothstep(0.65, 0.95, peak);
        acc += srgbToLinear(tap.rgb) * emitW * vis * (1.0 - f * 0.45);
    }
    float3 beam = min(acc * (0.016 * phaseW), float3(0.042, 0.042, 0.042));
    if (details && params.x > 0.0)
    {
        // The visibility-tested probe field includes local lamps as well as sprite emitters.
        float2 radMax = ceil(maskRect.zw / params.x) - 0.5;
        float2 uv = clamp(p / params.x, 0.5, radMax) / float2(texSize2D(radiance));
        float3 incident = radiance.SampleLevel(uv, 0.0).rgb;
        float peak = max3(incident);
        float falloff = local ? 1.0 - smoothstep(0.4, 1.0, dE / max(domLightParams.x, 1.0)) : 0.0;
        float phase = lerp(0.28, phaseW, falloff) * vis * smoothstep(0.008, 0.09, peak);
        beam += incident * (phase * 0.08 / (1.0 + 2.0 * peak));
        if (volume.z > 0.0 && max3(beam) > 0.0005)
            beam *= 1.0 + 2.4 * volume.z * beamDust(p);
    }
    return beam;
}
