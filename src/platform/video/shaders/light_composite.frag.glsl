#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 2, binding = 3) uniform sampler2D gather;
layout(set = 3, binding = 0) uniform LightUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 result;

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

vec4 surface(vec2 p)
{
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, maskRect.zw)))
        return vec4(0.0);
    return texelFetch(mask, ivec2(maskRect.xy + p), 0);
}

vec4 surfaceClamped(vec2 p)
{
    vec2 c = clamp(p, vec2(0.0), maskRect.zw - vec2(1.0));
    return texelFetch(mask, ivec2(maskRect.xy + c), 0);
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

// Gentle linear-space GI bounce (0.15-0.25 range) avoiding over-bright actor halos.
vec3 bounce(vec2 p, bool actor, vec2 maskToSrc, vec2 radMax, vec2 invRadSize)
{
    vec3 reflected = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -2.0 : 2.0, (i & 1) == 0 ? -2.0 : 2.0);
        float neighbor = surface(q).a;
        if (neighbor < 0.1 || surface((p + q) * 0.5).a < 0.1)
            continue;
        vec3 albedoLin = srgbToLinear(colorAt(q, maskToSrc));
        vec3 incidentLin = lightAt(q, radMax, invRadSize);
        reflected += incidentLin * albedoLin;
        if (actor && neighbor > 0.9)
            reflected += incidentLin * 0.22;
    }
    return reflected * 0.05;
}

vec3 rim(vec2 p, vec2 radMax, vec2 invRadSize)
{
    const vec2 taps[3] = vec2[3](vec2(-1.0, 0.0), vec2(0.0, -1.0), vec2(1.0, 0.0));
    vec3 edge = vec3(0.0);
    for (int i = 0; i < 3; ++i)
    {
        vec2 q = p + taps[i];
        if (surface(q).a > 0.9)
        {
            vec3 sky = vec3(0.032, 0.048, 0.068) * (i == 1 ? 1.0 : 0.48);
            vec3 local = params.x > 0.0 ? lightAt(p + taps[i] * 5.0, radMax, invRadSize) * params.z
                                        : vec3(0.0);
            edge = max(edge, sky + min(local * 0.45, vec3(0.12)));
        }
    }
    return edge;
}

