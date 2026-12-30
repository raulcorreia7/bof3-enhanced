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

float3 viewRay(float2 p)
{
    return float3((p - projection.xy) / projection.z, 1.0);
}

// A depth sample belongs to the logical cell center. Intersect the actual
// fragment ray with that horizontal plane so highlights stay smooth at high DPI.
float2 groundPlane(float2 p, out float viewZ)
{
    viewZ = 0.0;
    if (plane.x <= 0.0)
    {
        float2 axis = float2(cos(camera.z), sin(camera.z));
        float2 d = (p - maskRect.zw * 0.5 - camera.xy) * float2(1.0, 1.4);
        return float2(dot(d, axis), dot(d, float2(-axis.y, axis.x)));
    }

    float3 ray = viewRay(p);
    float z = projection.w > 0.0 ? sampleViewDepth(p) : 0.0;
    float2 center = floor(maskRect.xy + p) + 0.5 - maskRect.xy;
    float height = z > 0.0 ? dot(worldZ.xyz, viewRay(center)) * z : worldZ.z * plane.x;
    float facing = dot(worldZ.xyz, ray);
    viewZ = abs(facing) > 0.001 ? height / facing : 0.0;
    if (viewZ <= 0.0)
        viewZ = z > 0.0 ? z : plane.x;
    float4 view = float4(ray * viewZ, 1.0);
    return float2(dot(worldX, view), dot(worldY, view)) * plane.w;
}

float2 groundPlane(float2 p)
{
    float z;
    return groundPlane(p, z);
}

// Warm pigments alone include brick and clay. Only the visible emission mask
// can release an ember or a glint from its parent surface.
float luminousSeed(float4 m, bool glass)
{
    bool facet = glass && int(round(m.a * 255.0)) == kSpellCoverage;
    if (m.a < kGroundCoverage && !facet)
        return 0.0;
    if (glass)
        return smoothstep(0.17, 0.56, m.b) * smoothstep(0.06, 0.24, m.b - m.r);
    return smoothstep(0.56, 0.78, m.r) * smoothstep(0.22, 0.48, m.r - max(m.g, m.b));
}

float3 surfaceMote(float2 p, float t, bool glass, float aa, float sizeScale)
{
    // The projected base follows the ground through camera turns. Center the
    // cell half a rise above it so even a tilted glint stays within its cell.
    float2 axis = float2(cos(camera.z), sin(camera.z));
    float2 halfRise = float2(0.0, 6.0);
    float baseDepth;
    float2 q = groundPlane(p + halfRise, baseDepth);
    float2 cell = floor(q / 28.0);
    float2 seed = hash22(cell + 17.0);
    float2 delta = q - (cell + 0.5) * 28.0 - (seed - 0.5) * 5.0;
    float2 fromBase = float2(dot(delta, float2(axis.x, -axis.y)), dot(delta.yx, axis) / 1.4) - halfRise;
    if (baseDepth > 0.0)
    {
        float3 offset = (worldX.xyz * delta.x + worldY.xyz * delta.y) / plane.w;
        float3 originRay = viewRay(p + halfRise) * baseDepth - offset;
        fromBase = p - projection.xy - originRay.xy * (projection.z / max(originRay.z, 1.0));
    }
    float age = frac(t * (glass ? 0.31 : 0.48) + seed.y);
    float2 lift = float2((seed.y - 0.5) * 4.0, -8.0 - 4.0 * seed.x) * age;
    float2 d = abs(fromBase - lift);
    float r = glass ? d.x + 0.72 * d.y : length(d * float2(1.0, 0.82));
    float extent = sizeScale + 0.52 * aa;
    if (r >= extent)
        return 0.0;
    float2 origin = p - fromBase;
    if (any(origin < 1.0) || any(origin > maskRect.zw - 1.0))
        return 0.0;
    // Filter the four source strengths, never the material IDs themselves.
    float2 f = frac(origin + maskRect.xy - 0.5);
    float2 a = origin - f;
    float power = lerp(lerp(luminousSeed(surface(a), glass),
                             luminousSeed(surface(a + float2(1, 0)), glass), f.x),
                       lerp(luminousSeed(surface(a + float2(0, 1)), glass),
                             luminousSeed(surface(a + 1.0), glass), f.x), f.y);
    if (power <= 0.0)
        return 0.0;
    if (styleParams.w >= 0.0)
    {
        float z = sampleViewDepth(origin);
        float front = sampleViewDepth(p);
        if (z > 0.0 && front > 0.0)
            power *= smoothstep(0.92, 0.99, front / z);
    }
    float envelope = 4.0 * age * (1.0 - age);
    float shape = 1.0 - smoothstep(0.12, extent, r);
    float3 tint = glass ? float3(0.39, 0.74, 0.90) : float3(0.94, 0.49, 0.17);
    return tint * (0.50 * shape * power * envelope * envelope);
}

