// Field weather, ambient particles, water/planar reflections, detail sharpening, and Oklab grading.
// Requires FieldUbo/FieldModUbo, scene/mask/texDepth, light_surface.slang, light_coverage,
// color_space, and shader_noise.

// Precomputed normalize(float2(-28.0, 138.0)).
static const float2 kRainDir = float2(-0.1988467943, 0.9800305882);

float3 particles(float2 p, float t, int region, float2 cam, float yaw, float aa, float sizeScale)
{
    bool leaf = region == 2;
    bool camp = region == 4;
    if (camp)
    {
        static const float size = 8.0;
        float2 cell = floor(p / size);
        float seed = hash12(cell);
        float age = frac(t * 0.42 + seed);
        float fade = 4.0 * age * (1.0 - age);
        float x = 0.5 + 0.28 * sin(seed * 41.0 + age * 5.0);
        float2 center = (cell + float2(x, 1.0 - age)) * size;
        float d = length(p - center);
        float rad = 1.05 * sizeScale;
        if (d > rad + aa)
            return float3(0.0, 0.0, 0.0);
        float2 origin = float2(center.x, (cell.y + 1.0) * size + 8.0);
        float4 source = surface(origin);
        float emberLo = max(rad * 0.15, rad - aa);
        float ember = 1.0 - smoothstep(emberLo, max(emberLo + 1e-4, rad + aa), d);
        return float3(0.48, 0.19, 0.04) * fade * ember * max(0.0, source.r - source.b);
    }

    float size = leaf ? 44.0 : 34.0;
    float2 vel = region == 6 ? float2(-32.0, 4.0) : (leaf ? float2(8.0, 14.0) : float2(2.5, 4.5));
    float2 camShift = cam - float2(yaw * 60.0, 0.0);
    float2 wp = glslMod(p - camShift - vel * t, size * 64.0);
    float2 cell = floor(wp / size);
    float2 local = wp - cell * size;
    float2 rnd = hash22(cell + float(region) * 17.3);
    float sway = sin(t * (leaf ? 1.8 : 0.9) + rnd.x * kTwoPi);
    float2 center = float2(0.5 + 0.26 * sway, 0.5 + 0.24 * cos(t * 1.1 + rnd.y * kTwoPi)) * size;
    float2 diff = local - center;
    float fade = 0.45 + 0.55 * sin(t * 1.3 + rnd.x * 31.4);
    if (leaf)
    {
        float ang = t * 1.5 + rnd.y * kTwoPi;
        float2 rot = float2(diff.x * cos(ang) - diff.y * sin(ang),
                            diff.x * sin(ang) + diff.y * cos(ang));
        float rad = 1.15 * sizeScale;
        float d = length(float2(rot.x * 0.7, rot.y * 1.45));
        float shapeLo = max(rad * 0.15, rad - aa);
        float shape = 1.0 - smoothstep(shapeLo, max(shapeLo + 1e-4, rad + aa), d);
        return float3(0.14, 0.12, 0.02) * shape * fade;
    }
    float rad = 0.90 * sizeScale;
    float dotLo = max(rad * 0.15, rad - aa);
    float dotShape = 1.0 - smoothstep(dotLo, max(dotLo + 1e-4, rad + aa), length(diff));
    float3 tint = region == 6 ? float3(0.18, 0.15, 0.10) : float3(0.13, 0.12, 0.09);
    return tint * dotShape * fade;
}

float evalWaterMask(float3 c)
{
    float cyanExcess = min(c.g, c.b) - c.r;
    float chroma = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    float luma = luma709(c);
    return smoothstep(0.055, 0.135, cyanExcess) * smoothstep(0.18, 0.30, c.b) *
           smoothstep(0.07, 0.16, chroma) * smoothstep(0.06, 0.14, luma);
}

float2 evalWaterWaveGrad(float2 wp, float t)
{
    // 4 rotated directional wave trains (world-anchored so camera pans never drag ripples).
    static const float2 dirs[4] = {
        float2(0.866, 0.500), float2(-0.629, 0.777),
        float2(0.326, -0.946), float2(-0.940, -0.342)
    };
    static const float freqs[4] = { 0.17, 0.29, 0.43, 0.67 };
    static const float speeds[4] = { 1.05, 1.42, 1.93, 2.51 };
    static const float amps[4] = { 0.42, 0.27, 0.18, 0.11 };
    float2 grad = float2(0.0, 0.0);
    for (int i = 0; i < 4; ++i)
    {
        float phase = dot(wp, dirs[i]) * freqs[i] + t * speeds[i];
        float slope = cos(phase) * amps[i] * freqs[i];
        grad += dirs[i] * slope;
    }
    return grad;
}

