#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 3, binding = 0) uniform LightAoUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
    vec4 extra;
};
layout(location = 0) out vec4 result;

const float kTwoPi = 6.28318530718;

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec4 surface(vec2 p)
{
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, maskRect.zw)))
        return vec4(0.0);
    return texelFetch(mask, ivec2(maskRect.xy + p), 0);
}

vec3 colorAt(vec2 p, vec2 maskToSrc)
{
    return texelFetch(scene, ivec2(srcRect.xy + p * maskToSrc), 0).rgb;
}

vec3 lightAt(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 probe = clamp(p / params.x, vec2(0.5), radMax);
    return textureLod(radiance, probe * invRadSize, 0.0).rgb;
}

float energy(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec3 incoming = lightAt(p, radMax, invRadSize);
    return max(incoming.r, max(incoming.g, incoming.b));
}

vec2 shadowSlope(vec2 p, int flags, vec2 radMax, vec2 invRadSize, out float strength)
{
    vec2 slope = (flags & 1) != 0 ? vec2(0.60, 1.45) : vec2(0.40, 1.25);
    if (extra.x >= 0.0)
    {
        float azimuth = extra.x * kTwoPi;
        float lateral = cos(azimuth);
        slope.x = (0.12 + lateral * 0.82) * (slope.y > 1.3 ? 1.0 : 0.6);
        slope.y = 1.0 + (slope.y - 1.0) * (0.65 + 0.60 * abs(lateral));
    }
    strength = 0.0;
    if (params.x > 0.0)
    {
        vec2 dx = vec2(14.0, 0.0);
        vec2 dy = vec2(0.0, 12.0);
        vec2 gradient = vec2(energy(p - dx, radMax, invRadSize) - energy(p + dx, radMax, invRadSize),
                             energy(p - dy, radMax, invRadSize) - energy(p + dy, radMax, invRadSize));
        float contrast = length(gradient);
        strength = smoothstep(0.008, 0.075, contrast);
        vec2 direction = gradient / max(contrast, 0.001);
        slope = mix(slope, vec2(0.80 * direction.x, slope.y + 0.18 * direction.y), strength);
    }
    return slope;
}

float contact(vec2 p, int flags, vec2 radMax, vec2 invRadSize)
{
    float strength;
    vec2 slope = shadowSlope(p, flags, radMax, invRadSize, strength);
    int taps = (flags & 1) != 0 ? 28 : 14;
    float invTaps = 1.0 / float(taps);
    float coverage = 0.0;
    float relief = 0.0;

    for (int i = 1; i <= taps; ++i)
    {
        float h = float(i + max(i - 14, 0));
        float tag = surface(p - slope * h).a;
        if (tag < 0.1)
            break;
        float falloff = 1.0 - float(i) * invTaps;
        if (tag > 0.9 && tag < 0.98)
        {
            relief += max(0.0, 1.0 - h * 2.0 * invTaps);
        }
        else if (tag <= 0.9)
        {
            float height = tag * 128.0 - 32.0;
            coverage += (1.0 - smoothstep(0.4, 2.6, abs(height - h))) * falloff;
        }
    }
    // Restrained soft shadow density so retail PS1 ground shadows never double-darken.
    float density = (flags & 1) != 0 ? 0.24 : 0.17;
    float silhouette = smoothstep(0.0, 3.8, coverage);
    return (density + 0.04 * strength) * max(silhouette, 0.52 * smoothstep(0.0, 4.0, relief));
}

// Height-gated, edge-aware ground ambient occlusion with anti-double-darkening.
// Actors only cast ground contact AO near their feet (height <= 5px) and below/beside them,
// and already-dark retail shadow/outline pixels are smoothly attenuated via smoothstep(0.08, 0.35, luma).
float occlusion(vec2 p, vec3 base, vec2 maskToSrc)
{
    const vec2 dirs[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2( 0.7071, -0.7071), vec2(-0.7071, -0.7071),
        vec2( 0.7071,  0.7071), vec2(-0.7071,  0.7071));
    float baseLuma = dot(base, vec3(0.2126, 0.7152, 0.0722));
    float darkGate = smoothstep(0.08, 0.35, baseLuma);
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
                // Raised wall/model crease occlusion, attenuated across dark cutout/outline edges.
                float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
                float edgeAtten = smoothstep(0.08, 0.30, qLuma);
                shade += 0.026 * w * edgeAtten;
            }
            else if (d.y <= 0.1)
            {
                // 2D character sprite: only feet/ankles (height <= 5px) ground onto floor below.
                float height = tag * 128.0 - 32.0;
                float footWeight = 1.0 - smoothstep(0.0, 5.0, height);
                shade += 0.052 * w * footWeight;
            }
        }
    }
    return min(shade, 0.18) * darkGate;
}

vec3 shafts(vec2 p, vec2 maskToSrc)
{
    vec2 dir = vec2(1.0, -2.0);
    if (extra.x >= 0.0)
    {
        float lateral = cos(extra.x * kTwoPi);
        dir.x = clamp(0.2 + lateral * 1.1, -1.2, 1.2);
    }
    vec3 scatter = vec3(0.0);
    float visibility = 1.0;
    for (int i = 1; i <= 10; ++i)
    {
        vec2 q = p + dir * float(i);
        vec4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        float peak = max(tap.r, max(tap.g, tap.b));
        float emitGate = smoothstep(0.45, 0.85, peak);
        scatter += visibility * srgbToLinear(tap.rgb) * emitGate;
        float luma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
        visibility *= smoothstep(0.02, 0.14, luma) * (tap.a < 0.9 ? 0.52 : 0.90);
        if (visibility < 0.04)
            break;
    }
    return min(scatter * 0.036 * params.z, vec3(0.14));
}

void main()
{
    vec2 p = gl_FragCoord.xy;
    vec4 material = surface(p);
    if (material.a < 0.1)
    {
        result = vec4(0.0);
        return;
    }

    int flags = int(params.w);
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    float shadow = 0.0;
    bool ground = material.a > 0.98;

    if (ground)
    {
        vec3 base = colorAt(p, maskToSrc);
        if (params.y > 0.0)
        {
            vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
            vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);
            float baseLuma = dot(base, vec3(0.2126, 0.7152, 0.0722));
            float darkGate = smoothstep(0.06, 0.30, baseLuma);
            shadow = min(contact(p, flags, radMax, invRadSize) * params.y * darkGate, 0.42);
        }
        if ((flags & 2) != 0)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
        }
    }

    vec3 shaftLight = (flags & 8) != 0 ? shafts(p, maskToSrc) : vec3(0.0);
    result = vec4(shaftLight, shadow);
}