// Two crossing shear flows bend the paths of nearby motes together. Each
// displacement is perpendicular to its phase gradient to avoid dense bands.
float2 windCurl(float2 p, float t)
{
    float2 phase = float2(dot(p, float2(0.012, 0.037)) - 0.73 * t,
                          dot(p, float2(0.028, -0.009)) + 0.46 * t);
    float2 flow = sin(phase + 0.78 * sin(phase.yx * 1.63));
    return float2(flow.x + 0.20 * flow.y, 0.62 * flow.y - 0.32 * flow.x);
}

float2 airPosition(float2 p, float t, float depth, float gust)
{
    float2 q = p - maskRect.zw * 0.5 - camera.xy * depth;
    if (plane.x > 0.0)
    {
        // Each layer has its own distance. Sampling terrain depth here would
        // split falling streaks at silhouettes and stick snow to walls.
        float z = plane.x / depth;
        float4 view = float4(viewRay(p) * z, 1.0);
        float3 world = float3(dot(worldX, view), dot(worldY, view), dot(worldZ, view));
        float across = dot(world.xy, airBasis.xy);
        float along = dot(world.xy, float2(-airBasis.y, airBasis.x));
        q = float2(across, dot(float2(along, world.z), airBasis.zw)) * (depth * plane.w);
    }
    else
    {
        float2 axis = float2(cos(camera.z), sin(camera.z));
        q = float2(dot(q, axis), dot(q, float2(-axis.y, axis.x)));
    }
    return q + gust * depth * windCurl(q, t + depth * 2.8);
}

float mistDensity(float2 p, float t)
{
    float2 q = groundPlane(p);
    float2 drift = q + float2(-6.2, 1.4) * t;
    drift += 13.0 * windCurl(drift, t * 0.42);
    float bank = sin(dot(drift, float2(0.019, 0.043)) + 1.1 * sin(drift.x * 0.036));
    float wisp = sin(dot(drift, float2(-0.034, 0.097)) - 0.29 * t + bank);
    return 0.98 + 0.17 * bank + 0.085 * wisp;
}

float3 particles(float2 p, float t, int region, float aa, float sizeScale)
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
        float2 local = airPosition(p, t, 1.0, 0.0);
        float2 cell = floor(local / size);
        float seed = hash12(cell);
        float age = frac(t * 0.42 + seed);
        float fade = 4.0 * age * (1.0 - age);
        float curl = windCurl(cell * size, t).x;
        float x = 0.5 + 0.17 * sin(seed * 41.0 + age * 5.0) + 0.095 * curl;
        float2 center = (cell + float2(x, 1.0 - age)) * size;
        float d = length(local - center);
        float rad = kEmberRadius * sizeScale;
        if (d > rad + aa)
            return float3(0.0, 0.0, 0.0);
        float2 origin = p - local + (cell + float2(0.5, 2.0)) * size;
        float4 source = surface(origin);
        float emberLo = max(rad * 0.15, rad - aa);
        float ember = 1.0 - smoothstep(emberLo, max(emberLo + 1e-4, rad + aa), d);
        return float3(0.48, 0.19, 0.04) * fade * ember * max(0.0, source.r - source.b);
    }

    float size = leaf ? 44.0 : 34.0;
    float2 vel = region == 6 ? float2(-32.0, 4.0) : (leaf ? float2(8.0, 14.0) : float2(2.5, 4.5));
    float2 air = airPosition(p, t, leaf ? 1.12 : 0.84, leaf ? 8.0 : 5.0);
    float2 wp = glslMod(air - vel * t, size * 64.0);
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

// The long current bends capillary ripples. Whole phase turns keep every
// octave continuous at the 128-second wrap, even with a stationary camera.
struct WaterSurface
{
    float2 slope;
    float height;
    float caustic;
    float fresnel;
    float glint;
};

