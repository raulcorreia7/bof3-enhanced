// Ambient occlusion, contact shadows, 2.5D PCSS shadow maps, raymarch umbra, and volumetrics.
// Requires LightAoUbo/LightAoModUbo, radiance/mask/scene/texDepth, light_coverage.glsl,
// color_space.glsl, shader_noise.glsl, light_surface.glsl, and depth_normals.glsl.

const float kDefaultSunAzimuth = 0.95;

// XeGTAO-inspired horizon sweep in linear view-space depth (guarded strictly for depth > 0.0).
float horizonGtao(vec2 p, float centerDepth)
{
    const vec2 dirs[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2( 0.7071, -0.7071), vec2(-0.7071, -0.7071),
        vec2( 0.7071,  0.7071), vec2(-0.7071,  0.7071));
    float occ = 0.0;
    float aoRadiusMul = shadowParams.z > 0.0 ? clamp(shadowParams.z, 0.5, 2.0) : 1.0;
    float radiusScale = max(centerDepth * 0.08 * aoRadiusMul, 1e-3);
    for (int i = 0; i < 8; ++i)
    {
        float maxSin = 0.0;
        for (int s = 1; s <= 2; ++s)
        {
            float dist = float(s) * 2.0 * aoRadiusMul;
            float d = sampleViewDepth(p + dirs[i] * dist);
            if (d <= 0.0)
                continue;
            float dz = centerDepth - d;
            if (dz <= 0.0)
                continue;
            float atten = 1.0 - smoothstep(radiusScale, radiusScale * 4.0, dz);
            float sinH = (dz / sqrt(dz * dz + dist * dist * 1e-4)) * atten;
            maxSin = max(maxSin, sinH);
        }
        occ += maxSin;
    }
    return clamp(occ * (0.28 / 8.0), 0.0, 0.28);
}

vec3 lightAt(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 probe = clamp(p / params.x, vec2(0.5), radMax);
    return textureLod(radiance, probe * invRadSize, 0.0).rgb;
}

float energy(vec2 p, vec2 radMax, vec2 invRadSize)
{
    return max3(lightAt(p, radMax, invRadSize));
}

