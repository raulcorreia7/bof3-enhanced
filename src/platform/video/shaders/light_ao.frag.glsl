#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 2, binding = 3) uniform sampler2D texDepth;
layout(set = 3, binding = 0) uniform LightAoUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
    vec4 extra;
};
layout(set = 3, binding = 1) uniform LightAoModUbo
{
    vec4 modParams;
    vec4 shadowParams; // x = shadow_strength, y = shadow_softness, z = ao_radius_scale, w = reactive_world_light
};
layout(location = 0) out vec4 result;

#include "light_coverage.glsl"
#include "color_space.glsl"
#include "light_surface.glsl"

const float kDefaultSunAzimuth = 0.95;

float sampleViewDepth(vec2 p)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(maskRect.xy + p), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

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

float interleavedGradientNoise(vec2 p)
{
    return fract(52.9829189 * fract(dot(floor(p), vec2(0.06711056, 0.00583715))));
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
    // Rotate world-space shadow vector by camera yaw, then foreshorten Y for isometric pitch.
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
            // PCSS-style penumbra: tight at the feet, spreading smoothly with caster height.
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
    // Smooth soft shadow density so shadows read clearly without double-darkening black ovals.
    float density = longShadow ? 0.42 : 0.30;
    float silhouette = smoothstep(0.0, 2.8, coverage);
    return (density + 0.08 * strength) * max(silhouette, 0.55 * smoothstep(0.0, 3.2, relief));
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
                // Raised wall/model crease occlusion, attenuated across dark cutout/outline edges.
                float qLuma = luma709(colorAt(q, maskToSrc));
                float edgeAtten = smoothstep(0.08, 0.30, qLuma);
                shade += 0.026 * w * edgeAtten;
            }
            else if (d.y <= 0.1)
            {
                // 2D character sprite: only feet/ankles (height <= 5px) ground onto floor below.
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

void main()
{
    vec2 p = gl_FragCoord.xy;
    vec4 material = surface(p);
    // Encode UI/overlay/empty pixels and their 1-texel guard band as alpha = 1.0 (> 0.9) so
    // light_composite can skip 8 mask fetches per full-res pixel. Valid shadows stay <= 0.50.
    if (material.a < 0.1)
    {
        result = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    const vec2 guardOffsets[8] = vec2[8](
        vec2( 1.0,  0.0), vec2(-1.0,  0.0), vec2( 0.0,  1.0), vec2( 0.0, -1.0),
        vec2( 1.0,  1.0), vec2(-1.0,  1.0), vec2( 1.0, -1.0), vec2(-1.0, -1.0));
    for (int i = 0; i < 8; ++i)
    {
        if (surfaceClamped(p + guardOffsets[i]).a < 0.1)
        {
            result = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
    }

    int flags = int(params.w);
    float fade = clamp(extra.w, 0.0, 1.0);
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    float shadow = 0.0;
    bool ground = material.a > 0.98;

    vec3 base = colorAt(p, maskToSrc);
    float centerDepth = sampleViewDepth(p);
    if (ground && fade > 0.0)
    {
        if (params.y > 0.0)
        {
            vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
            vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);
            float baseLuma = luma709(base);
            float darkGate = smoothstep(0.04, 0.20, baseLuma);
            float shadowMul = max(shadowParams.x, 0.0);
            float contactVal = contact(p, flags, radMax, invRadSize);
            if (centerDepth > 0.0)
            {
                float gtao = horizonGtao(p, centerDepth);
                contactVal = max(contactVal, gtao * 1.15);
            }
            shadow = min(contactVal * params.y * shadowMul * darkGate, 0.65);
        }
        if ((flags & 2) != 0)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
            if (centerDepth > 0.0)
            {
                float gtao = horizonGtao(p, centerDepth) * smoothstep(0.05, 0.22, luma709(base)) *
                             max(modParams.x, 0.0);
                shadow = max(shadow, gtao);
            }
        }
        shadow *= fade;
    }

    vec3 shaftLight = (flags & 8) != 0 && fade > 0.0 ? shafts(p, flags, maskToSrc) : vec3(0.0);
    result = vec4(shaftLight, shadow);
}
