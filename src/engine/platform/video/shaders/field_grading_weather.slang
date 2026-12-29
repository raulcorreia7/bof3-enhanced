// Field weather, ambient particles, water/planar reflections, detail sharpening, and Oklab grading.
// Requires FieldUbo/FieldModUbo, scene/mask/texDepth, light_surface.slang, light_coverage,
// color_space, and shader_noise.

// Saved weather choices are independent of script particle preset numbers.
static const int kRain = 2;
static const int kSnow = 3;
static const int kStorm = 5;
static const int kDrizzle = 9;
static const int kBlizzard = 10;
static const int kShowers = 11;

float weatherCover(int mode)
{
    if (mode == kRain || mode == kShowers)
        return 0.055;
    if (mode == kDrizzle || mode == kSnow)
        return 0.025;
    return mode == kStorm ? 0.105 : (mode == kBlizzard ? 0.075 : 0.0);
}

float3 particles(float2 p, float t, int region, float2 cam, float yaw, float aa, float sizeScale)
{
    static const float kLeafRadius = 1.65;
    static const float kEmberRadius = 1.42;
    static const float kDustRadius = 1.12;
    static const float kDustHalo = 0.40;
    static const float kHaloRadius = 2.4;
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
        float rad = kEmberRadius * sizeScale;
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
    float fade = 0.5 + 0.5 * sin(t * 1.3 + rnd.x * 31.4);
    if (leaf)
    {
        float ang = t * 1.5 + rnd.y * kTwoPi;
        float2 rot = float2(diff.x * cos(ang) - diff.y * sin(ang),
                            diff.x * sin(ang) + diff.y * cos(ang));
        float rad = kLeafRadius * sizeScale;
        float d = length(float2(rot.x * 0.7, rot.y * 1.45));
        float shapeLo = max(rad * 0.15, rad - aa);
        float shape = 1.0 - smoothstep(shapeLo, max(shapeLo + 1e-4, rad + aa), d);
        return float3(0.14, 0.12, 0.02) * shape * fade;
    }
    float rad = kDustRadius * sizeScale;
    float dotLo = max(rad * 0.15, rad - aa);
    float dotShape = 1.0 - smoothstep(dotLo, max(dotLo + 1e-4, rad + aa), length(diff));
    float3 tint = region == 6 ? float3(0.18, 0.15, 0.10) : float3(0.13, 0.12, 0.09);
    float halo = 1.0 - smoothstep(0.0, kHaloRadius * rad, length(diff));
    return tint * (dotShape + kDustHalo * halo) * fade;
}

// The camera stores the projected displacement of the scenery. Subtract that
// displacement at the optical center so framing changes preserve the same ripples.
float4 waterWaves(float2 p, float t, out float2 slope)
{
    float2 local = (p - maskRect.zw * 0.5 - camera.xy) * float2(1.0, 1.4);
    float2 axis = float2(cos(camera.z), sin(camera.z));
    float2 wp = float2(dot(local, axis), dot(local, float2(-axis.y, axis.x)));
    // A broad swell, a crossing current and two short ripples. Whole periods
    // keep the phase continuous across the wrap on long voyages.
    float4 waves = cos(wp.x * float4(0.116, -0.172, 0.108, -0.433) +
                       wp.y * float4(0.063, 0.135, -0.285, -0.155) +
                       frac(t / 128.0) * kTwoPi * float4(14.0, 19.0, 27.0, 35.0));
    float2 g = float2(dot(waves, float4(0.36, -0.24, 0.10, -0.16)),
                      dot(waves, float4(0.16, 0.22, -0.27, -0.08)));
    slope = float2(dot(g, float2(axis.x, -axis.y)), dot(g, axis.yx));
    return waves;
}

// Ground tags distinguish water from a spell or a raised blue hull. Protect
// authored emissive detail without requiring a replacement texture pack.
float reflectiveCoverage(float4 tag)
{
    return tag.a > 253.5 / 255.0 ? 1.0 - smoothstep(0.01, 0.14, max3(tag.rgb)) : 0.0;
}

