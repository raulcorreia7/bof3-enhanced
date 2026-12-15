#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 3, binding = 0) uniform LightUbo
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

vec3 lightAt(vec2 p)
{
    vec2 probe = clamp(p / params.x, vec2(0.5), ceil(maskRect.zw / params.x) - 0.5);
    return textureLod(radiance, probe / vec2(textureSize(radiance, 0)), 0.0).rgb;
}

float energy(vec2 p)
{
    vec3 incoming = lightAt(p);
    return max(incoming.r, max(incoming.g, incoming.b));
}

vec2 shadowSlope(vec2 p, out float strength)
{
    vec2 slope = (int(params.w) & 1) != 0 ? vec2(0.65, 1.5) : vec2(0.42, 1.25);
    int phase = int(params.w) >> 5;
    if (phase > 0)
    {
        float azimuth = float(phase - 1) * (6.28318530718 / 256.0);
        float lateral = cos(azimuth);
        slope.x = (0.12 + lateral * 0.82) * (slope.y > 1.3 ? 1.0 : 0.6);
        slope.y = 1.0 + (slope.y - 1.0) * (0.65 + 0.60 * abs(lateral));
    }
    strength = 0.0;
    if (params.x > 0.0)
    {
        vec2 dx = vec2(14.0, 0.0);
        vec2 dy = vec2(0.0, 12.0);
        vec2 gradient = vec2(energy(p - dx) - energy(p + dx), energy(p - dy) - energy(p + dy));
        float contrast = length(gradient);
        strength = smoothstep(0.012, 0.095, contrast);
        vec2 direction = gradient / max(contrast, 0.001);
        slope = mix(slope, vec2(0.80 * direction.x, slope.y + 0.18 * direction.y), strength);
    }
    return slope;
}

float contact(vec2 p)
{
    float strength;
    vec2 slope = shadowSlope(p, strength);
    int taps = (int(params.w) & 1) != 0 ? 32 : 14;
    float coverage = 0.0;
    float relief = 0.0;
    for (int i = 1; i <= taps; ++i)
    {
        float h = float(i + max(i - 16, 0));
        float tag = surface(p - slope * h).a;
        if (tag < 0.1)
            break;
        if (tag > 0.9 && tag < 0.98)
            relief += max(0.0, 1.0 - h * 2.0 / float(taps));
        float height = tag * 128.0 - 32.0;
        coverage += (1.0 - smoothstep(0.5, 2.5, abs(height - h))) * (1.0 - float(i) / float(taps));
    }
    float density = (int(params.w) & 1) != 0 ? 0.30 : 0.20;
    float silhouette = smoothstep(0.0, 4.0, coverage);
    return (density + 0.06 * strength) * max(silhouette, 0.57 * smoothstep(0.0, 4.0, relief));
}

vec3 bounce(vec2 p, bool actor)
{
    vec3 reflected = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -2.0 : 2.0, (i & 1) == 0 ? -2.0 : 2.0);
        float neighbor = surface(q).a;
        if (neighbor < 0.1 || surface((p + q) * 0.5).a < 0.1)
            continue;
        vec3 albedo = texelFetch(scene, ivec2(srcRect.xy + q * srcRect.zw / maskRect.zw), 0).rgb;
        vec3 incident = lightAt(q);
        reflected += incident * albedo;
        if (actor && neighbor > 0.9)
            reflected += incident * (params.x == 2.0 ? 2.5 : 0.85);
    }
    return reflected * 0.075;
}

vec3 colorAt(vec2 p)
{
    return texelFetch(scene, ivec2(srcRect.xy + p * srcRect.zw / maskRect.zw), 0).rgb;
}

float occlusion(vec2 p, vec3 base)
{
    const vec2 taps[4] = vec2[4](vec2(1, 0), vec2(0, 1), vec2(-1, 0), vec2(0, -1));
    float shade = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        // Only raised geometry casts contact shade. Dark texels are often sprite outlines.
        float tag = surface(p + taps[i] * 2.0).a;
        if (tag > 0.1 && tag < 0.98)
            shade += 0.06;
    }
    return min(shade, 0.12) * smoothstep(0.03, 0.3, max(base.r, max(base.g, base.b)));
}