WaterSurface waterWaves(float2 p, float solarHeight, bool mapScale)
{
    float2 axis = float2(cos(camera.z), sin(camera.z));
    float2 wp = groundPlane(p) * (mapScale ? 1.36 : 1.0);
    static const uint kCycleFrames = 128u * 30u;
    float phase = float(uint(params.y) % kCycleFrames) * (kTwoPi / float(kCycleFrames));
    float2 swell = sin(float2(dot(wp, float2(0.052, 0.091)) - phase * 11.0,
                              dot(wp, float2(-0.078, 0.041)) + phase * 13.0));
    float2 q = wp + float2(4.6, 3.2) * swell.yx;
    float2 flow = sin(float2(dot(q, float2(0.161, 0.112)) - phase * 18.0,
                             dot(q, float2(-0.085, 0.223)) - phase * 23.0));
    float2 capillary = sin(float2(dot(q, float2(0.23, -0.39)) + phase * 32.0,
                                  dot(q, float2(0.16, 0.54)) - phase * 37.0) + 0.8 * flow.yx);
    // Small ripples gather on the leading slope of each long wave.
    float2 g = 0.30 * swell + 0.32 * flow + (0.16 + 0.06 * swell.yx) * capillary;
    WaterSurface w;
    w.slope = float2(dot(g, float2(axis.x, -axis.y)), dot(g, axis.yx));
    w.height = dot(swell, float2(0.54, 0.46));
    float azimuth = camera.w < 0.0 ? 0.45 : cos(camera.w * kTwoPi);
    float2 light = float2(azimuth * (2.0 * smoothstep(-0.18, 0.18, solarHeight) - 1.0),
                          0.65 - 0.45 * abs(solarHeight));
    float2 focus = abs(flow + capillary.yx * 0.55 + light * 0.28);
    float2 bands = 1.0 - smoothstep(0.04, 0.39, focus);
    w.caustic = dot(bands, float2(0.44, 0.34)) + bands.x * bands.y * 0.42;
    float grazing = saturate(0.56 - 0.48 * w.slope.y);
    float g2 = grazing * grazing;
    w.fresnel = 0.02 + 0.98 * g2 * g2 * grazing;
    float2 halfSlope = g - 0.44 * light;
    float spot = saturate(1.0 - 8.0 * dot(halfSlope, halfSlope));
    w.glint = spot * spot * spot;
    return w;
}

float reflectiveCoverage(float4 tag)
{
    return tag.a > 253.5 / 255.0 ? 1.0 - smoothstep(0.01, 0.14, max3(tag.rgb)) : 0.0;
}

// Blended texels retain the console STP bit. Opaque samples carry their
// scenery or actor marker instead.
bool blendedMapSample(float alpha)
{
    return (int(params.x) & 15) == 8 && alpha > 1.0 - kAlphaTolerance;
}

// The map cloud subtracts from all three channels. Classify the darkened
// sea at a common exposure so the shadow cannot turn a wave into a bank.
float waterCoverage(float2 p, float3 paint, float alpha)
{
    if (plane.z > 0.0 && projection.w > 0.0)
    {
        float z = sampleViewDepth(p);
        float height = dot(worldZ, float4(viewRay(p) * z, 1.0));
        return z > 0.0 ? 1.0 - smoothstep(0.5, 1.0, abs(height - plane.y) / plane.z) : 0.0;
    }
    if (blendedMapSample(alpha))
        paint *= max(1.0, 0.32 / max(min(paint.g, paint.b), 0.05));
    return evalWaterMask(paint);
}

// A logical cell can contain both a sprite and scenery at high resolutions.
// Check the exact source texel as well as the mask before admitting any color.
float4 waterTap(float2 q, float2 maskToSrc, float coverage)
{
    if (!inLightView(q) || coverage < 0.99)
        return 0.0;
    float4 tap = scene.Load(int3(int2(srcRect.xy + q * maskToSrc), 0));
    if (!matchesSceneSample(tap.a, false))
        return 0.0;
    float3 color = fieldRgb(tap.rgb);
    return float4(color, waterCoverage(q, color, tap.a));
}

// A triangular footprint stays within the two adjacent wet cells. A diagonal
// sample could carry scenery color across a single pixel of ink.
float3 refractWater(float3 base, float2 delta, float4 x, float4 y)
{
    float2 f = abs(delta) * smoothstep(0.25, 0.85, float2(x.a, y.a));
    float3 offset = (x.rgb - base) * f.x + (y.rgb - base) * f.y;
    return clamp(offset / max(1.0, f.x + f.y), -0.09, 0.09);
}

