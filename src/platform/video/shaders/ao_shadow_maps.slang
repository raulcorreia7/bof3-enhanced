// Ambient occlusion, contact shadows, raymarch umbra, and emitter volumetrics.
// Requires LightAoUbo/LightAoModUbo, radiance/mask/scene/texDepth, light_coverage,
// color_space, shader_noise, light_surface.slang, and depth_normals.slang.

float horizonOccluder(float d, float center, float radius, float span)
{
    if (d <= 0.0)
        return 0.0;
    // One half-float quantisation step of bias prevents flat surfaces from self-shadowing.
    float dz = max(center - d - center * 0.001, 0.0);
    float atten = 1.0 - smoothstep(radius, radius * 3.5, dz);
    return dz * rsqrt(dz * dz + span * span) * atten;
}

// Opposing-slice horizon visibility in linear view depth.
float horizonGtao(float2 p, float centerDepth)
{
    static const float kSliceCount = 4.0;
    static const float kPiOverSlices = 3.14159265 / kSliceCount;
    float ign = interleavedGradientNoise(p);
    float occ = 0.0;
    float aoRadiusMul = shadowParams.z > 0.0 ? clamp(shadowParams.z, 0.5, 2.0) : 1.0;
    float radiusScale = max(centerDepth * 0.08 * aoRadiusMul, 1e-3);
    for (int i = 0; i < 4; ++i)
    {
        float sliceAngle = (float(i) + ign) * kPiOverSlices;
        float2 dir = float2(cos(sliceAngle), sin(sliceAngle));
        float maxSinPos = 0.0;
        float maxSinNeg = 0.0;
        for (int s = 1; s <= 2; ++s)
        {
            float dist = float(s) * 2.0 * aoRadiusMul;
            float span = dist * centerDepth / max(shadowMapParams.x, 1.0);
            float dPos = sampleViewDepth(p + dir * dist);
            float dNeg = sampleViewDepth(p - dir * dist);
            // A continuous incline produces equal and opposite depth changes.
            if (dPos > 0.0 && dNeg > 0.0 && dPos + dNeg >= centerDepth * 1.998)
                continue;
            maxSinPos = max(maxSinPos, horizonOccluder(dPos, centerDepth, radiusScale, span));
            maxSinNeg = max(maxSinNeg, horizonOccluder(dNeg, centerDepth, radiusScale, span));
        }
        occ += 0.5 * (maxSinPos + maxSinNeg);
    }
    return clamp(occ * (0.28 / kSliceCount), 0.0, 0.28);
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

float2 shadowDirection(float2 p, int flags, float2 radMax, float2 invRadSize, out float strength,
                       out float shadowLen)
{
    bool longShadow = (flags & 1) != 0;
    float yaw = extra.y;
    shadowLen = longShadow ? 1.05 : 0.72;
    float2 worldDir;
    if (modParams.w > 0.5)
    {
        float sunAz = modParams.z;
        float sunAlt = sin(sunAz);
        worldDir = float2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= lerp(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    else if (extra.x >= 0.0)
    {
        float sunAz = extra.x * kTwoPi;
        float sunAlt = sin(sunAz);
        // Tilted ecliptic in world XZ so dawn casts ESE, noon short south, and dusk WSW.
        worldDir = float2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= lerp(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    else
    {
        // Chosen so BoF3's default 45-degree camera yaw projects a classic diagonal shadow.
        worldDir = float2(0.92, 0.10);
    }
    float cy = cos(yaw);
    float sy = sin(yaw);
    float2 dir = float2(worldDir.x * cy - worldDir.y * sy,
                        (worldDir.x * sy + worldDir.y * cy) * 0.64);
    strength = 0.0;
    if (params.x > 0.0)
    {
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
        strength = smoothstep(0.0015, 0.025, contrast);
        float2 localDir = gradient / max(contrast, 1e-4);
        localDir.y *= 0.55;
        dir = lerp(dir, localDir, strength * 0.92);
    }
    return dir;
}

float contact(float2 p, int flags, float2 radMax, float2 invRadSize)
{
    bool longShadow = (flags & 1) != 0;
    float shadowSoftness = clamp(shadowParams.y > 0.0 ? shadowParams.y : 1.0, 0.25, 3.0);
    float strength;
    float shadowLen;
    float2 baseDir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen);
    float ign = interleavedGradientNoise(p);
    int rays = longShadow ? 3 : 2;
    int taps = longShadow ? 22 : 12;
    float invTaps = 1.0 / float(taps);
    float stepStride = longShadow ? 1.35 : 1.05;
    float coverage = 0.0;
    float relief = 0.0;

    for (int r = 0; r < rays; ++r)
    {
        float rayFrac = (float(r) + 0.5) / float(rays) - 0.5;
        float rayAngle = rayFrac + (ign - 0.5) * (0.65 / float(rays));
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
            float h = max(0.35, (float(i) - 0.75 + 0.5 * ign) * stepStride);
            rdir = float2(rdir.x * cStep - rdir.y * sStep, rdir.x * sStep + rdir.y * cStep);
            float2 slope = float2(rdir.x * shadowLen, max(0.32, 1.0 + rdir.y * shadowLen));
            float tag = surface(p - slope * h).a;
            if (tag < 0.1)
                break;
            float falloff = 1.0 - fracH;
            if (tag > 0.9 && tag < 0.98)
            {
                rayRel += max(0.0, 1.0 - fracH * 1.15);
            }
            else if (tag <= 0.9)
            {
                float height = actorHeight(tag);
                float bandLo = 0.55 + 1.0 * fracH;
                float bandHi = 2.4 + 2.4 * fracH;
                rayCov += (1.0 - smoothstep(bandLo, bandHi, abs(height - h))) * falloff;
            }
        }
        coverage += rayCov;
        relief += rayRel;
    }

    float invRays = 1.0 / float(rays);
    coverage *= invRays;
    relief *= invRays;
    float density = longShadow ? 0.42 : 0.30;
    float silhouette = smoothstep(0.0, 2.8, coverage);
    return (density + 0.08 * strength) * max(silhouette, 0.55 * smoothstep(0.0, 3.2, relief));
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

float traceRaymarchUmbra(float2 p, float centerDepth, int flags, float2 radMax, float2 invRadSize)
{
    float strength = 0.0;
    float shadowLen = 0.0;
    float2 baseDir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen);
    float2 dirStep = -normalize(baseDir + float2(1e-4, 0.0));
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    float ign = interleavedGradientNoise(p);
    float occ = 0.0;
    for (int c = 0; c < 2; ++c)
    {
        float ang = (c == 0 ? -0.22 : 0.22) + (ign - 0.5) * 0.14;
        float cs = cos(ang);
        float sn = sin(ang);
        float2 cdir = float2(dirStep.x * cs - dirStep.y * sn, dirStep.x * sn + dirStep.y * cs);
        float coneOcc = 0.0;
        for (int i = 1; i <= 12; ++i)
        {
            float dist = float(i) * 1.55 * max(shadowLen, 0.55);
            float2 q = p + cdir * dist;
            float tag = surface(q).a;
            if (tag < 0.1)
                break;
            bool hit = (tag > 0.9 && tag < 0.98) ||
                       (tag <= 0.9 && actorHeight(tag) <= dist * 1.7 + 3.0);
            if (!hit && hasDepth)
            {
                float dS = sampleViewDepth(q);
                if (dS > 0.0 && dS < centerDepth * (1.0 - 0.010))
                    hit = true;
            }
            if (hit)
                coneOcc += (1.0 - float(i - 1) / 13.0);
        }
        occ += coneOcc / 12.0;
    }
    return clamp(occ * 0.28 * 0.55, 0.0, 0.30);
}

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
    bool details = shadowParams.w > 0.5;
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
            beam *= 1.0 + 6.0 * volume.z * beamDust(p);
    }
    return beam;
}