float3 evalWaterWaveNormal(float2 wp, float t, float strength)
{
    float2 g = evalWaterWaveGrad(wp, t) * strength;
    return normalize(float3(-g.x, -g.y, 1.0));
}

float voronoiRidge(float2 x, float t)
{
    float2 n = floor(x);
    float2 f = frac(x);
    float f1 = 8.0;
    float f2 = 8.0;
    for (int j = -1; j <= 1; ++j)
    {
        for (int i = -1; i <= 1; ++i)
        {
            float2 g = float2(float(i), float(j));
            float2 rnd = hash22(n + g);
            float2 o = 0.5 + 0.42 * sin(t + kTwoPi * rnd);
            float d = length(g + o - f);
            if (d < f1)
            {
                f2 = f1;
                f1 = d;
            }
            else if (d < f2)
            {
                f2 = d;
            }
        }
    }
    float edge = f2 - f1;
    return 1.0 - smoothstep(0.0, 0.18, edge);
}

float evalCellularCaustics(float2 wp, float t)
{
    float2 uv = wp * 0.042;
    float c0 = voronoiRidge(uv + float2(t * 0.08, -t * 0.05), t * 0.90);
    float c1 = voronoiRidge(uv * 1.43 + float2(-t * 0.06, t * 0.09) + float2(4.7, 2.3), t * 1.15);
    return clamp(pow(c0 * 0.62 + c1 * 0.58, 1.65), 0.0, 1.0);
}

float3 water(float2 p, float t, float3 base, float2 maskToSrc)
{
    float wMask = evalWaterMask(base);
    if (wMask <= 0.002)
        return base;

    // Anchor ripples, caustics, and foam in world-space relative to camera scroll.
    float2 wp = p + camera.xy;
    float3 waveN = evalWaterWaveNormal(wp, t, 2.6);

    // 8-tap soft shoreline openness mask (0 near bank, 1 in open water).
    static const float2 taps[8] = {
        float2(2.0, 0.0), float2(-2.0, 0.0), float2(0.0, 2.0), float2(0.0, -2.0),
        float2(3.5, 3.5), float2(-3.5, 3.5), float2(3.5, -3.5), float2(-3.5, -3.5)
    };
    float openSum = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        float2 tp = p + taps[i];
        float aOk = surface(tp).a > 0.98 ? 1.0 : 0.0;
        openSum += aOk * evalWaterMask(fieldRgbAt(tp, maskToSrc));
    }
    float bankMask = openSum * 0.125;
    float shoreBand = smoothstep(0.10, 0.50, bankMask) * (1.0 - smoothstep(0.55, 0.92, bankMask));

    // Smooth sub-pixel refraction attenuated smoothly near shorelines to avoid edge smearing.
    float2 refractOff = waveN.xy * (1.85 * bankMask);
    float2 q = p + refractOff;
    float3 refracted = base;
    if (surface(q).a >= 0.9)
    {
        float3 candidate = fieldRgbAt(q, maskToSrc);
        float qMask = evalWaterMask(candidate);
        refracted = lerp(base, candidate, qMask);
    }

    // Subtle Beer-Lambert shallow-aqua to deep-cerulean absorption tint.
    float3 absorption = exp(-float3(0.16, 0.06, 0.02) * (0.45 + 0.95 * bankMask));
    float3 body = lerp(base, refracted * absorption, 0.28 * bankMask);

    // Dual-layer cellular ridge caustics.
    float caustic = evalCellularCaustics(wp + waveN.xy * 6.0, t) * (0.45 + 0.55 * bankMask);
    float3 causticTint = float3(0.10, 0.16, 0.19) * caustic * bankMask;

    // Schlick Fresnel (F0 = 0.02 for water) and soft sky/sun specular glint.
    float3 viewDir = float3(0.0, 0.0, 1.0);
    float ndv = clamp(dot(waveN, viewDir), 0.0, 1.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - ndv, 4.0);
    float3 sunDir = normalize(float3(0.35, -0.45, 0.82));
    float3 halfVec = normalize(sunDir + viewDir);
    float spec = pow(max(dot(waveN, halfVec), 0.0), 40.0);
    float3 skyReflect = float3(0.28, 0.42, 0.56);
    float3 glint =
        (skyReflect * fresnel * 0.48 + float3(0.92, 0.96, 1.0) * spec * 0.28) * bankMask;

    // Delicate animated foam ribbon along shallow shorelines.
    float foamNoise = evalCellularCaustics(wp * 1.85 - float2(t * 0.20, t * 0.14), t * 0.7);
    float foam = shoreBand * smoothstep(0.25, 0.78, foamNoise + 0.35 * sin(t * 1.8 + wp.x * 0.12));
    float3 foamColor = float3(0.84, 0.91, 0.95);

    float3 outCol = lerp(body + min(causticTint + glint, float3(0.16, 0.16, 0.16)),
                         foamColor, foam * 0.24);
    for (int i = 1; i <= 12; ++i)
    {
        float h = float(i);
        float2 samplePoint = float2(q.x, p.y - h * 2.0);
        float sampleTag = surface(samplePoint).a;
        if (sampleTag >= 0.1 && sampleTag <= 0.9)
        {
            float height = actorHeight(sampleTag);
            if (abs(height - h) < 0.65)
            {
                outCol = lerp(outCol, fieldRgbAt(samplePoint, maskToSrc), 0.20 * (1.0 - h / 13.0));
                break;
            }
        }
    }
    return lerp(base, outCol, wMask);
}