float3 shadeWater(float2 p, float2 maskToSrc, float4 source, WaterSurface w, float solarHeight,
                  float coverage, bool mapScale, float4 edges, inout float strength)
{
    float3 base = source.rgb;
    static const float2 taps[4] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0)
    };
    float bank = 0.0;
    float connected = 0.0;
    float exposure = 2.0 * max3(base);
    float2 delta = w.slope * float2(0.91, 0.68);
    float2 dir = float2(delta.x < 0.0 ? -1.0 : 1.0, delta.y < 0.0 ? -1.0 : 1.0);
    float4 x = waterTap(p + float2(dir.x, 0), maskToSrc, dir.x > 0.0 ? edges.x : edges.y);
    float4 y = waterTap(p + float2(0, dir.y), maskToSrc, dir.y > 0.0 ? edges.z : edges.w);
    float3 offset = coverage > 0.99 ? refractWater(base, delta, x, y) : float3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        float2 q = p + taps[i] * (mapScale ? 3.0 : 1.0);
        float4 neighbor;
        if (mapScale)
            neighbor = waterTap(q, maskToSrc, reflectiveCoverage(surface(q)));
        else if (dot(taps[i], dir) > 0.0)
            neighbor = i < 2 ? x : y;
        else
            neighbor = waterTap(q, maskToSrc, edges[i]);
        float support = smoothstep(0.0, 0.24, neighbor.a);
        connected += support;
        exposure += support * max3(neighbor.rgb);
        // A missing receiver, hull or fishing silhouette never makes foam.
        bank += (1.0 - support) * smoothstep(0.13, 0.32, luma709(neighbor.rgb));
    }
    // A village roof can span several blue texels on the map.
    strength *= mapScale ? smoothstep(2.75, 3.75, connected) : smoothstep(1.0, 2.0, connected);
    if (strength < 0.002)
        return base;

    float day = smoothstep(-0.35, 0.55, solarHeight);
    float cloud = saturate(6.0 * weatherCover(int(styleParams.x + 0.5)) * abs(styleParams.y));
    // The projected cloud shades direct light. Diffuse sky remains visible
    // through the penumbra, even where the console blend clipped a channel.
    float shade = blendedMapSample(source.a)
        ? 1.0 - smoothstep(0.10, 0.30, exposure / (2.0 + connected)) : 0.0;
    float direct = (1.0 - cloud) * (1.0 - shade) * lerp(0.35, 1.0, day);
    float3 sky = lerp(float3(0.32, 0.52, 0.94), float3(0.65, 0.86, 1.0), day);
    float3 sun = lerp(sky, float3(1.0, 0.72, 0.43), 1.0 - smoothstep(0.0, 0.62, abs(solarHeight)));
    float lap = smoothstep(-0.64, 0.6, w.height + w.slope.y * 0.45);
    // Bright shallows and banks catch more light than the deep painted channels.
    float shallow = max(saturate(bank), smoothstep(0.16, 0.56, luma709(base)));
    float foam = saturate(bank) * lap * (0.026 + 0.036 * w.caustic);
    float caustic = (w.caustic - 0.16) * lerp(0.026, 0.059, shallow);
    float3 sheen = sky * (foam + 0.012 * w.height + direct * caustic) +
                   (sky - base) * (0.085 * w.fresnel) + sun * (0.074 * direct * w.glint);
    float headroom = saturate(2.0 * (1.0 - max3(base)));
    float3 change = offset * (0.46 * (1.0 - saturate(bank))) + sheen * headroom;
    float3 diffuse = sky * float3(0.055, 0.115, 0.12) * shade;
    return base + (diffuse * saturate(strength) + clamp(change * strength, -0.072, 0.10)) * coverage;
}

// The fishing backdrop shares translucent coverage with spell ribbons. Only
// a broad blue sheet gets a small value modulation. Never displace its ink.
float3 translucentWater(float2 p, float2 maskToSrc, float3 base, float solarHeight, bool fishing)
{
    float wet = evalWaterMask(base * 1.65);
    if (wet <= 0.0)
        return base;
    static const float2 probes[4] = {
        float2(-3, -2), float2(3, 2), float2(-3, 2), float2(3, -2)
    };
    for (int i = 0; i < (fishing ? 2 : 4); ++i)
    {
        float2 q = p + probes[i];
        if (!inLightView(q) || int(round(surface(q).a * 255.0)) != kSpellCoverage)
            return base;
        wet = min(wet, evalWaterMask(fieldRgbAt(q, maskToSrc) * 1.65));
        if (wet <= 0.0)
            return base;
    }
    WaterSurface w = waterWaves(p, solarHeight, false);
    float cloud = saturate(6.0 * weatherCover(int(styleParams.x + 0.5)) * abs(styleParams.y));
    float direct = (1.0 - cloud) * lerp(0.35, 1.0, smoothstep(-0.35, 0.55, solarHeight));
    float light = (0.055 * w.caustic + 0.085 * w.glint) * direct + 0.028 * w.height;
    float3 sky = float3(0.34, 0.66, 0.84) * (0.5 + 0.5 * direct);
    float3 sheen = (sky - base) * (0.10 * w.fresnel);
    return base + wet * fxScale.z * (base * light + sheen);
}

// A new drop gets a new impact point after the previous ring has faded.
float rainRipple(float2 p, float t, int mode)
{
    float spacing = mode == kStorm ? 16.0 : (mode == kDrizzle ? 31.0 : 22.0);
    float2 q = groundPlane(p) / spacing;
    // Shear the impact distribution along the ground and stagger the
    // intervals between drops. The puddles stay put as the storm moves.
    q.x += 0.37 * q.y;
    float2 cell = floor(q);
    float2 cadence = hash22(cell);
    float cycle = t * (0.77 + 0.66 * cadence.x) + cadence.y;
    float2 seed = hash22(cell + floor(cycle) * float2(13.7, 7.1));
    float age = frac(cycle) * (1.1 + 0.66 * seed.x);
    if (age >= 1.0)
        return 0.0;
    float2 d = frac(q) - 0.5 - (seed - 0.5) * 0.45;
    float radius = length(d);
    float crest = radius - (0.03 + 0.18 * age);
    float ring = 1.0 - smoothstep(0.0, 0.055, abs(crest));
    float wake = 1.0 - smoothstep(0.0, 0.047, abs(crest + 0.065));
    return (ring - wake * 0.55) * smoothstep(0.0, 0.14, age) * (1.0 - age);
}