vec3 rim(vec2 p)
{
    const vec2 taps[3] = vec2[3](vec2(-1, 0), vec2(0, -1), vec2(1, 0));
    vec3 edge = vec3(0.0);
    for (int i = 0; i < 3; ++i)
    {
        vec2 q = p + taps[i];
        if (surface(q).a > 0.9)
        {
            vec3 sky = vec3(0.08, 0.115, 0.15) * (i == 1 ? 1.0 : 0.5);
            vec3 local = params.x > 0.0 ? lightAt(p + taps[i] * 5.0) * params.z : vec3(0.0);
            edge = max(edge, sky + min(local * 1.8, vec3(0.36)));
        }
    }
    return edge;
}

vec3 shafts(vec2 p)
{
    vec3 scatter = vec3(0.0);
    float visibility = 1.0;
    for (int i = 1; i <= 12; ++i)
    {
        vec2 q = p + vec2(1.0, -2.0) * float(i);
        vec4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        scatter += visibility * tap.rgb;
        float luma = dot(colorAt(q), vec3(0.25, 0.60, 0.15));
        visibility *= smoothstep(0.01, 0.12, luma) * (tap.a < 0.9 ? 0.50 : 0.9);
        if (visibility < 0.035)
            break;
    }
    return min(scatter * 0.045 * params.z, vec3(0.22));
}

void main()
{
    vec2 p = vUv * maskRect.zw;
    result = texelFetch(scene, ivec2(srcRect.xy + gl_FragCoord.xy), 0);
    vec4 material = surface(p);
    if (material.a < 0.1)
        return;
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -1.0 : 1.0, (i & 1) == 0 ? -1.0 : 1.0);
        if (surface(q).a < 0.1)
            return;
    }

    vec3 base = result.rgb;
    int flags = int(params.w);
    bool actor = material.a < 0.9;
    float shadow = 0.0;
    if (params.y > 0.0 && material.a > 0.98)
        shadow = contact(p) * params.y;
    if ((flags & 2) != 0 && material.a > 0.98)
        shadow = max(shadow, occlusion(p, base));
    if (params.x > 0.0)
    {
        vec3 incoming = lightAt(p) + bounce(p, material.a < 0.9);
        float peak = max(incoming.r, max(incoming.g, incoming.b));
        vec3 diffuse = incoming * (0.36 + 0.42 * base);
        vec3 exposure = min(diffuse, vec3(0.28));
        if (params.x == 2.0)
            exposure = incoming * (6.0 + 4.0 * base) / (1.0 + 12.0 * peak);
        exposure = exposure * params.z / (1.0 + exposure * (params.z - 1.0));
        base += (1.0 - base) * exposure * smoothstep(0.0, 0.08, max(base.r, max(base.g, base.b)));
    }
    if ((flags & 4) != 0 && actor)
        base += (1.0 - base) * rim(p) * smoothstep(0.01, 0.16, max(base.r, max(base.g, base.b)));
    if ((flags & 8) != 0)
        base += (1.0 - base) * shafts(p) * smoothstep(0.0, 0.08, max(base.r, max(base.g, base.b)));
    if ((flags & 16) != 0)
    {
        // Limit the combined glow from overlapping spells, rims and shafts without shifting hue.
        vec3 added = base - result.rgb;
        float peak = max(added.r, max(added.g, added.b));
        float highlight = max(result.r, max(result.g, result.b));
        float gain = 1.0 - smoothstep(0.65, 1.0, highlight);
        base = result.rgb + added * gain / (1.0 + 4.0 * peak);
    }
    result.rgb = base * (1.0 - vec3(1.0, 0.96, 0.84) * shadow);
}