float3 shadeWater(float2 p, float2 maskToSrc, float3 base, float4 waves, float2 slope,
                  float solarHeight, float coverage, inout float strength)
{
    // One filter footprint supplies the bank mask and the fractional displacement.
    // A sprite does not become a coastline, and no displaced sample can pull in ink.
    static const float2 taps[4] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0)
    };
    // A village roof or a few cyan flowers can span a whole logical texel
    // on the world map. Require a wider, connected patch of open water there.
    static const int kSceneMap = 8;
    bool mapScale = (int(params.x) & 15) == kSceneMap;
    float bank = 0.0;
    float connected = 0.0;
    float3 offset = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        float2 q = p + taps[i] * (mapScale ? 3.0 : 1.0);
        if (inLightView(q) && reflectiveCoverage(surface(q)) > 0.99)
        {
            float3 neighbor = fieldRgbAt(q, maskToSrc);
            float wet = evalWaterMask(neighbor);
            float support = smoothstep(0.0, 0.20, wet);
            bank += 1.0 - support;
            connected += support;
            offset += (neighbor - base) * wet * max(dot(slope, taps[i]), 0.0);
        }
    }

    // Isolated blue detail has no continuous water footprint.
    if (mapScale)
        strength *= smoothstep(2.75, 3.75, connected);
    float amount = strength * coverage;
    if (!mapScale)
        amount *= smoothstep(1.0, 2.0, connected);

    // The existing sea tiles carry the foam and deep-water color. A low
    // highlight ceiling leaves both that texture and fishing silhouettes legible.
    float daylight = smoothstep(-0.25, 0.60, solarHeight);
    float shimmer = smoothstep(0.26, 0.84, dot(waves, float4(0.38, 0.32, 0.17, 0.13)));
    float ridge = 1.0 - smoothstep(0.0, 0.23, abs(waves.z - waves.w + slope.x));
    float shore = saturate(bank) * (0.32 + 0.24 * (waves.x + waves.y));
    float3 crest = lerp(float3(0.44, 0.70, 0.96), float3(0.70, 0.90, 1.0), daylight);
    float sky = 1.0 - 4.0 * weatherCover(int(styleParams.x + 0.5)) * abs(styleParams.y);
    float sheen = (0.065 * shimmer + 0.025 * ridge + 0.052 * saturate(shore)) *
                  lerp(0.18, 1.0, daylight) * sky * saturate(2.0 * (1.0 - max3(base)));
    return base + (offset * (0.16 * saturate(1.0 - bank)) + crest * sheen) * amount;
}

float3 surfaceReflection(float2 p, float2 maskToSrc, float3 base, float slope, float amount,
                         float raisedAmount, bool water)
{
    // A single reflected image serves both the scene control and authored
    // planar zones. Only the first match can contribute. Keep its depth
    // test outside the search so software drivers compile it just once.
    float2 q = p;
    float weight = 0.0;
    float tag = 1.0;
    int reach = raisedAmount > 0.0 ? 18 : 12;
    for (int i = 1; i <= reach; ++i)
    {
        float h = float(i);
        q = p - float2(0.0, h * 2.0);
        if (!inLightView(q))
            break;
        tag = surface(q).a;
        if (tag < 0.1 || abs(tag - 253.0 / 255.0) < 0.002)
            break;
        bool actor = tag < 0.9 && abs(actorHeight(tag) - h) < 0.95;
        bool raised = tag >= 0.9 && tag < 0.98 && i <= 14;
        if (!actor && !raised)
            continue;
        weight = actor ? amount * (1.0 - h / float(reach + 1))
                       : raisedAmount * (1.0 - h / 15.0);
        break;
    }
    if (weight <= 0.0)
        return base;
    if (tag < 0.9 && styleParams.w >= 0.0)
    {
        // Field UBO has no focal length. Test the entire wet path in depth
        // and leave projection-specific normal rejection to the lighting pass.
        float2 support = spriteSupport(q, actorHeight(tag));
        weight *= floorVisibility(p, sampleViewDepth(p), support, 0.0, sampleActorDepth(q));
    }
    // Modulate reflectance instead of snapping the silhouette to a new column.
    weight *= 1.0 - (water ? 0.35 : 0.10) * saturate(abs(slope) * reflectParams.y);
    return lerp(base, fieldRgbAt(q, maskToSrc), saturate(weight));
}

float3 fieldSurface(float2 p, float t, float2 maskToSrc, float3 base, float coverage,
                    float solarHeight, float waterScale)
{
    float wet = evalWaterMask(base);
    bool water = wet > 0.25;
    int zones = int(reflectParams.z + 0.5);
    float luma = luma709(base);
    bool zone = water ? (zones & 1) != 0 : (zones & 2) != 0 && luma >= 0.08 && luma <= 0.72;
    float authored = zone ? reflectParams.x * (water ? wet : 0.65) : 0.0;
    float strength = waterScale * wet;
    if (coverage <= 0.0 || max(strength, authored) < 0.002)
        return base;

    float2 slope;
    float4 waves = waterWaves(p, t, slope);
    float3 shaded = strength > 0.002
        ? shadeWater(p, maskToSrc, base, waves, slope, solarHeight, coverage, strength)
        : base;
    float actor = max(0.15 * strength, min(0.36 * authored, 0.70));
    float raised = min((water ? 0.24 : 0.22) * authored, 0.60);
    if (max(actor, raised) <= 0.0)
        return shaded;
    return surfaceReflection(p, maskToSrc, shaded, slope.x, actor * coverage, raised * coverage,
                             water);
}

// The cloud veil acts on reflected light only. Its strength follows the same
// outdoor clock as wetness and shadow diffusion, including across a pause.
float3 weatherLight(float3 base, int mode, float emission, float strength)
{
    float cover = weatherCover(mode);
    float3 gain = float3(1.0, 0.74, 0.34);
    return base * (1.0 - gain * (cover * strength * (1.0 - smoothstep(0.02, 0.28, emission))));
}