// Rising heat bends fine ground detail without moving sprite silhouettes.
float3 heatShimmer(float2 p, float2 maskToSrc, float3 base, float t, float strength)
{
    float2 q = groundPlane(p);
    float curl = windCurl(q, t).x;
    float bend = sin(q.y * 0.32 + t * 2.4 + curl * 2.8) * 0.62 +
                 sin(q.x * 0.23 + q.y * 0.54 + t * 3.2) * 0.38;
    float2 pos = p + float2(sign(bend), 0.0);
    if (!inLightView(pos) || reflectiveCoverage(surface(pos)) < 0.99)
        return base;
    float4 tap = scene.Load(int3(int2(srcRect.xy + pos * maskToSrc), 0));
    if (!matchesSceneSample(tap.a, false))
        return base;
    return base + clamp(fieldRgb(tap.rgb) - base, -0.12, 0.12) * (0.20 * abs(bend) * strength);
}

float3 surfaceReflection(float2 p, float2 maskToSrc, float3 base, float2 slope, float amount,
                         float raisedAmount, bool water)
{
    // A single reflected image serves both the scene control and authored
    // planar zones. Only the first match can contribute. Keep its depth
    // test outside the search so software drivers compile it just once.
    float2 q = p;
    float weight = 0.0;
    float tag = 1.0;
    float3 reflectedLight = 0.0;
    // Only authored planes reflect distant scenery. Fade ordinary water
    // reflections out within sixteen logical pixels of their source.
    int reach = water ? (raisedAmount > 0.0 ? 14 : 8) : 18;
    float invReach = 1.0 / float(reach + 1);
    for (int i = 1; i <= reach; ++i)
    {
        float h = float(i);
        q = p - float2(0.0, h * 2.0);
        if (!inLightView(q))
            break;
        float4 source = surface(q);
        tag = source.a;
        if (water && tag >= kRaisedCoverage)
            reflectedLight = max(reflectedLight, source.rgb * (1.0 - h * invReach));
        if (tag < 0.1 || abs(tag - 253.0 / 255.0) < 0.002)
            break;
        bool actor = tag < 0.9 && abs(actorHeight(tag) - h) < 0.95;
        bool raised = tag >= 0.9 && tag < 0.98 && i <= 14;
        if (!actor && !raised)
            continue;
        weight = actor ? amount * (1.0 - h * invReach)
                       : raisedAmount * (1.0 - h / 15.0);
        break;
    }
    // A lamp can cast a broken trail even where its housing has no planar image.
    float2 ripple = clamp(slope * reflectParams.y, -1.0, 1.0);
    base += reflectedLight * (min(amount, 0.24) * (0.14 + 0.36 * abs(ripple.y)));
    if (weight <= 0.0)
        return base;
    if (tag < 0.9 && styleParams.w >= 0.0)
    {
        // The reflected sprite must share a continuous floor with the receiver.
        float2 support = spriteSupport(q, actorHeight(tag));
        weight *= floorVisibility(p, sampleViewDepth(p), support, 0.0, sampleActorDepth(q));
    }
    if (weight <= 0.0)
        return base;
    float3 image = fieldRgbAt(q, maskToSrc);
    float2 side = q + float2(sign(ripple.x), 0);
    // Keep the displaced reflection on the same height and receiver class.
    if (inLightView(side) && surface(side).a == tag)
        image = lerp(image, fieldRgbAt(side, maskToSrc), abs(ripple.x));
    weight *= 1.0 - (water ? 0.35 : 0.10) * abs(ripple.y);
    return lerp(base, image, saturate(weight));
}

