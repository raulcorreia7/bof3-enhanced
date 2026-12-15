#version 450

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 3, binding = 0) uniform FieldUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 result;

vec4 surface(vec2 p)
{
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, maskRect.zw)))
        return vec4(0.0);
    return texelFetch(mask, ivec2(maskRect.xy + p), 0);
}

vec3 colorAt(vec2 p)
{
    return texelFetch(scene, ivec2(srcRect.xy + p * srcRect.zw / maskRect.zw), 0).rgb;
}

float noise(vec2 cell)
{
    vec3 n = fract(cell.xyx * vec3(0.1031, 0.1030, 0.0973));
    n += dot(n, n.yzx + 33.33);
    return fract((n.x + n.y) * n.z);
}

vec3 particles(vec2 p, float t, int region)
{
    bool leaf = region == 2;
    bool camp = region == 4;
    if (region == 6)
    {
        p.x -= floor(t * 11.0);
        p.y += floor(2.0 * sin(t + p.x * 0.06));
    }
    float size = leaf ? 48.0 : (camp ? 6.0 : 32.0);
    vec2 cell = floor(p / size);
    float seed = noise(cell);
    float age = fract(t * (camp ? 0.45 : 0.16) + seed);
    float fade = 4.0 * age * (1.0 - age);
    float x = 0.5 + 0.3 * sin(seed * 41.0 + age * 5.0);
    vec2 center = (cell + vec2(x, camp ? 1.0 - age : age)) * size;
    vec2 d = abs(floor(p) - floor(center));
    if (d.y > 0.0 || d.x > (leaf ? 1.0 : 0.0))
        return vec3(0.0);
    if (camp)
    {
        vec2 origin = vec2(center.x, (cell.y + 1.0) * size + 8.0);
        vec4 source = surface(origin);
        return vec3(0.50, 0.20, 0.04) * fade * max(0.0, source.r - source.b);
    }
    return (leaf ? vec3(0.14, 0.12, -0.035) : vec3(0.16, 0.14, 0.11)) * fade;
}

vec3 water(vec2 p, float t, vec3 base)
{
    if (min(base.g, base.b) - base.r < 0.075 || base.b < 0.23)
        return base;
    float wave = sin(0.32 * p.y + t * 1.7 + sin(p.x * 0.10)) + sin(0.17 * p.x - t);
    vec2 q = p + vec2(round(wave * 0.65), -1.0);
    if (surface(q).a < 0.9)
        return base;
    vec3 refracted = colorAt(q);
    if (min(refracted.g, refracted.b) - refracted.r < 0.075)
        return base;
    float caustic = smoothstep(1.56, 1.99, wave);
    vec3 color = mix(base, refracted, 0.18) + vec3(0.10, 0.16, 0.18) * caustic;
    for (int i = 1; i <= 12; ++i)
    {
        float h = float(i);
        vec2 samplePoint = vec2(q.x, p.y - h * 2.0);
        float height = surface(samplePoint).a * 128.0 - 32.0;
        if (abs(height - h) < 0.65)
            return mix(color, colorAt(samplePoint), 0.18 * (1.0 - h / 13.0));
    }
    return color;
}

vec3 weather(vec2 p, float t, int mode)
{
    if (mode == 4)
        return particles(p, t, 2);
    bool rain = mode == 2;
    bool snow = mode == 3;
    float scale = rain ? 15.0 : (snow ? 24.0 : 40.0);
    vec2 cell = floor(p / scale);
    float seed = noise(cell);
    float age = fract(t * (rain ? 4.0 : 0.34) + seed);
    float fade = 4.0 * age * (1.0 - age);
    float sideways = sin(27.0 * seed + age * 4.0);
    vec2 center = cell + vec2(0.5 + 0.3 * sideways, age);
    if (rain)
        center.x = 0.3 + 0.6 * seed - 0.2 * age;
    else if (!snow)
        center.y = 0.5 + 0.31 * sin(t * 0.72 + seed * 23.0);
    vec2 d = floor(p) - floor(center * scale);
    if (rain)
    {
        float streak = step(abs(d.x + round(d.y * 0.25)), 0.1) * step(abs(d.y), 2.0);
        return vec3(0.095, 0.135, 0.18) * streak * fade;
    }
    if (snow)
        return vec3(0.45, 0.50, 0.56) * fade * step(length(d), seed > 0.8 ? 1.0 : 0.1);
    float pulse = smoothstep(0.1, 0.85, sin(t * 2.3 + seed * 71.0));
    return vec3(0.64, 0.78, 0.22) * pulse * (step(length(d), 0.1) + 0.25 * exp(-length(d) * 0.7));
}

vec3 detail(vec2 p, vec3 base)
{
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i == 0 ? 1 : (i == 1 ? -1 : 0), i == 2 ? 1 : (i == 3 ? -1 : 0));
        if (surface(q).a < 0.9)
            return base;
        sum += colorAt(q);
    }
    return base + clamp((base - sum * 0.25) * 0.24, vec3(-0.035), vec3(0.035));
}