// A stroke follows its velocity. Its entire antialias fringe stays inside the
// emitting cell, including the long, near-camera streaks of rain and sand.
float weatherStroke(float2 local, float2 rnd, float2 velocity, float cellSize, float halfW,
                    float halfLen, float aa)
{
    float weight = frac(rnd.x * 17.31 + rnd.y * 5.73);
    halfLen *= lerp(0.62, 1.08, weight);
    float2 reach = normalize(velocity) * min(halfLen, 0.5 * cellSize - halfW - aa);
    float2 inset = abs(reach) + halfW + aa;
    float2 center = lerp(inset, cellSize - inset, rnd);
    float dist = sdSegment(local, center - reach, center + reach);
    float lo = max(0.0, halfW - aa * 0.5);
    float coverage = 1.0 - smoothstep(lo, halfW + aa, dist);
    return coverage * lerp(0.66, 1.0, weight);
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

        if (mode == kSnow || mode == kBlizzard)
        {
            bool blizzard = mode == kBlizzard;
            float cellSize = lerp(blizzard ? 27.0 : 42.0, blizzard ? 18.0 : 28.0, float(layer) * 0.5);
            float2 vel = blizzard ? float2(-54.0, 34.0) * depth
                                  : float2(7.0 + 3.5 * float(layer), 14.0 + 9.0 * float(layer));
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.78)
                continue;
            float flutter = sin(t * (1.3 + 0.6 * rnd.y) + rnd.x * kTwoPi);
            float2 center = float2(0.5 + 0.26 * flutter, 0.20 + 0.60 * rnd.y) * cellSize;
            float dist = length(local - center);
            float radius = lerp(0.65, 1.30, float(layer) * 0.5) * (0.75 + 0.35 * rnd.x) * sizeScale;
            float flakeLo = max(radius * 0.15, radius - aa);
            float flake = 1.0 - smoothstep(flakeLo, max(flakeLo + 1e-4, radius + aa), dist);
            float twinkle = 0.78 + 0.22 * sin(t * 2.4 + rnd.x * 43.0);
            float alpha = lerp(0.24, 0.56, float(layer) * 0.5) * twinkle;
            total += float3(0.86, 0.91, 0.98) * flake * alpha;
        }
        else if (mode == kRain || mode == kStorm || mode == kDrizzle || mode == kShowers)
        {
            bool storm = mode == kStorm;
            bool fine = mode == kDrizzle;
            float spacing = storm ? 12.0 : (fine ? 23.0 : 16.0);
            float cellSize = lerp(1.5, 1.0, float(layer) * 0.5) * spacing;
            float2 wind = storm ? float2(-52.0, 182.0)
                                : (fine ? float2(-12.0, 85.0) : float2(-28.0, 138.0));
            float2 vel = wind * depth;
            float2 wp = glslMod(p - camShift - vel * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 local = wp - cell * cellSize;
            float2 rnd = hash22(cell + layerId);
            float occupancy = storm ? 0.86 : 0.72;
            if (rnd.x > occupancy)
                continue;
            rnd.x /= occupancy;
            float halfW = max((storm ? 0.42 : 0.35) * sizeScale, aa * 0.45);
            float halfLen = lerp(storm ? 3.0 : 2.0, storm ? 5.2 : 3.8, float(layer) * 0.5) *
                            lerp(1.0, sizeScale, 0.35) * (fine ? 0.55 : 1.0);
            float streak = weatherStroke(local, rnd, wind, cellSize, halfW, halfLen, aa);
            float alpha = lerp(storm ? 0.22 : 0.14, storm ? 0.38 : 0.26, float(layer) * 0.5);
            total += float3(0.56, 0.70, 0.88) * streak * alpha * (fine ? 0.68 : 1.0);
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
            rnd.x /= 0.80;
            float halfLen = lerp(4.0, 7.5, float(layer) * 0.5) * sizeScale;
            float halfW = max(0.55 * sizeScale, aa * 0.5);
            float streak = weatherStroke(local, rnd, vel, cellSize, halfW, halfLen, aa);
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
            float pulse = 0.5 + 0.5 * sin(t * 2.2 + rnd.y * 41.0);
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
    {
        float4 tap = scene.Load(int3(clamp(fragPx + offsets[i], srcMin, srcMax), 0));
        sum += matchesSceneSample(tap.a, false) ? fieldRgb(tap.rgb) : base;
    }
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

float sampleEmitLin(float2 p, float tag, float depth, float2 q)
{
    if (!sameReceiver(p, tag, depth, q))
        return -1.0;
    float4 s = surface(q);
    float pk = max3(s.rgb);
    return pk * pk;
}

float smoothEmitEnergy(float2 p, float tag)
{
    float depth = sampleViewDepth(p);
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
        float e = sampleEmitLin(p, tag, depth, base + bo[i]);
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
        float e = sampleEmitLin(p, tag, depth, p + cardinals[i]);
        if (e >= 0.0)
        {
            sum += e * 0.11;
            wSum += 0.11;
        }
    }
    return wSum > 1e-4 ? (sum / wSum) : 0.0;
}