float3 fieldSurface(float2 p, float2 maskToSrc, float4 source, float coverage,
                    float solarHeight, float waterScale, float4 edges, bool fishing)
{
    float3 base = source.rgb;
    bool mapScale = (int(params.x) & 15) == 8;
    float wet = waterCoverage(p, base, source.a);
    bool water = wet > 0.25;
    int zones = int(reflectParams.z + 0.5);
    float luma = luma709(base);
    bool zone = water ? (zones & 1) != 0 : (zones & 2) != 0 && luma >= 0.08 && luma <= 0.72;
    float authored = zone ? reflectParams.x * (water ? wet : 0.65) : 0.0;
    // At full subtraction even blue can clip. Only a blended sample with
    // surrounding water support in shadeWater can inherit the sky reflection.
    if (blendedMapSample(source.a))
        wet = max(wet, 1.0 - smoothstep(0.14, 0.24, max3(base)));
    float strength = waterScale * wet * smoothstep(0.25, 0.40, wet);
    if (coverage <= 0.0 || max(strength, authored) < 0.002)
        return base;

    WaterSurface w = waterWaves(p, solarHeight, mapScale);
    float3 shaded = strength > 0.002
        ? shadeWater(p, maskToSrc, source, w, solarHeight, coverage, mapScale, edges, strength)
        : base;
    if (fishing && authored <= 0.0)
        return shaded;
    float actor = max((0.12 + 0.12 * w.fresnel) * strength, min(0.36 * authored, 0.70));
    float raised = min((water ? 0.24 : 0.22) * authored, 0.60);
    if (max(actor, raised) <= 0.0)
        return shaded;
    return surfaceReflection(p, maskToSrc, shaded, w.slope, actor * coverage, raised * coverage,
                             water || strength > 0.0);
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

float3 weather(float2 p, float t, int mode, float aa, float sizeScale)
{
    static const float depths[3] = { 0.70, 1.00, 1.30 };
    float3 total = float3(0.0, 0.0, 0.0);

    for (int layer = 0; layer < 3; ++layer)
    {
        float depth = depths[layer];
        float layerId = float(layer) * 37.17;
        float gustScale = mode == kStorm || mode == kBlizzard || mode == 7 ? 8.0 : 4.5;
        float2 air = airPosition(p, t, depth, gustScale);

        if (mode == kSnow || mode == kBlizzard)
        {
            bool blizzard = mode == kBlizzard;
            float cellSize = lerp(blizzard ? 27.0 : 42.0, blizzard ? 18.0 : 28.0, float(layer) * 0.5);
            float2 vel = blizzard ? float2(-54.0, 34.0) * depth
                                  : float2(7.0 + 3.5 * float(layer), 14.0 + 9.0 * float(layer));
            float2 wp = glslMod(air - vel * t, cellSize * 64.0);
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
            float2 wp = glslMod(air - vel * t, cellSize * 64.0);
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
            wind.x += 10.0 * sin(t * 0.8 + depth);
            float streak = weatherStroke(local, rnd, wind, cellSize, halfW, halfLen, aa);
            float alpha = lerp(storm ? 0.22 : 0.14, storm ? 0.38 : 0.26, float(layer) * 0.5);
            total += float3(0.56, 0.70, 0.88) * streak * alpha * (fine ? 0.68 : 1.0);
        }
        else if (mode == 6)
        {
            float cellSize = lerp(36.0, 24.0, float(layer) * 0.5);
            float2 vel = float2(9.0 + 4.0 * float(layer), -16.0 - 8.0 * float(layer));
            float2 wp = glslMod(air - vel * t, cellSize * 64.0);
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
        else if (mode == 8)
        {
            float cellSize = lerp(44.0, 30.0, float(layer) * 0.5);
            float2 vel = float2(3.5 + 1.5 * float(layer), -6.0 - 2.5 * float(layer));
            float2 wp = glslMod(air - vel * t, cellSize * 64.0);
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
        else
        {
            // Wind carries sand, dry leaves and distant motes through the same air.
            bool sand = mode == 7;
            bool leaf = mode == 4;
            float near = 0.5 * float(layer);
            float occupancy = sand ? 0.32 : (leaf ? 0.26 : 0.24);
            float cellSize = (sand ? 42.0 : 48.0) - 12.0 * near;
            float2 velocity = sand ? float2(98.0, 3.5) :
                              (leaf ? float2(13.0, 14.0) : float2(4.0, -2.0));
            float2 wp = glslMod(air - velocity * depth * t, cellSize * 64.0);
            float2 cell = floor(wp / cellSize);
            float2 rnd = hash22(cell + layerId);
            if (rnd.x > occupancy)
                continue;
            rnd.x /= occupancy;
            float2 offset = wp - (cell + 0.30 + 0.40 * rnd) * cellSize;
            float halfW = lerp(0.22, 0.34, near) * sizeScale;
            float width = sqrt(halfW * halfW + aa * aa);
            float gust = sin(0.87 * t + depth + 0.58 * sin(1.37 * t + depth));
            float alpha = sand ? lerp(0.11, 0.20, 0.5 + 0.5 * gust) : lerp(0.06, 0.15, near);
            float3 tint = sand ? float3(0.92, 0.79, 0.56) :
                          (leaf ? float3(0.69, 0.51, 0.25) : float3(0.90, 0.88, 0.56));
            float shape;
            if (sand || leaf)
            {
                float halfLen = (sand ? 6.0 : 1.6) * depth * sizeScale;
                float angle = leaf ? t * 1.3 + kTwoPi * rnd.y : 0.04 + 0.04 * gust;
                float2 axis = float2(cos(angle), sin(angle));
                float x = dot(offset, axis) / halfLen;
                float taper = saturate(1.0 - x * x);
                float y = dot(offset, float2(-axis.y, axis.x)) + 0.48 * x * taper;
                shape = taper * taper * exp2(-y * y / (width * width));
            }
            else
            {
                float pulse = 0.5 + 0.5 * sin(t * (0.8 + rnd.x) + rnd.y * kTwoPi);
                shape = pulse * exp2(-dot(offset, offset) / (width * width));
            }
            total += tint * shape * alpha * (halfW / width);
        }
    }
    // Sheltered regions and reduced motion are gated before this pass.
    if ((mode == 7 || mode == 4 || mode == 1) && max3(total) > 0.0)
    {
        float3 paint = fieldRgbAt(p, srcRect.zw / maskRect.zw);
        total *= smoothstep(0.04, 0.34, luma709(paint));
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

float filmFalloff(float2 uv, float3 color, float emission)
{
    // Edge width follows image height. A panorama keeps the same width
    // of shade at each side instead of stretching it across the field.
    float2 margin = min(uv, 1.0 - uv) * maskRect.zw;
    float2 edge = 1.0 - smoothstep(float2(0.0), float2(0.53, 0.32) * maskRect.w, margin);
    float frame = 0.44 * edge.x + 0.29 * edge.y + 0.27 * edge.x * edge.y;
    float subject = (1.0 - smoothstep(0.60, 0.95, max3(color))) *
                    (1.0 - smoothstep(0.0, 0.18, emission));
    return 1.0 - 0.095 * frame * subject;
}

static const int kFilmicNeutral = 5;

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
    else if (mode == kFilmicNeutral)
    {
        // Cool ink and warm paper meet at a neutral midtone. The extremes
        // stay anchored so black outlines and chalk white remain legible.
        float key = smoothstep(0.27, 0.85, lab.x);
        float dye = lWeight * (1.0 - smoothstep(0.88, 1.0, lab.x));
        float2 tint = lerp(float2(-0.003, -0.009), float2(0.004, 0.011), key);
        lab.yz = lab.yz * 0.98 + tint * dye;
        lab.x = lerp(lab.x, smoothstep(0.0, 1.0, lab.x), 0.14);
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

// The directional key and the color pass share one solar arc. Blend
// linear white points rather than temperatures, so the two branches of
// the Kelvin fit never introduce a step as the clock crosses twilight.
struct SkyGrade
{
    float3 white;
    float2 shade;
    float2 sun;
    float lightness;
    float chroma;
};

SkyGrade skyGrade(float phase, float altitude)
{
    float morning = smoothstep(-0.2, 0.2, cos(phase * kTwoPi));
    float horizon = 1.0 - smoothstep(0.0, 0.64, abs(altitude));
    float dawn = horizon * morning;
    float dusk = horizon - dawn;
    float day = smoothstep(-0.45, 0.65, altitude);
    float night = 1.0 - smoothstep(-0.65, 0.04, altitude);
    float golden = (1.0 - morning) * smoothstep(0.02, 0.46, altitude) *
                   (1.0 - smoothstep(0.60, 0.98, altitude));

    SkyGrade grade;
    float3 neutral = float3(1.0);
    grade.white = lerp(neutral, kelvinBalance(9400.0), 0.42 * night);
    grade.white = lerp(grade.white, kelvinBalance(4950.0), 0.31 * dawn);
    grade.white = lerp(grade.white, kelvinBalance(4050.0), 0.40 * golden);
    grade.white = lerp(grade.white, kelvinBalance(3650.0), 0.38 * dusk);
    grade.lightness = lerp(0.605, 1.0, day);
    grade.lightness = lerp(grade.lightness, 0.87, dawn);
    grade.lightness = lerp(grade.lightness, 0.82, dusk);
    grade.lightness = lerp(grade.lightness, 0.98, golden);
    grade.chroma = lerp(0.73, 1.0, day);
    // Warm faces of the scenery keep a cooler reflected sky in their crevices.
    grade.shade = float2(-0.007, -0.031) * night + float2(0.004, -0.012) * dawn +
                  float2(0.011, -0.024) * dusk + float2(-0.002, -0.010) * golden;
    grade.sun = float2(-0.006, -0.030) * night + float2(0.018, 0.012) * dawn +
                float2(0.032, 0.022) * dusk + float2(0.012, 0.025) * golden;

    int variant = int(styleParams.z + 0.5);
    if (variant == 1)
    {
        grade.white = lerp(neutral, kelvinBalance(10800.0), 0.62);
        grade.lightness = 0.72;
        grade.chroma = 0.86;
        grade.shade = float2(-0.010, -0.037);
        grade.sun = float2(0.006, -0.022);
    }
    else if (variant == 2)
    {
        grade.white = lerp(neutral, kelvinBalance(7400.0), 0.36);
        grade.lightness = 0.90;
        grade.chroma = 0.78;
        grade.shade = float2(-0.004, -0.014);
        grade.sun = float2(0.0, -0.006);
    }
    else if (variant == 3)
    {
        grade.white = float3(1.132, 0.824, 0.846);
        grade.lightness = 0.64;
        grade.chroma = 0.94;
        grade.shade = float2(0.020, -0.012);
        grade.sun = float2(0.041, 0.014);
    }
    return grade;
}

// Compress chroma just before a channel would go negative. Component
// clipping otherwise turns different painted greens into one yellow at dusk.
float3 fitPaintGamut(float3 rgb, float3 paint)
{
    float y = max(luma709(rgb), 0.0);
    float3 knee = min(0.08 * y, 0.4 * paint);
    float3 over = max(knee - rgb, 0.0);
    float3 loss = over * over / max(1e-10, (y - rgb) * (knee + over));
    float3 mapped = lerp(rgb, float3(y), saturate(max3(loss)));
    // A colored highlight rolls towards white without dropping the weaker
    // channels. The knee never catches a channel in the original paint.
    float3 start = max(0.82, paint);
    float3 excess = max(mapped - start, 0.0);
    float3 roll = excess * excess / max(1e-8, mapped * (1.0 - start + excess));
    return mapped * (1.0 - max3(roll));
}

float3 gradeAndDaylight(float3 base, int palette, float phase, float altitude, float dayMix)
{
    if (dayMix <= 0.0 && palette == 0)
        return base;
    float3 paint = srgbToLinear(base);
    float3 lab = linearToOklab(paint);
    if (palette != 0)
        lab = applyGradeOklab(lab, palette);
    float3 white = 1.0;
    if (dayMix > 0.0)
    {
        SkyGrade grade = skyGrade(phase, altitude);
        // Weather trades direct warmth for diffuse skylight. Use the same
        // strength when particles are suppressed by the accessibility settings.
        float clouds = saturate(5.5 * weatherCover(int(styleParams.x + 0.5)) * abs(styleParams.y));
        float key = smoothstep(0.24, 0.74, lab.x);
        float ink = smoothstep(0.03, 0.36, lab.x);
        // White paper reflects daylight without taking the full sunset dye.
        float paper = smoothstep(0.86, 1.0, lab.x) * smoothstep(0.74, 0.98, grade.lightness);
        float warmth = (1.0 - 0.56 * paper) * dayMix;
        float2 tint = lerp(grade.shade, grade.sun, key);
        tint = lerp(tint, float2(-0.004, -0.012), clouds);
        lab.yz *= lerp(1.0, grade.chroma * (1.0 - 0.12 * clouds), dayMix);
        lab.yz += tint * (ink * warmth);
        lab.x *= lerp(1.0, grade.lightness, dayMix);
        float balance = lerp(0.20, 1.0, key) * (1.0 - clouds) * warmth;
        white = lerp(white, grade.white, balance);
    }
    float3 color = oklabToLinear(lab) * white;
    return linearToSrgb(fitPaintGamut(color, paint));
}

float emitterTap(float2 center, float tag, float depth, float2 offset, float3 rgb)
{
    float peak = max3(rgb);
    return sameReceiver(center, tag, depth, center + offset) ? peak * peak : -1.0;
}

// The bilinear footprint shares two of its taps with the axial filter.
// All offsets start at logical centers. Adding one to a fractional coordinate
// just below a texel boundary can otherwise land two cells away.
float smoothEmitEnergy(float2 p, float2 center, float4 tag, float4 left, float4 right,
                       float4 up, float4 down)
{
    float2 delta = clamp(p - center, -0.5, 0.5);
    // The logical center may change at a cutout edge. visibleSurface
    // deliberately leaves its RGB empty to avoid borrowing a fixture.
    float2 diagonal = sign(delta);
    float3 corner = surfaceClamped(center + diagonal).rgb;
    float3 nearby = max(max(left.rgb, right.rgb), max(up.rgb, down.rgb));
    if (!any(max(nearby, max(tag.rgb, corner)) > 0.0))
        return 0.0;

    float z = sampleViewDepth(center);
    float4 axial = float4(emitterTap(center, tag.a, z, float2(-1, 0), left.rgb),
                          emitterTap(center, tag.a, z, float2( 1, 0), right.rgb),
                          emitterTap(center, tag.a, z, float2( 0,-1), up.rgb),
                          emitterTap(center, tag.a, z, float2( 0, 1), down.rgb));
    float peak = max3(tag.rgb);
    float4 taps = float4(peak * peak, delta.x < 0.0 ? axial.x : axial.y,
                         delta.y < 0.0 ? axial.z : axial.w,
                         emitterTap(center, tag.a, z, diagonal, corner));
    float2 f = abs(delta);
    float4 weight = float4(1.0 - f.x, f.x, 1.0 - f.x, f.x) *
                    float4(1.0 - f.y, 1.0 - f.y, f.y, f.y);
    // The center always belongs to this receiver and weighs at least one quarter.
    float local = dot(max(taps, 0.0), weight) / dot(step(0.0, taps), weight);
    const float4 side = float4(0.11);
    return (0.56 * local + dot(max(axial, 0.0), side)) /
           (0.56 + dot(step(0.0, axial), side));
}