// Edge- and depth-aware bilateral filter/upsample of the 1x/half-res AO + soft shadow buffer.
// Only averages ground texels with ground texels, weighted by luma similarity, and attenuates
// over already-dark retail PS1 shadow pixels and 2D sprite cutout edges.
float filteredShadow(vec2 p, vec3 baseSrgb, vec2 maskToSrc, ivec2 gatherMax)
{
    float baseLuma = dot(baseSrgb, vec3(0.2126, 0.7152, 0.0722));
    float darkGate = smoothstep(0.08, 0.35, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    bool upsample = srcRect.z > maskRect.z * 1.25;
    float sum = 0.0;
    float wSum = 0.0;

    if (upsample)
    {
        vec2 f = fract(p - 0.5);
        vec2 baseCell = floor(p - 0.5) + 0.5;
        for (int i = 0; i < 4; ++i)
        {
            vec2 off = vec2(float(i & 1), float(i >> 1));
            vec2 q = baseCell + off;
            if (surface(q).a <= 0.98)
                continue;
            vec2 sp = mix(1.0 - f, f, off);
            float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
            float dl = qLuma - baseLuma;
            float w = sp.x * sp.y * exp(-(dl * dl) * 32.0);
            float s = texelFetch(gather, clamp(ivec2(q), ivec2(0), gatherMax), 0).a;
            sum += s * w;
            wSum += w;
        }
    }
    else
    {
        const vec2 taps[5] = vec2[5](
            vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
        const float weights[5] = float[5](0.48, 0.13, 0.13, 0.13, 0.13);
        for (int i = 0; i < 5; ++i)
        {
            vec2 q = p + taps[i];
            if (surface(q).a <= 0.98)
                continue;
            float w = weights[i];
            if (i > 0)
            {
                float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
                float dl = qLuma - baseLuma;
                w *= exp(-(dl * dl) * 36.0);
            }
            float s = texelFetch(gather, clamp(ivec2(q), ivec2(0), gatherMax), 0).a;
            sum += s * w;
            wSum += w;
        }
    }

    float raw = wSum > 1e-4 ? (sum / wSum)
                            : texelFetch(gather, clamp(ivec2(p), ivec2(0), gatherMax), 0).a;
    return raw * darkGate;
}

void main()
{
    vec2 p = vUv * maskRect.zw;
    result = texelFetch(scene, ivec2(srcRect.xy + gl_FragCoord.xy), 0);
    vec4 material = surface(p);
    if (material.a < 0.1)
        return;

    // Strict 1-texel UI/menu/cutscene guard band (cardinal + diagonal) so text never bleeds light.
    const vec2 guardOffsets[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0,  1.0), vec2( 0.0, -1.0),
        vec2( 1.0,  1.0), vec2(-1.0,  1.0), vec2( 1.0, -1.0), vec2(-1.0, -1.0));
    for (int i = 0; i < 8; ++i)
    {
        if (surfaceClamped(p + guardOffsets[i]).a < 0.1)
            return;
    }

    vec3 baseSrgb = result.rgb;
    vec3 baseLin = srgbToLinear(baseSrgb);
    int flags = int(params.w);
    bool actor = material.a < 0.9;
    bool ground = material.a > 0.98;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    ivec2 gatherSize = textureSize(gather, 0);
    ivec2 gatherMax = max(gatherSize - ivec2(1), ivec2(0));
    vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
    vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);

    float maxBase = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b));
    float lumaGate = smoothstep(0.0, 0.06, maxBase);

    float shadow = 0.0;
    if (ground && (params.y > 0.0 || (flags & 2) != 0))
        shadow = filteredShadow(p, baseSrgb, maskToSrc, gatherMax);

    vec3 litLin = baseLin;
    if (params.x > 0.0)
    {
        // Linear-space Radiance Cascades GI + gentle bounce + hue-preserving soft-knee ceiling.
        vec3 incomingLin = lightAt(p, radMax, invRadSize) +
                           bounce(p, actor, maskToSrc, radMax, invRadSize);
        float qualityGain = params.x == 2.0 ? 1.18 : 1.0;
        vec3 rawLight = incomingLin * (0.28 + 0.55 * baseLin) * max(params.z, 0.0) * qualityGain;
        float peak = max(rawLight.r, max(rawLight.g, rawLight.b));
        float ceiling = (flags & 16) != 0 ? 0.16 : 0.25;
        float softPeak = (peak * ceiling) / (peak + ceiling);
        vec3 exposure = rawLight * (softPeak / max(peak, 1e-5));
        litLin += (1.0 - litLin) * exposure * lumaGate;
    }

    if ((flags & 4) != 0 && actor)
        litLin += (1.0 - litLin) * rim(p, radMax, invRadSize) * smoothstep(0.04, 0.22, maxBase);

    if ((flags & 8) != 0)
    {
        vec2 gatherUv = clamp(p, vec2(0.5), vec2(gatherSize) - 0.5) / vec2(gatherSize);
        vec3 shaftLin = textureLod(gather, gatherUv, 0.0).rgb;
        litLin += (1.0 - litLin) * shaftLin * lumaGate;
    }

    if ((flags & 16) != 0)
    {
        // Hue-preserving linear battle limiter for overlapping spells, rims and shafts.
        vec3 added = max(litLin - baseLin, vec3(0.0));
        float peak = max(added.r, max(added.g, added.b));
        float highlight = max(baseLin.r, max(baseLin.g, baseLin.b));
        float gain = 1.0 - smoothstep(0.45, 0.95, highlight);
        litLin = baseLin + added * (gain / (1.0 + 3.5 * peak));
    }

    // Apply restrained shadow/AO in linear light space and convert back to sRGB.
    vec3 outLin = litLin * (1.0 - vec3(1.0, 0.96, 0.86) * shadow);
    if (shadow <= 0.0 && all(equal(litLin, baseLin)))
        return;
    vec3 outSrgb = linearToSrgb(outLin);
    result.rgb = mix(baseSrgb, outSrgb, vec3(notEqual(outLin, baseLin)));
}