float3 planarReflection(float2 p, float t, float3 base, float2 maskToSrc, float strength,
                        float ripple, int zoneMask)
{
    float waterMask = evalWaterMask(base);
    bool isWater = waterMask > 0.25;
    float baseLuma = luma709(base);
    bool isWetFloor = !isWater && baseLuma >= 0.08 && baseLuma <= 0.72;
    bool zoneActive = (((zoneMask & 1) != 0) && isWater) || (((zoneMask & 2) != 0) && isWetFloor);
    if (!zoneActive || strength <= 0.001)
        return base;
    float2 wp = p + camera.xy;
    float3 waveN = evalWaterWaveNormal(wp, t, 2.2 * ripple);
    float rx = waveN.x * 1.6;
    for (int i = 1; i <= 18; ++i)
    {
        float h = float(i);
        float2 samplePoint = float2(p.x + rx, p.y - h * 2.0);
        float sampleTag = surface(samplePoint).a;
        bool hitActor = sampleTag >= 0.1 && sampleTag <= 0.9;
        bool hitRaised = sampleTag > 0.9 && sampleTag < 0.98;
        if (hitActor && abs(actorHeight(sampleTag) - h) < 0.95)
        {
            float fade = (1.0 - h / 19.0) * (isWater ? waterMask : 0.65);
            return lerp(base, fieldRgbAt(samplePoint, maskToSrc),
                        clamp(strength * 0.36 * fade, 0.0, 0.70));
        }
        if (hitRaised && i <= 14)
        {
            float fade = (1.0 - h / 15.0) * (isWater ? 0.85 * waterMask : 0.50);
            return lerp(base, fieldRgbAt(samplePoint, maskToSrc),
                        clamp(strength * 0.28 * fade, 0.0, 0.60));
        }
    }
    return base;
}