vec3 grade(vec3 base, int mode)
{
    vec3 luma = vec3(dot(base, vec3(0.2126, 0.7152, 0.0722)));
    if (mode == 1)
        return base * vec3(1.11, 1.01, 0.86) + vec3(0.035, 0.009, 0.0);
    if (mode == 2)
        return mix(luma, base, 0.87) * vec3(0.86, 0.97, 1.1) + vec3(0.0, 0.012, 0.035);
    if (mode == 3)
        return (mix(luma, base, 1.18) - 0.36) * 1.08 + 0.36;
    return mix(luma, base, 0.82) * 0.94 + vec3(0.095, 0.078, 0.088);
}

vec3 daylight(vec3 base, int phase)
{
    float angle = float(phase - 1) * (6.28318530718 / 256.0);
    float altitude = sin(angle);
    float day = smoothstep(-0.4, 0.6, altitude);
    vec3 night = base * vec3(0.44, 0.52, 0.77) + vec3(0.016, 0.028, 0.085);
    vec3 noon = base * vec3(1.07, 1.06, 1.01) + vec3(0.019, 0.018, 0.004);
    vec3 dawn = base * vec3(0.98, 0.82, 0.88) + vec3(0.070, 0.027, 0.046);
    vec3 dusk = base * vec3(1.14, 0.76, 0.59) + vec3(0.063, 0.016, 0.018);
    vec3 horizon = mix(dusk, dawn, smoothstep(-0.9, 0.9, cos(angle)));
    return mix(mix(night, noon, day), horizon, 1.0 - smoothstep(0.0, 0.55, abs(altitude)));
}

void main()
{
    vec2 p = floor(vUv * maskRect.zw) + 0.5;
    result = texelFetch(scene, ivec2(srcRect.xy + gl_FragCoord.xy), 0);
    vec4 tag = surface(p);
    if (tag.a < 0.1)
        return;
    vec3 base = result.rgb;
    float visibility = smoothstep(0.05, 0.22, max(base.r, max(base.g, base.b)));
    int flags = int(params.x);
    int region = flags & 15;
    float t = floor(params.y * 0.5) / 15.0;
    int phase = flags >> 16;
    int palette = (flags >> 11) & 7;
    bool actor = tag.a < 0.9;
    if ((flags & 32768) != 0 && !actor)
        base = detail(p, base);
    if (palette != 0)
        base = grade(base, palette);
    if (phase > 0 && max(tag.r, max(tag.g, tag.b)) < 0.1)
        base = mix(base, daylight(base, phase), actor ? 0.50 : 1.0);
    if (actor)
    {
        result.rgb = mix(result.rgb, base, visibility);
        return;
    }
    int mode = (flags >> 8) & 7;
    if ((flags & 16384) != 0)
    {
        float bank = sin(p.y * 0.067 + sin(p.x * 0.023 + t * 0.22) + t * 0.14);
        float mist = smoothstep(-0.6, 1.0, bank) * (0.13 - vUv.y * 0.08);
        base = mix(base, vec3(0.67, 0.74, 0.82), mist);
    }
    if ((flags & 32) != 0)
    {
        float altitude = phase == 0 ? 1.0 : sin(float(phase - 1) * (6.28318530718 / 256.0));
        float daylightWeight = smoothstep(-0.45, 0.65, altitude);
        float cloud = sin(p.x * 0.022 + t * 0.17) + cos(p.y * 0.036 + t * 0.11);
        base *= 1.0 - vec3(0.18, 0.14, 0.075) * mix(0.35, 1.0, daylightWeight) * smoothstep(-0.2, 1.65, cloud);
        if (region == 2)
        {
            float canopy = sin(p.x * 0.27 + t) + sin(p.y * 0.29 + cloud) + sin(dot(p, vec2(0.19, 0.15)) - t * 0.5);
            float shafts = sin(dot(p, vec2(0.063, 0.027)) + cloud * 0.45);
            float sun = smoothstep(1.1, 2.9, canopy) + 0.52 * smoothstep(0.70, 1.0, shafts);
            base += mix(vec3(0.018, 0.027, 0.052), vec3(0.14, 0.115, 0.055), daylightWeight) * sun;
        }
    }
    if ((flags & 64) != 0)
        base = water(p, t, base);
    if ((flags & 16) != 0 && !(mode == 4 && region == 2))
        base += particles(p, t, region);
    if (mode != 0)
        base += weather(p, t, mode);
    if ((flags & 128) != 0)
    {
        float phase = params.y / 10.0;
        float age = fract(phase);
        float side = mod(floor(phase), 2.0) * 2.0 - 1.0;
        vec2 d = p - params.zw - vec2(side * (3.0 + age * 6.0), 2.0 - age * 4.0);
        float flecks = max(0.0, 1.0 - length(d) * 0.55) + max(0.0, 1.0 - length(d + vec2(3.0, 1.0)));
        base += (region == 2 ? vec3(0.12, 0.18, 0.03) : vec3(0.24, 0.18, 0.12)) * flecks * (1.0 - age);
    }
    result.rgb = mix(result.rgb, base, visibility);
}