vec2 shadowDirection(vec2 p, int flags, vec2 radMax, vec2 invRadSize, out float strength,
                     out float shadowLen)
{
    bool longShadow = (flags & 1) != 0;
    float yaw = extra.y;
    shadowLen = longShadow ? 1.05 : 0.72;
    vec2 worldDir;
    if (modParams.w > 0.5)
    {
        float sunAz = modParams.z;
        float sunAlt = sin(sunAz);
        worldDir = vec2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= mix(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    else if (extra.x >= 0.0)
    {
        float sunAz = extra.x * kTwoPi;
        float sunAlt = sin(sunAz);
        // Tilted ecliptic in world XZ so dawn casts ESE, noon short south, and dusk WSW.
        worldDir = vec2(cos(sunAz) * 0.92, 0.56 + 0.28 * sunAlt);
        shadowLen *= mix(1.08, 0.58, smoothstep(-0.25, 0.85, sunAlt));
    }
    else
    {
        // Chosen so BoF3's default 45-degree camera yaw projects a classic diagonal shadow.
        worldDir = vec2(0.92, 0.10);
    }
    float cy = cos(yaw);
    float sy = sin(yaw);
    vec2 dir = vec2(worldDir.x * cy - worldDir.y * sy,
                    (worldDir.x * sy + worldDir.y * cy) * 0.64);
    strength = 0.0;
    if (params.x > 0.0)
    {
        vec2 dxNear = vec2(6.0, 0.0);
        vec2 dyNear = vec2(0.0, 6.0);
        vec2 dxFar = vec2(14.0, 0.0);
        vec2 dyFar = vec2(0.0, 12.0);
        vec2 gNear = vec2(energy(p - dxNear, radMax, invRadSize) -
                              energy(p + dxNear, radMax, invRadSize),
                          energy(p - dyNear, radMax, invRadSize) -
                              energy(p + dyNear, radMax, invRadSize));
        vec2 gFar = vec2(energy(p - dxFar, radMax, invRadSize) -
                             energy(p + dxFar, radMax, invRadSize),
                         energy(p - dyFar, radMax, invRadSize) -
                             energy(p + dyFar, radMax, invRadSize));
        vec2 gradient = gNear * 0.60 + gFar * 0.40;
        float contrast = length(gradient);
        strength = smoothstep(0.0015, 0.025, contrast);
        vec2 localDir = gradient / max(contrast, 1e-4);
        localDir.y *= 0.55;
        dir = mix(dir, localDir, strength * 0.92);
    }
    return dir;
}

float contact(vec2 p, int flags, vec2 radMax, vec2 invRadSize)
{
    bool longShadow = (flags & 1) != 0;
    float shadowSoftness = clamp(shadowParams.y > 0.0 ? shadowParams.y : 1.0, 0.25, 3.0);
    float strength;
    float shadowLen;
    vec2 baseDir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen);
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
        vec2 rdir = vec2(baseDir.x * c0 - baseDir.y * s0, baseDir.x * s0 + baseDir.y * c0);

        for (int i = 1; i <= taps; ++i)
        {
            float fracH = float(i) * invTaps;
            float h = max(0.35, (float(i) - 0.75 + 0.5 * ign) * stepStride);
            rdir = vec2(rdir.x * cStep - rdir.y * sStep, rdir.x * sStep + rdir.y * cStep);
            vec2 slope = vec2(rdir.x * shadowLen, max(0.32, 1.0 + rdir.y * shadowLen));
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

float occlusion(vec2 p, vec3 base, vec2 maskToSrc)
{
    const vec2 dirs[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2( 0.7071, -0.7071), vec2(-0.7071, -0.7071),
        vec2( 0.7071,  0.7071), vec2(-0.7071,  0.7071));
    float baseLuma = luma709(base);
    float darkGate = smoothstep(0.05, 0.22, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float shade = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        vec2 d = dirs[i];
        float radialW = (i < 4) ? 1.0 : 0.65;
        for (int r = 1; r <= 2; ++r)
        {
            float dist = float(r) * 1.25;
            vec2 q = p + d * dist;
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

vec3 shafts(vec2 p, int flags, vec2 maskToSrc)
{
    bool battle = (flags & 16) != 0;
    float reactive = clamp(shadowParams.w, 0.0, 1.0);
    float t = extra.z * 0.05;
    float drift = reactive > 0.001
                      ? (0.075 * sin(t * 0.31 + extra.y * 0.7) + 0.038 * sin(t * 0.73 + 1.4)) *
                            reactive
                      : 0.0;
    float azimuth =
        (modParams.w > 0.5 ? modParams.z
                           : (extra.x >= 0.0 ? extra.x * kTwoPi : kDefaultSunAzimuth)) +
        extra.y + drift;
    vec2 dir = vec2(clamp(cos(azimuth) * 1.15, -1.2, 1.2), -2.0);
    float beamWave = reactive > 0.001
                         ? (0.82 + 0.18 * (0.62 * sin((p.x * cos(azimuth) + p.y * 0.28) * 0.09 +
                                                      t * 0.47 + extra.y * 3.0) +
                                           0.38 * sin((p.x * 0.15 - p.y * 0.06) + t * 0.29)))
                         : 1.0;
    float reactiveGain = mix(1.0, beamWave, reactive);
    vec3 scatter = vec3(0.0);
    float visibility = 1.0;
    float battleAtten = battle ? 0.25 : 1.0;
    for (int i = 1; i <= 10; ++i)
    {
        vec2 q = p + dir * float(i);
        vec4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        float peak = max3(tap.rgb);
        float emitGate = battle ? smoothstep(0.72, 0.96, peak) : smoothstep(0.62, 0.92, peak);
        if (weightedEmission(tap.a))
            emitGate = 1.0;
        scatter += visibility * srgbToLinear(tap.rgb) * emitGate * battleAtten;
        float luma = luma709(colorAt(q, maskToSrc));
        visibility *= smoothstep(0.02, 0.14, luma) * (tap.a < 0.9 ? 0.52 : 0.90);
        if (visibility < 0.04)
            break;
    }
    return min(scatter * 0.018 * params.z * max(modParams.y, 0.0) * reactiveGain, vec3(0.05));
}

float traceShadowMap25D(vec2 p, float centerDepth, int flags, vec2 radMax, vec2 invRadSize)
{
    float strength = 0.0;
    float shadowLen = 0.0;
    vec2 baseDir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen);
    vec2 dirStep = -normalize(baseDir + vec2(1e-4, 0.0));
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    float ign = interleavedGradientNoise(p);

    float blockerSum = 0.0;
    float blockerCount = 0.0;
    float dirOcc = 0.0;
    for (int i = 1; i <= 8; ++i)
    {
        float dist = (float(i) * 2.0 + (ign - 0.5) * 0.9) * shadowLen;
        vec2 q = p + dirStep * dist;
        float tag = surface(q).a;
        if (tag < 0.1)
            break;
        bool blocked = false;
        if (hasDepth)
        {
            float dSample = sampleViewDepth(q);
            if (dSample > 0.0 && dSample < centerDepth - 0.012)
                blocked = true;
        }
        if (tag > 0.9 && tag < 0.98)
            blocked = true;
        else if (tag <= 0.9 && actorHeight(tag) <= dist * 1.65 + 4.0)
            blocked = true;
        if (blocked)
        {
            blockerSum += float(i);
            blockerCount += 1.0;
            dirOcc += 1.0 - float(i - 1) * 0.095;
        }
    }
    float dirShadow = 0.0;
    if (blockerCount > 0.5)
    {
        float avgBlockerDist = blockerSum / blockerCount;
        float penumbra = clamp((avgBlockerDist - 1.0) * 0.22, 0.0, 1.0);
        float density = mix(1.0, 0.62, penumbra);
        dirShadow = min((dirOcc / 8.0) * 0.58 * density, 0.30);
    }

    float ptShadow = 0.0;
    if (domLightParams.y > 0.01 && domLightParams.x > 8.0)
    {
        vec2 toLight = shadowMapParams.zw - p;
        float distToLight = length(toLight);
        if (distToLight > 3.0 && distToLight < domLightParams.x)
        {
            vec2 lStep = toLight / distToLight;
            float maxMarch = min(distToLight - 2.0, 22.0);
            float ptOcc = 0.0;
            for (int i = 1; i <= 8; ++i)
            {
                float frac = float(i) / 8.0;
                vec2 q = p + lStep * (frac * maxMarch);
                float tag = surface(q).a;
                if (tag < 0.1)
                    break;
                bool occ = (tag >= 0.1 && tag < 0.9);
                if (!occ && hasDepth)
                {
                    float dSample = sampleViewDepth(q);
                    if (dSample > 0.0 && dSample < centerDepth - 0.012)
                        occ = true;
                }
                if (occ)
                    ptOcc += (1.0 - frac * 0.65);
            }
            float falloff = 1.0 - smoothstep(0.25, 1.0, distToLight / domLightParams.x);
            ptShadow = min((ptOcc / 6.0) * 0.28 * falloff * clamp(domLightParams.y, 0.0, 1.2), 0.26);
        }
    }
    return clamp(max(dirShadow, ptShadow) * shadowMapParams.x, 0.0, 0.36);
}

float traceRaymarchUmbra(vec2 p, float centerDepth, int flags, vec2 radMax, vec2 invRadSize)
{
    float strength = 0.0;
    float shadowLen = 0.0;
    vec2 baseDir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen);
    vec2 dirStep = -normalize(baseDir + vec2(1e-4, 0.0));
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    float ign = interleavedGradientNoise(p);
    float occ = 0.0;
    for (int c = 0; c < 2; ++c)
    {
        float ang = (c == 0 ? -0.22 : 0.22) + (ign - 0.5) * 0.14;
        float cs = cos(ang);
        float sn = sin(ang);
        vec2 cdir = vec2(dirStep.x * cs - dirStep.y * sn, dirStep.x * sn + dirStep.y * cs);
        float coneOcc = 0.0;
        for (int i = 1; i <= 12; ++i)
        {
            float dist = float(i) * 1.55 * max(shadowLen, 0.55);
            vec2 q = p + cdir * dist;
            float tag = surface(q).a;
            if (tag < 0.1)
                break;
            bool hit = (tag > 0.9 && tag < 0.98) ||
                       (tag <= 0.9 && actorHeight(tag) <= dist * 1.7 + 3.0);
            if (!hit && hasDepth)
            {
                float dS = sampleViewDepth(q);
                if (dS > 0.0 && dS < centerDepth - 0.010)
                    hit = true;
            }
            if (hit)
                coneOcc += (1.0 - float(i - 1) / 13.0);
        }
        occ += coneOcc / 12.0;
    }
    return clamp(occ * 0.28 * max(shadowMapParams.x, 0.55), 0.0, 0.30);
}

vec3 traceEmitterVolumetrics(vec2 p, float centerDepth, vec2 maskToSrc)
{
    bool hasDepth = shadowMapParams.y > 0.5 && centerDepth > 0.0;
    vec2 target = domLightParams.y > 0.01 ? shadowMapParams.zw : (p + vec2(0.0, -18.0));
    vec2 toE = target - p;
    float dE = length(toE);
    vec2 dir = dE > 1.0 ? (toE / dE) : vec2(0.0, -1.0);
    float maxLen = domLightParams.y > 0.01 ? min(dE, 28.0) : 20.0;
    const float g = 0.62;
    float mu = clamp(-dir.y, -1.0, 1.0);
    float hg = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 0.12), 1.5);
    float phaseW = clamp(hg * 0.35, 0.25, 1.35);
    vec3 acc = vec3(0.0);
    float vis = 1.0;
    for (int i = 1; i <= 8; ++i)
    {
        float f = float(i) / 8.0;
        vec2 q = p + dir * (f * maxLen);
        vec4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        if (tap.a < 0.9)
            vis *= 0.62;
        if (hasDepth)
        {
            float dS = sampleViewDepth(q);
            if (dS > 0.0 && dS < centerDepth - 0.018)
                vis *= 0.55;
        }
        float peak = max3(tap.rgb);
        float emitW = weightedEmission(tap.a) ? 1.0 : smoothstep(0.65, 0.95, peak);
        acc += srgbToLinear(tap.rgb) * emitW * vis * (1.0 - f * 0.45);
    }
    return min(acc * (0.016 * phaseW), vec3(0.042));
}
