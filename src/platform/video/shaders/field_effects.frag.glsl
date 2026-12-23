#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D texDepth;
layout(set = 3, binding = 0) uniform FieldUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
    vec4 camera;
};
layout(set = 3, binding = 1) uniform FieldModUbo
{
    vec4 fogParams;
    vec4 tintParams;    // rgb = albedo tint, w = footstep_particles scale
    vec4 reflectParams; // x=strength, y=ripple, z=zone_mask (bit0=water, bit1=wet_floor), w=hdr_active
    vec4 styleParams;   // x=weather_mode, y=color_grade, z=time_variant, w=depth_fog_scale
    vec4 fxScale;       // x=mist, y=scene_detail, z=water_effects, w=ambient_particles
};
layout(location = 0) out vec4 result;

#include "light_surface.glsl"
#include "light_coverage.glsl"
#include "color_space.glsl"

// Precomputed normalize(vec2(-28.0, 138.0)).
const vec2 kRainDir = vec2(-0.1988467943, 0.9800305882);

float sampleViewDepth(vec2 p)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(maskRect.xy + p), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

vec2 hash22(vec2 cell)
{
    vec3 p3 = fract(vec3(cell.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

float hash12(vec2 cell)
{
    vec3 p3 = fract(cell.xyx * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 linearToOklab(vec3 c)
{
    const mat3 toLms = mat3(
        0.4122214708, 0.2119034982, 0.0883024619,
        0.5363325363, 0.6806995451, 0.2817188376,
        0.0514459929, 0.1073969566, 0.6299787005);
    const mat3 toLab = mat3(
        0.2104542553,  1.9779984951,  0.0259040371,
        0.7936177850, -2.4285922050,  0.7827717662,
       -0.0040720468,  0.4505937099, -0.8086757660);
    vec3 lms_ = pow(max(toLms * c, vec3(0.0)), vec3(1.0 / 3.0));
    return toLab * lms_;
}

vec3 oklabToLinear(vec3 lab)
{
    const mat3 toLms = mat3(
        1.0,           1.0,           1.0,
        0.3963377774, -0.1055613458, -0.0894841775,
        0.2158037573, -0.0638541728, -1.2914855480);
    const mat3 toRgb = mat3(
        +4.0767416621, -1.2684380046, -0.0041960863,
        -3.3077115913,  2.6097574011, -0.7034186147,
         0.2309699292, -0.3413193965,  1.7076147010);
    vec3 lms_ = toLms * lab;
    return toRgb * (lms_ * lms_ * lms_);
}

// Smooth Kelvin blackbody approximation (Tanner Helland curve normalized at 6500K).
vec3 kelvinBalance(float kelvin)
{
    float t = clamp(kelvin, 2200.0, 12000.0) * 0.01;
    vec3 rgb;
    if (t <= 66.0)
    {
        rgb.r = 1.0;
        rgb.g = clamp(0.3900815787 * log(max(t, 1.0)) - 0.6318414437, 0.0, 1.0);
        rgb.b = t <= 19.0 ? 0.0 : clamp(0.5432067891 * log(t - 10.0) - 1.1962540891, 0.0, 1.0);
    }
    else
    {
        float x = t - 60.0;
        rgb.r = clamp(1.2929361861 * pow(x, -0.1332047592), 0.0, 1.0);
        rgb.g = clamp(1.1298908609 * pow(x, -0.0755148492), 0.0, 1.0);
        rgb.b = 1.0;
    }
    vec3 lin = srgbToLinear(rgb);
    float norm = max(luma709(lin), 1e-4);
    return lin / norm;
}

float sdSegment(vec2 p, vec2 a, vec2 b)
{
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-5), 0.0, 1.0);
    return length(pa - ba * h);
}

// World-space anchored regional ambient particles (dust, leaves, desert sand, camp embers).
vec3 particles(vec2 p, float t, int region, vec2 cam, float yaw, float aa, float sizeScale)
{
    bool leaf = region == 2;
    bool camp = region == 4;
    if (camp)
    {
        // Camp embers rise from world campfire pixels on screen.
        const float size = 8.0;
        vec2 cell = floor(p / size);
        float seed = hash12(cell);
        float age = fract(t * 0.42 + seed);
        float fade = 4.0 * age * (1.0 - age);
        float x = 0.5 + 0.28 * sin(seed * 41.0 + age * 5.0);
        vec2 center = (cell + vec2(x, 1.0 - age)) * size;
        float d = length(p - center);
        float rad = 1.05 * sizeScale;
        if (d > rad + aa)
            return vec3(0.0);
        vec2 origin = vec2(center.x, (cell.y + 1.0) * size + 8.0);
        vec4 source = surface(origin);
        float ember = smoothstep(rad + aa, max(rad * 0.15, rad - aa), d);
        return vec3(0.48, 0.19, 0.04) * fade * ember * max(0.0, source.r - source.b);
    }

    float size = leaf ? 44.0 : 34.0;
    vec2 vel = region == 6 ? vec2(-32.0, 4.0) : (leaf ? vec2(8.0, 14.0) : vec2(2.5, 4.5));
    vec2 camShift = cam - vec2(yaw * 60.0, 0.0);
    vec2 wp = mod(p - camShift - vel * t, size * 64.0);
    vec2 cell = floor(wp / size);
    vec2 local = wp - cell * size;
    vec2 rnd = hash22(cell + float(region) * 17.3);
    float sway = sin(t * (leaf ? 1.8 : 0.9) + rnd.x * kTwoPi);
    vec2 center = vec2(0.5 + 0.26 * sway, 0.5 + 0.24 * cos(t * 1.1 + rnd.y * kTwoPi)) * size;
    vec2 diff = local - center;
    float fade = 0.45 + 0.55 * sin(t * 1.3 + rnd.x * 31.4);
    if (leaf)
    {
        float ang = t * 1.5 + rnd.y * kTwoPi;
        vec2 rot = vec2(diff.x * cos(ang) - diff.y * sin(ang),
                        diff.x * sin(ang) + diff.y * cos(ang));
        float rad = 1.15 * sizeScale;
        float d = length(vec2(rot.x * 0.7, rot.y * 1.45));
        float shape = smoothstep(rad + aa, max(rad * 0.15, rad - aa), d);
        return vec3(0.14, 0.12, 0.02) * shape * fade;
    }
    float rad = 0.90 * sizeScale;
    float dotShape = smoothstep(rad + aa, max(rad * 0.15, rad - aa), length(diff));
    vec3 tint = region == 6 ? vec3(0.18, 0.15, 0.10) : vec3(0.13, 0.12, 0.09);
    return tint * dotShape * fade;
}

vec2 waterDomainWarp(vec2 p, float t)
{
    // 2-octave non-linear domain-warped flow (incommensurate drift vectors).
    vec2 q = vec2(sin(p.y * 0.14 + t * 0.91 + cos(p.x * 0.08 - t * 0.43)),
                  cos(p.x * 0.13 - t * 0.67 + sin(p.y * 0.09 + t * 0.51)));
    vec2 r = p + q * 3.8;
    return vec2(sin(r.y * 0.27 + t * 1.37 + q.x * 1.2) + sin(r.x * 0.19 - t * 0.79),
                cos(r.x * 0.23 - t * 1.13 + q.y * 1.1) + cos(r.y * 0.16 + t * 0.63));
}

vec3 water(vec2 p, float t, vec3 base, vec2 maskToSrc)
{
    if (min(base.g, base.b) - base.r < 0.075 || base.b < 0.23)
        return base;
    vec2 warp = waterDomainWarp(p, t);
    float wave = 0.5 * (warp.x + warp.y);
    vec2 q = p + vec2(round(warp.x * 0.52), -1.0 + round(warp.y * 0.18));
    if (surface(q).a < 0.9)
        return base;
    vec3 refracted = colorAt(q, maskToSrc);
    if (min(refracted.g, refracted.b) - refracted.r < 0.075)
        return base;
    // Shoreline and actor-edge damping keeps foam/refraction from crawling onto banks or sprites.
    float bankMask = 0.25 * ((surface(p + vec2(2.0, 0.0)).a > 0.98 ? 1.0 : 0.0) +
                             (surface(p + vec2(-2.0, 0.0)).a > 0.98 ? 1.0 : 0.0) +
                             (surface(p + vec2(0.0, 2.0)).a > 0.98 ? 1.0 : 0.0) +
                             (surface(p + vec2(0.0, -2.0)).a > 0.98 ? 1.0 : 0.0));
    float caustic = smoothstep(0.62, 1.35, wave) * bankMask;
    float fresnel = pow(clamp(0.5 + 0.5 * (warp.x * 0.48 - warp.y * 0.32), 0.0, 1.0), 5.0) *
                    bankMask;
    vec3 glint = min(vec3(0.075, 0.105, 0.110) * (caustic * 0.72 + fresnel * 0.55), vec3(0.11));
    vec3 color = mix(base, refracted, 0.18 * bankMask) + glint;
    for (int i = 1; i <= 12; ++i)
    {
        float h = float(i);
        vec2 samplePoint = vec2(q.x, p.y - h * 2.0);
        float sampleTag = surface(samplePoint).a;
        if (sampleTag >= 0.1 && sampleTag <= 0.9)
        {
            float height = actorHeight(sampleTag);
            if (abs(height - h) < 0.65)
                return mix(color, colorAt(samplePoint, maskToSrc), 0.18 * (1.0 - h / 13.0));
        }
    }
    return color;
}

vec3 planarReflection(vec2 p, float t, vec3 base, vec2 maskToSrc, float strength, float ripple,
                       int zoneMask)
{
    bool isWater = min(base.g, base.b) - base.r >= 0.065 && base.b >= 0.20;
    float baseLuma = luma709(base);
    bool isWetFloor = !isWater && baseLuma >= 0.08 && baseLuma <= 0.72;
    bool zoneActive = (((zoneMask & 1) != 0) && isWater) || (((zoneMask & 2) != 0) && isWetFloor);
    if (!zoneActive || strength <= 0.001)
        return base;
    float wave = sin(0.32 * p.y + t * 1.7 + sin(p.x * 0.10)) + sin(0.17 * p.x - t);
    float rx = round(wave * 0.65 * ripple);
    for (int i = 1; i <= 18; ++i)
    {
        float h = float(i);
        vec2 samplePoint = vec2(p.x + rx, p.y - h * 2.0);
        float sampleTag = surface(samplePoint).a;
        bool hitActor = sampleTag >= 0.1 && sampleTag <= 0.9;
        bool hitRaised = sampleTag > 0.9 && sampleTag < 0.98;
        if (hitActor && abs(actorHeight(sampleTag) - h) < 0.95)
        {
            float fade = (1.0 - h / 19.0) * (isWater ? 1.0 : 0.65);
            return mix(base, colorAt(samplePoint, maskToSrc), clamp(strength * 0.35 * fade, 0.0, 0.70));
        }
        if (hitRaised && i <= 14)
        {
            float fade = (1.0 - h / 15.0) * (isWater ? 0.85 : 0.50);
            return mix(base, colorAt(samplePoint, maskToSrc), clamp(strength * 0.28 * fade, 0.0, 0.60));
        }
    }
    return base;
}

// World-space anchored 3-layer parallax weather with independent wind/gravity velocity,
// output-resolution-scaled crisp particles, and seamless modular frustum wraparound.
vec3 weather(vec2 p, float t, int mode, vec2 cam, float yaw, float aa, float sizeScale)
{
    const float depths[3] = float[3](0.70, 1.00, 1.30);
    vec3 total = vec3(0.0);

    for (int layer = 0; layer < 3; ++layer)
    {
        float depth = depths[layer];
        float layerId = float(layer) * 37.17;
        float yawPan = -yaw * (depth - 0.35) * 95.0;
        vec2 camShift = (cam + vec2(yawPan, 0.0)) * depth;

        if (mode == 3)
        {
            // Christmas Snow: gentle diagonal wind + gravity + crisp output-scaled flakes.
            float cellSize = mix(42.0, 28.0, float(layer) * 0.5);
            vec2 vel = vec2(7.0 + 3.5 * float(layer), 14.0 + 9.0 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.78)
                continue;
            float flutter = sin(t * (1.3 + 0.6 * rnd.y) + rnd.x * kTwoPi);
            vec2 center = vec2(0.5 + 0.24 * flutter, 0.5 + 0.22 * (rnd.y - 0.5)) * cellSize;
            float dist = length(local - center);
            float radius = mix(0.65, 1.30, float(layer) * 0.5) * (0.75 + 0.35 * rnd.x) * sizeScale;
            float flake = smoothstep(radius + aa, max(radius * 0.15, radius - aa), dist);
            float twinkle = 0.78 + 0.22 * sin(t * 2.4 + rnd.x * 43.0);
            float alpha = mix(0.24, 0.56, float(layer) * 0.5) * twinkle;
            total += vec3(0.86, 0.91, 0.98) * flake * alpha;
        }
        else if (mode == 2 || mode == 5)
        {
            // Rain (mode 2) and heavy Storm (mode 5) with subtle sheet lightning.
            bool storm = mode == 5;
            float cellSize = mix(storm ? 18.0 : 24.0, storm ? 12.0 : 16.0, float(layer) * 0.5);
            vec2 vel = vec2(storm ? -52.0 : -28.0, storm ? 182.0 : 138.0) * depth;
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            if (rnd.x > (storm ? 0.86 : 0.72))
                continue;
            vec2 center = (vec2(0.28, 0.28) + 0.44 * rnd) * cellSize;
            float halfLen = mix(storm ? 3.0 : 2.0, storm ? 5.2 : 3.8, float(layer) * 0.5) *
                            mix(1.0, sizeScale, 0.35);
            float d = sdSegment(local, center - kRainDir * halfLen, center + kRainDir * halfLen);
            float halfW = max((storm ? 0.42 : 0.35) * sizeScale, aa * 0.45);
            float streak = smoothstep(halfW + aa, max(0.0, halfW - aa * 0.5), d);
            float alpha = mix(storm ? 0.22 : 0.14, storm ? 0.38 : 0.26, float(layer) * 0.5);
            total += vec3(0.56, 0.70, 0.88) * streak * alpha;
            if (storm && layer == 0)
            {
                float flash = pow(max(0.0, sin(t * 0.37) * sin(t * 2.13)), 16.0);
                total += vec3(0.09, 0.11, 0.16) * flash;
            }
        }
        else if (mode == 6)
        {
            // Embers / Ash: rising warm embers and drifting cool ash flakes.
            float cellSize = mix(36.0, 24.0, float(layer) * 0.5);
            vec2 vel = vec2(9.0 + 4.0 * float(layer), -16.0 - 8.0 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.76)
                continue;
            float drift = sin(t * (1.7 + rnd.y) + rnd.x * kTwoPi);
            vec2 center = (vec2(0.5) + 0.24 * vec2(drift, rnd.y - 0.5)) * cellSize;
            float dist = length(local - center);
            float rad = mix(0.65, 1.20, float(layer) * 0.5) * sizeScale;
            float mote = smoothstep(rad + aa, max(rad * 0.1, rad - aa), dist);
            bool ember = rnd.y > 0.45;
            vec3 tint = ember ? vec3(0.95, 0.38, 0.08) : vec3(0.32, 0.30, 0.28);
            float pulse = ember ? (0.65 + 0.35 * sin(t * 3.8 + rnd.x * 29.0)) : 0.45;
            total += tint * mote * pulse * mix(0.28, 0.55, float(layer) * 0.5);
        }
        else if (mode == 7)
        {
            // Sandstorm: fast horizontal warm dust streaks and haze.
            float cellSize = mix(40.0, 26.0, float(layer) * 0.5);
            vec2 vel = vec2(-84.0 - 24.0 * float(layer), 10.0 + 5.0 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.80)
                continue;
            vec2 center = (vec2(0.30, 0.25) + 0.40 * rnd) * cellSize;
            float halfLen = mix(4.0, 7.5, float(layer) * 0.5) * sizeScale;
            float d = sdSegment(local, center - vec2(halfLen, 0.0), center + vec2(halfLen, 0.0));
            float halfW = max(0.55 * sizeScale, aa * 0.5);
            float streak = smoothstep(halfW + aa, max(0.0, halfW - aa * 0.5), d);
            total += vec3(0.76, 0.58, 0.34) * streak * mix(0.18, 0.32, float(layer) * 0.5);
        }
        else if (mode == 8)
        {
            // Chrysm Motes: iridescent cyan/gold crystalline sparks drifting upward.
            float cellSize = mix(44.0, 30.0, float(layer) * 0.5);
            vec2 vel = vec2(3.5 + 1.5 * float(layer), -6.0 - 2.5 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            if (rnd.x > 0.72)
                continue;
            vec2 center = (vec2(0.5) + 0.26 * vec2(sin(t + rnd.y * kTwoPi), cos(t * 0.8 + rnd.x * kTwoPi))) * cellSize;
            float dist = length(local - center);
            float rad = 0.90 * sizeScale;
            float core = smoothstep(rad + aa, max(0.1 * rad, rad - aa), dist);
            float halo = 0.26 * exp2(-dist * (kLog2E / max(1.25 * sizeScale, 0.25)));
            vec3 tint = mix(vec3(0.32, 0.88, 0.96), vec3(0.95, 0.84, 0.42), 0.5 + 0.5 * sin(t * 1.4 + rnd.x * 19.0));
            float pulse = 0.45 + 0.55 * sin(t * 2.2 + rnd.y * 41.0);
            total += tint * (core + halo) * pulse * mix(0.30, 0.62, float(layer) * 0.5);
        }
        else if (mode == 4)
        {
            // Petals / Autumn Leaves: crisp tumbling drifting ellipses with wind gust flutter.
            float cellSize = mix(46.0, 32.0, float(layer) * 0.5);
            vec2 vel = vec2(11.0 + 4.0 * float(layer), 15.0 + 6.0 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            float gust = sin(t * (1.6 + 0.5 * rnd.x) + rnd.y * kTwoPi);
            vec2 center = vec2(0.5 + 0.25 * gust, 0.5 + 0.22 * cos(t * 1.1 + rnd.x * kTwoPi)) * cellSize;
            vec2 diff = local - center;
            float ang = t * (1.8 + rnd.x) + rnd.y * kTwoPi;
            float ca = cos(ang);
            float sa = sin(ang);
            vec2 rot = vec2(diff.x * ca - diff.y * sa, diff.x * sa + diff.y * ca);
            float rad = 1.15 * mix(0.80, 1.25, float(layer) * 0.5) * sizeScale;
            float d = length(vec2(rot.x * 0.65, rot.y * 1.4));
            float petal = smoothstep(rad + aa, max(rad * 0.15, rad - aa), d);
            vec3 tint = mix(vec3(0.42, 0.28, 0.10), vec3(0.48, 0.34, 0.14), rnd.x);
            total += tint * petal * mix(0.34, 0.64, float(layer) * 0.5);
        }
        else
        {
            // Fireflies (mode 1): slow-wandering bioluminescent warm-gold motes with crisp core.
            float cellSize = mix(48.0, 34.0, float(layer) * 0.5);
            vec2 vel = vec2(2.4 + 1.1 * float(layer), -1.8 - 0.9 * float(layer));
            vec2 wp = mod(p - camShift - vel * t, cellSize * 64.0);
            vec2 cell = floor(wp / cellSize);
            vec2 local = wp - cell * cellSize;
            vec2 rnd = hash22(cell + layerId);
            vec2 wander = vec2(sin(t * (0.7 + 0.4 * rnd.x) + rnd.y * kTwoPi),
                               cos(t * (0.6 + 0.5 * rnd.y) + rnd.x * kTwoPi));
            vec2 center = (vec2(0.5) + 0.26 * wander) * cellSize;
            float dist = length(local - center);
            float pulse = smoothstep(0.05, 0.90, 0.5 + 0.5 * sin(t * (2.0 + rnd.x) + rnd.y * 62.83));
            float coreRad = 0.85 * sizeScale;
            float core = smoothstep(coreRad + aa, max(coreRad * 0.1, coreRad - aa), dist);
            float halo = 0.22 * exp2(-dist * (kLog2E / max(1.1 * sizeScale, 0.25)));
            float alpha = mix(0.32, 0.68, float(layer) * 0.5) * pulse;
            total += vec3(0.66, 0.78, 0.24) * (core + halo) * alpha;
        }
    }
    return min(total, vec3(0.65));
}

// Strictly ground-only (material.a > 0.98) high-res detail sharpening; never sharpens 2D sprites,
// raised models, or UI boundaries. Caller pre-validates the 4 cardinal mask neighbors.
vec3 detail(ivec2 fragPx, ivec2 srcMin, ivec2 srcMax, vec3 base)
{
    vec3 sum = texelFetch(scene, clamp(fragPx + ivec2( 1,  0), srcMin, srcMax), 0).rgb +
               texelFetch(scene, clamp(fragPx + ivec2(-1,  0), srcMin, srcMax), 0).rgb +
               texelFetch(scene, clamp(fragPx + ivec2( 0,  1), srcMin, srcMax), 0).rgb +
               texelFetch(scene, clamp(fragPx + ivec2( 0, -1), srcMin, srcMax), 0).rgb;
    return base + clamp((base - sum * 0.25) * 0.22, vec3(-0.028), vec3(0.028));
}

// Perceptually uniform Oklab color grading (preserves blacks & skin tones cleanly).
vec3 applyGradeOklab(vec3 lab, int mode)
{
    float lWeight = smoothstep(0.03, 0.35, lab.x);
    if (mode == 1)
    {
        // Warm / Amber (Warm Amber, Golden Hour): gentle golden warmth without clipping.
        lab.yz += vec2(0.009, 0.022) * lWeight;
        lab.x = clamp(lab.x * 1.01, 0.0, 1.0);
    }
    else if (mode == 2)
    {
        // Cool (Christmas, Rainy Evening): crisp winter/twilight blue shift.
        lab.yz = lab.yz * 0.92 + vec2(-0.007, -0.022) * lWeight;
    }
    else if (mode == 3)
    {
        // Rich Color (Cinematic GI): gentle perceptual S-curve + clean chroma boost.
        lab.x = clamp(mix(lab.x, smoothstep(0.0, 1.0, lab.x), 0.16), 0.0, 1.0);
        lab.yz *= 1.12;
    }
    else if (mode == 4)
    {
        // Pastel: soft storybook palette while keeping blacks clean.
        lab.yz *= 0.82;
        lab.x = mix(lab.x, 0.06 + lab.x * 0.90, lWeight);
    }
    else if (mode == 5)
    {
        // Filmic Neutral: restrained shadow toe and clean balanced chroma.
        lab.x = clamp(mix(lab.x, lab.x * lab.x * (3.0 - 2.0 * lab.x), 0.14), 0.0, 1.0);
        lab.yz *= 0.98;
    }
    else if (mode == 6)
    {
        // Vibrant JRPG: punchy midtones and crisp cerulean/amber separation.
        lab.x = clamp(mix(lab.x, smoothstep(0.0, 1.0, lab.x), 0.20), 0.0, 1.0);
        lab.yz *= 1.24;
    }
    else if (mode == 7)
    {
        // Twilight Noir: desaturated cool shadows with deep contrast.
        lab.x = clamp(mix(lab.x, pow(max(lab.x, 0.0), 1.18), 0.55), 0.0, 1.0);
        lab.yz = lab.yz * 0.48 + vec2(-0.008, -0.026) * lWeight;
    }
    else if (mode == 8)
    {
        // Sepia Memory: warm archival tint keeping deep blacks grounded.
        lab.yz = lab.yz * 0.22 + vec2(0.018, 0.056) * lWeight;
        lab.x = clamp(lab.x * 0.96, 0.0, 1.0);
    }
    return lab;
}

// Smooth Oklab + Kelvin solar-elevation cycle: Dawn (0.0) -> Noon (0.25) -> Golden (0.41) ->
// Dusk (0.50) -> Night (0.75).
void computeDaylightParams(float phaseNorm, float alt, out vec3 kelvinTint,
                           out float lScale, out float chromaScale,
                           out vec2 nightDawnGoldenTint, out float duskW)
{
    float cosA = cos(phaseNorm * kTwoPi);

    float dayW = smoothstep(-0.22, 0.58, alt);
    float nightW = smoothstep(0.14, -0.62, alt);
    float horizonW = exp2(-(alt * alt) * (kLog2E / 0.13));
    float dawnW = horizonW * smoothstep(-0.25, 0.65, cosA);
    duskW = horizonW * smoothstep(-0.25, 0.65, -cosA);
    float goldenDelta = phaseNorm - 0.41;
    goldenDelta -= round(goldenDelta);
    float goldenW = exp2(-(goldenDelta * goldenDelta) * (kLog2E / 0.0085));

    // Compute smooth Kelvin color temperature across the solar arc.
    float kelvin = mix(9400.0, 6350.0, dayW);
    kelvin = mix(kelvin, 3850.0, goldenW * 0.78);
    kelvin = mix(kelvin, 4200.0, dawnW * 0.72);
    kelvin = mix(kelvin, 3150.0, duskW * 0.80);
    kelvinTint = mix(vec3(1.0), kelvinBalance(kelvin), 0.48);

    // Smooth perceptual lightness & chroma adaptation (Purkinje shift at night, deep blacks).
    lScale = mix(0.58, 1.01, dayW);
    lScale = mix(lScale, 0.94, dawnW * 0.55);
    lScale = mix(lScale, 0.99, goldenW * 0.45);
    lScale = mix(lScale, 0.85, duskW * 0.65);

    chromaScale = mix(0.74, 1.02, dayW);
    chromaScale = mix(chromaScale, 1.08, goldenW * 0.5);

    nightDawnGoldenTint = vec2(-0.011, -0.042) * nightW
                        + vec2( 0.018,  0.010) * dawnW
                        + vec2( 0.014,  0.032) * goldenW;

    int timeVariant = int(styleParams.z + 0.5);
    if (timeVariant == 1)
    {
        // Blue Hour: deep cobalt twilight with cool luminous shadows.
        kelvinTint = mix(vec3(1.0), kelvinBalance(10800.0), 0.62);
        lScale = 0.72;
        chromaScale = 0.86;
        nightDawnGoldenTint = vec2(-0.012, -0.052);
        duskW = 0.0;
    }
    else if (timeVariant == 2)
    {
        // Overcast: diffused cool slate daylight with softer contrast.
        kelvinTint = mix(vec3(1.0), kelvinBalance(7400.0), 0.36);
        lScale = 0.90;
        chromaScale = 0.78;
        nightDawnGoldenTint = vec2(-0.004, -0.014);
        duskW = 0.0;
    }
    else if (timeVariant == 3)
    {
        // Blood Moon: dramatic crimson-indigo nocturnal atmosphere.
        kelvinTint = mix(vec3(1.0), vec3(1.24, 0.68, 0.72), 0.55);
        lScale = 0.64;
        chromaScale = 0.94;
        nightDawnGoldenTint = vec2(0.036, 0.010);
        duskW = 0.0;
    }
}

vec3 applyDaylightOklab(vec3 lab, float lScale, float chromaScale,
                        vec2 nightDawnGoldenTint, float duskW)
{
    float midGate = smoothstep(0.035, 0.42, lab.x);
    vec2 tint = nightDawnGoldenTint
              + mix(vec2(0.006, -0.022), vec2(0.030, 0.024), lab.x) * duskW;
    lab.x = clamp(lab.x * lScale, 0.0, 1.0);
    lab.yz = lab.yz * chromaScale + tint * midGate;
    return lab;
}

// Single Oklab round-trip covering color grading, daylight cycle, or both combined.
vec3 gradeAndDaylight(vec3 base, int palette, float sunPhase, float sunSin, float dayMix)
{
    vec3 lin = srgbToLinear(base);
    if (palette != 0 && dayMix <= 0.0)
    {
        vec3 lab = applyGradeOklab(linearToOklab(lin), palette);
        return linearToSrgb(oklabToLinear(lab));
    }

    vec3 kelvinTint;
    float lScale;
    float chromaScale;
    vec2 baseTint;
    float duskW;
    computeDaylightParams(sunPhase, sunSin, kelvinTint, lScale, chromaScale, baseTint, duskW);

    if (palette == 0)
    {
        vec3 lab = linearToOklab(lin * kelvinTint);
        lab = applyDaylightOklab(lab, lScale, chromaScale, baseTint, duskW);
        return mix(base, linearToSrgb(oklabToLinear(lab)), dayMix);
    }

    vec3 lab = applyGradeOklab(linearToOklab(lin), palette);
    vec3 dayLab = applyDaylightOklab(lab, lScale, chromaScale, baseTint, duskW);
    vec3 outLin = oklabToLinear(mix(lab, dayLab, dayMix)) * mix(vec3(1.0), kelvinTint, dayMix);
    return linearToSrgb(outLin);
}

float sampleEmitLin(vec2 p)
{
    vec4 s = surfaceClamped(p);
    if (s.a < 0.1)
        return -1.0;
    float pk = max3(s.rgb);
    return pk * pk;
}

float smoothEmitEnergy(vec2 p)
{
    vec2 base = floor(p - 0.5) + 0.5;
    vec2 f = clamp(p - 0.5 - floor(p - 0.5), vec2(0.0), vec2(1.0));
    float bSum = 0.0;
    float bW = 0.0;
    float bw[4] = float[4]((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y),
                           (1.0 - f.x) * f.y, f.x * f.y);
    const vec2 bo[4] = vec2[4](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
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
    const vec2 cardinals[4] = vec2[4](vec2(1.0, 0.0), vec2(-1.0, 0.0),
                                      vec2(0.0, 1.0), vec2(0.0, -1.0));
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

void main()
{
    vec2 p = vUv * maskRect.zw;
    vec2 pCell = floor(p) + 0.5;
    ivec2 srcMin = ivec2(srcRect.xy);
    ivec2 srcMax = max(ivec2(srcRect.xy + srcRect.zw) - ivec2(1), srcMin);
    ivec2 fragPx = clamp(ivec2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    result = textureLod(scene, sceneUv, 0.0);
    vec4 tag = surface(pCell);
    if (tag.a < 0.1)
        return;

    // Strict UI/menu/cutscene border guard so weather/mist/daylight never bleed onto text.
    // Reuse these 4 cardinal mask alphas for ground-only detail sharpening below.
    float aR = surfaceClamped(pCell + vec2( 1.0,  0.0)).a;
    float aL = surfaceClamped(pCell + vec2(-1.0,  0.0)).a;
    float aD = surfaceClamped(pCell + vec2( 0.0,  1.0)).a;
    float aU = surfaceClamped(pCell + vec2( 0.0, -1.0)).a;
    float minNeighborA = min(min(aR, aL), min(aD, aU));
    if (minNeighborA < 0.1)
        return;

    vec3 base = result.rgb;
    float visibility = smoothstep(0.04, 0.20, max3(base));
    int flags = int(params.x);
    int region = flags & 15;
    float t = params.y / 30.0;
    int palette = styleParams.y > 0.5 ? int(styleParams.y + 0.5) : ((flags >> 11) & 7);
    float sunPhase = camera.w;
    float sunSin = sunPhase >= 0.0 ? sin(sunPhase * kTwoPi) : 1.0;
    bool spellEmit = abs(tag.a - (253.0 / 255.0)) <= 0.003;
    bool actor = tag.a < 0.9;
    bool ground = tag.a > 0.98 && !spellEmit;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    float outScale = max(maskToSrc.y, 1.0);
    float aa = 1.0 / outScale;
    float sizeScale = clamp(pow(outScale, -0.55), 0.22, 1.0);

    bool interiorGround = ground && minNeighborA > 0.98 &&
                          pCell.x >= 1.0 && pCell.y >= 1.0 &&
                          pCell.x < maskRect.z - 1.0 && pCell.y < maskRect.w - 1.0;
    if ((flags & 32768) != 0 && interiorGround)
        base = max(base + (detail(fragPx, srcMin, srcMax, base) - base) * fxScale.y, vec3(0.0));
    bool doDaylight = ((flags & 65536) != 0) && sunPhase >= 0.0;
    if (palette != 0 || doDaylight)
    {
        float dayMix = 0.0;
        if (doDaylight)
        {
            float emitLin = smoothEmitEnergy(p);
            float pixelGlow = smoothstep(0.28, 0.85, max3(base));
            float protect = smoothstep(0.05, 0.55, emitLin) * pixelGlow;
            float coreGlow = smoothstep(0.72, 0.98, max3(base)) * smoothstep(0.008, 0.12, emitLin);
            float emitProtect = 1.0 - max(protect, coreGlow * 0.85);
            dayMix = (actor ? 0.62 : 1.0) * emitProtect;
        }
        base = gradeAndDaylight(base, palette, sunPhase, sunSin, dayMix);
    }
    if (actor)
    {
        result.rgb = mix(result.rgb, base, visibility);
        return;
    }

    vec2 cam = camera.xy;
    float yaw = camera.z;
    int mode = styleParams.x > 0.5 ? int(styleParams.x + 0.5) : ((flags >> 8) & 7);

    if ((flags & 16384) != 0)
    {
        vec2 mp = p - cam * 0.45;
        float bank = sin(mp.y * 0.062 + sin(mp.x * 0.022 + t * 0.22) + t * 0.14);
        float mist = smoothstep(-0.55, 1.0, bank) * (0.11 - vUv.y * 0.07) * fxScale.x;
        vec3 mistColor = doDaylight
            ? mix(vec3(0.28, 0.36, 0.52), vec3(0.72, 0.78, 0.85),
                  smoothstep(-0.35, 0.45, sunSin))
            : vec3(0.68, 0.75, 0.83);
        base = mix(base, mistColor, mist);
    }
    if ((flags & 32) != 0)
    {
        float daylightWeight = smoothstep(-0.45, 0.65, sunSin);
        vec2 cp = p - cam * 0.40;
        float cloud = sin(cp.x * 0.022 + t * 0.17) + cos(cp.y * 0.036 + t * 0.11);
        base *= 1.0 - vec3(0.16, 0.125, 0.068) * mix(0.32, 1.0, daylightWeight) *
                smoothstep(-0.2, 1.65, cloud);
        if (region == 2)
        {
            float canopy = sin(cp.x * 0.27 + t) + sin(cp.y * 0.29 + cloud) +
                           sin(dot(cp, vec2(0.19, 0.15)) - t * 0.5);
            float shafts = sin(dot(cp, vec2(0.063, 0.027)) + cloud * 0.45);
            float sun = smoothstep(1.1, 2.9, canopy) + 0.50 * smoothstep(0.70, 1.0, shafts);
            base += mix(vec3(0.016, 0.024, 0.048), vec3(0.13, 0.105, 0.050), daylightWeight) * sun;
        }
    }
    if ((flags & 64) != 0)
        base = max(base + (water(pCell, t, base, maskToSrc) - base) * fxScale.z, vec3(0.0));
    int reflMask = int(reflectParams.z + 0.5);
    if (reflectParams.x > 0.001 && reflMask > 0 && ground)
        base = planarReflection(pCell, t, base, maskToSrc, reflectParams.x, reflectParams.y, reflMask);
    if ((flags & 16) != 0 && !(mode == 4 && region == 2))
        base += particles(p, t, region, cam, yaw, aa, sizeScale) * fxScale.w;
    if (mode != 0)
        base += weather(p, t, mode, cam, yaw, aa, sizeScale);
    if ((flags & 128) != 0)
    {
        float stepPhase = params.y / 10.0;
        float age = fract(stepPhase);
        float side = mod(floor(stepPhase), 2.0) * 2.0 - 1.0;
        vec2 d = p - params.zw - vec2(side * (3.0 + age * 6.0), 2.0 - age * 4.0);
        float flecks = max(0.0, 1.0 - length(d) * 0.55) + max(0.0, 1.0 - length(d + vec2(3.0, 1.0)));
        base += (region == 2 ? vec3(0.12, 0.18, 0.03) : vec3(0.22, 0.17, 0.11)) * flecks *
                (1.0 - age) * tintParams.w;
    }

    if (fogParams.a > 0.001)
    {
        float heightFactor = clamp(1.0 - vUv.y * 0.55, 0.25, 1.0);
        float fogAmt = fogParams.a * heightFactor;
        float depth = sampleViewDepth(p);
        if (depth > 0.0 && styleParams.w > 0.0)
        {
            float expFog = 1.0 - exp2(-depth * fogParams.a * styleParams.w * kLog2E);
            fogAmt = max(fogAmt * 0.45, expFog);
        }
        base = mix(base, fogParams.rgb, clamp(fogAmt, 0.0, 0.90));
    }
    if (any(notEqual(tintParams.rgb, vec3(1.0))))
    {
        base *= tintParams.rgb;
    }
    vec3 finalRgb = reflectParams.w > 0.5 ? max(base, vec3(0.0)) : clamp(base, 0.0, 1.0);
    result.rgb = mix(result.rgb, finalRgb, visibility);
}