float3 weather(float2 p, float t, int mode, float2 cam, float yaw, float aa, float sizeScale)
{
    static const float depths[3] = { 0.70, 1.00, 1.30 };
    float3 total = float3(0.0, 0.0, 0.0);

    for (int layer = 0; layer < 3; ++layer)
    {
        float depth = depths[layer];
        float layerId = float(layer) * 37.17;
        float yawPan = -yaw * (depth - 0.35) * 95.0;
        float2 camShift = (cam + float2(yawPan, 0.0)) * depth;

        if (mode == 3)
        {
            float cellSize = lerp(42.0, 28.0, float(layer) * 0.5);
            float2 vel = float2(7.0 + 3.5 * float(layer), 14.0 + 9.0 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.78)
                continue;
            float flutter = sin(t * (1.3 + 0.6 * rnd.y) + rnd.x * kTwoPi);
            float2 center = float2(0.5 + 0.24 * flutter, 0.5 + 0.22 * (rnd.y - 0.5)) * cellSize;
            float dist = length(local - center);
            float radius = lerp(0.65, 1.30, float(layer) * 0.5) * (0.75 + 0.35 * rnd.x) * sizeScale;
            float flakeLo = max(radius * 0.15, radius - aa);
            float flake = 1.0 - smoothstep(flakeLo, max(flakeLo + 1e-4, radius + aa), dist);
            float twinkle = 0.78 + 0.22 * sin(t * 2.4 + rnd.x * 43.0);
            float alpha = lerp(0.24, 0.56, float(layer) * 0.5) * twinkle;
            total += float3(0.86, 0.91, 0.98) * flake * alpha;
        }
        else if (mode == 2 || mode == 5)
        {
            bool storm = mode == 5;
            float cellSize = lerp(storm ? 18.0 : 24.0, storm ? 12.0 : 16.0, float(layer) * 0.5);
            float2 vel = float2(storm ? -52.0 : -28.0, storm ? 182.0 : 138.0) * depth;
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > (storm ? 0.86 : 0.72))
                continue;
            float2 center = (float2(0.28, 0.28) + 0.44 * rnd) * cellSize;
            float halfLen = lerp(storm ? 3.0 : 2.0, storm ? 5.2 : 3.8, float(layer) * 0.5) *
                            lerp(1.0, sizeScale, 0.35);
            float d = sdSegment(local, center - kRainDir * halfLen, center + kRainDir * halfLen);
            float halfW = max((storm ? 0.42 : 0.35) * sizeScale, aa * 0.45);
            float streakLo = max(0.0, halfW - aa * 0.5);
            float streak = 1.0 - smoothstep(streakLo, max(streakLo + 1e-4, halfW + aa), d);
            float alpha = lerp(storm ? 0.22 : 0.14, storm ? 0.38 : 0.26, float(layer) * 0.5);
            total += float3(0.56, 0.70, 0.88) * streak * alpha;
            if (storm && layer == 0)
            {
                float flash = pow(max(0.0, sin(t * 0.37) * sin(t * 2.13)), 16.0);
                total += float3(0.09, 0.11, 0.16) * flash;
            }
        }
        else if (mode == 6)
        {
            float cellSize = lerp(36.0, 24.0, float(layer) * 0.5);
            float2 vel = float2(9.0 + 4.0 * float(layer), -16.0 - 8.0 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.76)
                continue;
            float drift = sin(t * (1.7 + rnd.y) + rnd.x * kTwoPi);
            float2 center = (float2(0.5, 0.5) + 0.24 * float2(drift, rnd.y - 0.5)) * cellSize;
            float dist = length(local - center);
            float rad = lerp(0.65, 1.20, float(layer) * 0.5) * sizeScale;
            float moteLo = max(rad * 0.1, rad - aa);
            float mote = 1.0 - smoothstep(moteLo, max(moteLo + 1e-4, rad + aa), dist);
            bool ember = rnd.y > 0.45;
            float3 tint = ember ? float3(0.95, 0.38, 0.08) : float3(0.32, 0.30, 0.28);
            float pulse = ember ? (0.65 + 0.35 * sin(t * 3.8 + rnd.x * 29.0)) : 0.45;
            total += tint * mote * pulse * lerp(0.28, 0.55, float(layer) * 0.5);
        }
        else if (mode == 7)
        {
            float cellSize = lerp(40.0, 26.0, float(layer) * 0.5);
            float2 vel = float2(-84.0 - 24.0 * float(layer), 10.0 + 5.0 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.80)
                continue;
            float2 center = (float2(0.30, 0.25) + 0.40 * rnd) * cellSize;
            float halfLen = lerp(4.0, 7.5, float(layer) * 0.5) * sizeScale;
            float d =
                sdSegment(local, center - float2(halfLen, 0.0), center + float2(halfLen, 0.0));
            float halfW = max(0.55 * sizeScale, aa * 0.5);
            float streakLo = max(0.0, halfW - aa * 0.5);
            float streak = 1.0 - smoothstep(streakLo, max(streakLo + 1e-4, halfW + aa), d);
            total += float3(0.76, 0.58, 0.34) * streak * lerp(0.18, 0.32, float(layer) * 0.5);
        }
        else if (mode == 8)
        {
            float cellSize = lerp(44.0, 30.0, float(layer) * 0.5);
            float2 vel = float2(3.5 + 1.5 * float(layer), -6.0 - 2.5 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.72)
                continue;
            float2 center = (float2(0.5, 0.5) +
                             0.26 * float2(sin(t + rnd.y * kTwoPi), cos(t * 0.8 + rnd.x * kTwoPi))) *
                            cellSize;
            float dist = length(local - center);
            float rad = 0.90 * sizeScale;
            float coreLo = max(0.1 * rad, rad - aa);
            float core = 1.0 - smoothstep(coreLo, max(coreLo + 1e-4, rad + aa), dist);
            float halo = 0.26 * exp2(-dist * (kLog2E / max(1.25 * sizeScale, 0.25)));
            float3 tint = lerp(float3(0.32, 0.88, 0.96), float3(0.95, 0.84, 0.42),
                               0.5 + 0.5 * sin(t * 1.4 + rnd.x * 19.0));
            float pulse = 0.45 + 0.55 * sin(t * 2.2 + rnd.y * 41.0);
            total += tint * (core + halo) * pulse * lerp(0.30, 0.62, float(layer) * 0.5);
        }
        else if (mode == 4)
        {
            float cellSize = lerp(46.0, 32.0, float(layer) * 0.5);
            float2 vel = float2(11.0 + 4.0 * float(layer), 15.0 + 6.0 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            float gust = sin(t * (1.6 + 0.5 * rnd.x) + rnd.y * kTwoPi);
            float2 center =
                float2(0.5 + 0.25 * gust, 0.5 + 0.22 * cos(t * 1.1 + rnd.x * kTwoPi)) * cellSize;
            float2 diff = local - center;
            float ang = t * (1.8 + rnd.x) + rnd.y * kTwoPi;
            float ca = cos(ang);
            float sa = sin(ang);
            float2 rot = float2(diff.x * ca - diff.y * sa, diff.x * sa + diff.y * ca);
            float rad = 1.15 * lerp(0.80, 1.25, float(layer) * 0.5) * sizeScale;
            float d = length(float2(rot.x * 0.65, rot.y * 1.4));
            float petalLo = max(rad * 0.15, rad - aa);
            float petal = 1.0 - smoothstep(petalLo, max(petalLo + 1e-4, rad + aa), d);
            float3 tint = lerp(float3(0.42, 0.28, 0.10), float3(0.48, 0.34, 0.14), rnd.x);
            total += tint * petal * lerp(0.34, 0.64, float(layer) * 0.5);
        }
        else
        {
            float cellSize = lerp(48.0, 34.0, float(layer) * 0.5);
            float2 vel = float2(2.4 + 1.1 * float(layer), -1.8 - 0.9 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            float2 wander = float2(sin(t * (0.7 + 0.4 * rnd.x) + rnd.y * kTwoPi),
                                   cos(t * (0.6 + 0.5 * rnd.y) + rnd.x * kTwoPi));
            float2 center = (float2(0.5, 0.5) + 0.26 * wander) * cellSize;
            float dist = length(local - center);
            float pulse =
                smoothstep(0.05, 0.90, 0.5 + 0.5 * sin(t * (2.0 + rnd.x) + rnd.y * 62.83));
            float coreRad = 0.85 * sizeScale;
            float coreLo = max(coreRad * 0.1, coreRad - aa);
            float core = 1.0 - smoothstep(coreLo, max(coreLo + 1e-4, coreRad + aa), dist);
            float halo = 0.22 * exp2(-dist * (kLog2E / max(1.1 * sizeScale, 0.25)));
            float alpha = lerp(0.32, 0.68, float(layer) * 0.5) * pulse;
            total += float3(0.66, 0.78, 0.24) * (core + halo) * alpha;
        }
    }
    return min(total, float3(0.65, 0.65, 0.65));
}

float3 detail(int2 fragPx, int2 srcMin, int2 srcMax, float3 base)
{
    static const int2 offsets[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    float3 sum = 0.0;
    for (int i = 0; i < 4; ++i)
        sum += fieldRgb(scene.Load(int3(clamp(fragPx + offsets[i], srcMin, srcMax), 0)).rgb);
    return base + clamp((base - sum * 0.25) * 0.22, float3(-0.028, -0.028, -0.028),
                        float3(0.028, 0.028, 0.028));
}

float3 applyGradeOklab(float3 lab, int mode)
{
    float lWeight = smoothstep(0.03, 0.35, lab.x);
    if (mode == 1)
    {
        lab.yz += float2(0.006, 0.015) * lWeight;
        lab.x = clamp(lab.x * 1.006, 0.0, 1.0);
    }
    else if (mode == 2)
    {
        lab.yz = lab.yz * 0.94 + float2(-0.005, -0.015) * lWeight;
    }
    else if (mode == 3)
    {
        lab.x = clamp(lerp(lab.x, smoothstep(0.0, 1.0, lab.x), 0.11), 0.0, 1.0);
        lab.yz *= 1.07;
    }
    else if (mode == 4)
    {
        lab.yz *= 0.86;
        lab.x = lerp(lab.x, 0.04 + lab.x * 0.93, lWeight);
    }
    else if (mode == 5)
    {
        lab.x = clamp(lerp(lab.x, lab.x * lab.x * (3.0 - 2.0 * lab.x), 0.10), 0.0, 1.0);
        lab.yz *= 0.98;
    }
    else if (mode == 6)
    {
        lab.x = clamp(lerp(lab.x, smoothstep(0.0, 1.0, lab.x), 0.13), 0.0, 1.0);
        lab.yz *= 1.12;
    }
    else if (mode == 7)
    {
        lab.x = clamp(lerp(lab.x, pow(max(lab.x, 0.0), 1.14), 0.38), 0.0, 1.0);
        lab.yz = lab.yz * 0.62 + float2(-0.006, -0.018) * lWeight;
    }
    else if (mode == 8)
    {
        lab.yz = lab.yz * 0.36 + float2(0.012, 0.036) * lWeight;
        lab.x = clamp(lab.x * 0.97, 0.0, 1.0);
    }
    return lab;
}

void computeDaylightParams(float phaseNorm, float alt, out float3 kelvinTint,
                           out float lScale, out float chromaScale,
                           out float2 nightDawnGoldenTint, out float duskW)
{
    float cosA = cos(phaseNorm * kTwoPi);
    float dayW = smoothstep(-0.22, 0.58, alt);
    float nightW = 1.0 - smoothstep(-0.62, 0.14, alt);
    float horizonW = exp2(-(alt * alt) * (kLog2E / 0.13));
    float dawnW = horizonW * smoothstep(-0.25, 0.65, cosA);
    duskW = horizonW * smoothstep(-0.25, 0.65, -cosA);
    float goldenDelta = phaseNorm - 0.41;
    goldenDelta -= round(goldenDelta);
    float goldenW = exp2(-(goldenDelta * goldenDelta) * (kLog2E / 0.0085));

    float kelvin = lerp(9400.0, 6350.0, dayW);
    kelvin = lerp(kelvin, 3850.0, goldenW * 0.78);
    kelvin = lerp(kelvin, 4200.0, dawnW * 0.72);
    kelvin = lerp(kelvin, 3150.0, duskW * 0.80);
    kelvinTint = lerp(float3(1.0, 1.0, 1.0), kelvinBalance(kelvin), 0.48);

    lScale = lerp(0.58, 1.01, dayW);
    lScale = lerp(lScale, 0.94, dawnW * 0.55);
    lScale = lerp(lScale, 0.99, goldenW * 0.45);
    lScale = lerp(lScale, 0.85, duskW * 0.65);

    chromaScale = lerp(0.74, 1.02, dayW);
    chromaScale = lerp(chromaScale, 1.08, goldenW * 0.5);

    nightDawnGoldenTint = float2(-0.011, -0.042) * nightW + float2(0.018, 0.010) * dawnW +
                          float2(0.014, 0.032) * goldenW;

    int timeVariant = int(styleParams.z + 0.5);
    if (timeVariant == 1)
    {
        kelvinTint = lerp(float3(1.0, 1.0, 1.0), kelvinBalance(10800.0), 0.62);
        lScale = 0.72;
        chromaScale = 0.86;
        nightDawnGoldenTint = float2(-0.012, -0.052);
        duskW = 0.0;
    }
    else if (timeVariant == 2)
    {
        kelvinTint = lerp(float3(1.0, 1.0, 1.0), kelvinBalance(7400.0), 0.36);
        lScale = 0.90;
        chromaScale = 0.78;
        nightDawnGoldenTint = float2(-0.004, -0.014);
        duskW = 0.0;
    }
    else if (timeVariant == 3)
    {
        kelvinTint = lerp(float3(1.0, 1.0, 1.0), float3(1.24, 0.68, 0.72), 0.55);
        lScale = 0.64;
        chromaScale = 0.94;
        nightDawnGoldenTint = float2(0.036, 0.010);
        duskW = 0.0;
    }
}

float3 applyDaylightOklab(float3 lab, float lScale, float chromaScale,
                          float2 nightDawnGoldenTint, float duskW)
{
    float midGate = smoothstep(0.035, 0.42, lab.x);
    float2 tint =
        nightDawnGoldenTint + lerp(float2(0.006, -0.022), float2(0.030, 0.024), lab.x) * duskW;
    lab.x = clamp(lab.x * lScale, 0.0, 1.0);
    lab.yz = lab.yz * chromaScale + tint * midGate;
    return lab;
}

float3 gradeAndDaylight(float3 base, int palette, float sunPhase, float sunSin, float dayMix)
{
    float3 lin = srgbToLinear(base);
    if (palette != 0 && dayMix <= 0.0)
    {
        return linearToSrgb(oklabToLinear(applyGradeOklab(linearToOklab(lin), palette)));
    }
    float3 kelvinTint;
    float lScale;
    float chromaScale;
    float2 baseTint;
    float duskW;
    computeDaylightParams(sunPhase, sunSin, kelvinTint, lScale, chromaScale, baseTint, duskW);
    if (palette == 0)
    {
        float3 lab = applyDaylightOklab(linearToOklab(lin * kelvinTint), lScale, chromaScale,
                                        baseTint, duskW);
        return lerp(base, linearToSrgb(oklabToLinear(lab)), dayMix);
    }
    float3 lab = applyGradeOklab(linearToOklab(lin), palette);
    float3 dayLab = applyDaylightOklab(lab, lScale, chromaScale, baseTint, duskW);
    return linearToSrgb(oklabToLinear(lerp(lab, dayLab, dayMix)) *
                        lerp(float3(1.0, 1.0, 1.0), kelvinTint, dayMix));
}

float sampleEmitLin(float2 p)
{
    float4 s = surfaceClamped(p);
    if (s.a < 0.1)
        return -1.0;
    float pk = max3(s.rgb);
    return pk * pk;
}

float smoothEmitEnergy(float2 p)
{
    float2 base = floor(p - 0.5) + 0.5;
    float2 f = clamp(p - 0.5 - floor(p - 0.5), float2(0.0, 0.0), float2(1.0, 1.0));
    float bSum = 0.0;
    float bW = 0.0;
    float bw[4] = {
        (1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y),
        (1.0 - f.x) * f.y, f.x * f.y
    };
    static const float2 bo[4] = {
        float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0), float2(1.0, 1.0)
    };
    for (int i = 0; i < 4; ++i)
    {
        float e = sampleEmitLin(base + bo[i]);
        if (e >= 0.0)
        {
            bSum += e * bw[i];
            bW += bw[i];
        }
    }
    float sum = 0.0;
    float wSum = 0.0;
    if (bW > 1e-4)
    {
        sum += (bSum / bW) * 0.56;
        wSum += 0.56;
    }
    static const float2 cardinals[4] = {
        float2(1.0, 0.0), float2(-1.0, 0.0),
        float2(0.0, 1.0), float2(0.0, -1.0)
    };
    for (int i = 0; i < 4; ++i)
    {
        float e = sampleEmitLin(p + cardinals[i]);
        if (e >= 0.0)
        {
            sum += e * 0.11;
            wSum += 0.11;
        }
    }
    return wSum > 1e-4 ? (sum / wSum) : 0.0;
}
