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
const float kDefaultSunAzimuth = 0.95;

float interleavedGradientNoise(vec2 p)
{
    return fract(52.9829189 * fract(dot(floor(p), vec2(0.06711056, 0.00583715))));
}

// See the reserved LightMask coverage codes in psx.frag.glsl.
bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= 184 && code <= 206) || code == 241 ||
           code == 253 || code == 254;
}

float actorHeight(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    if (code < 64)
        return float(code - 26);
    if (code >= 184 && code <= 206)
        return float(code - 184 + 38);
    return tag * 128.0 - 32.0;
}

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

float energy(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec3 incoming = lightAt(p, radMax, invRadSize);
    return max(incoming.r, max(incoming.g, incoming.b));
}

vec2 shadowDirection(vec2 p, int flags, vec2 radMax, vec2 invRadSize, out float strength,
                     out float shadowLen)
{
    bool longShadow = (flags & 1) != 0;
    float yaw = extra.y;
    shadowLen = longShadow ? 1.05 : 0.72;
    vec2 worldDir;
    if (extra.x >= 0.0)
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

        for (int i = 1; i <= taps; ++i)
        {
            float fracH = float(i) * invTaps;
            float h = max(0.35, (float(i) - 0.75 + 0.5 * ign) * stepStride);
            // PCSS-style penumbra: tight at the feet, spreading smoothly with caster height.
            float spread = rayAngle * (0.14 + 0.36 * fracH);
            float cs = cos(spread);
            float sn = sin(spread);
            vec2 rdir = vec2(baseDir.x * cs - baseDir.y * sn, baseDir.x * sn + baseDir.y * cs);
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
    float baseLuma = dot(base, vec3(0.2126, 0.7152, 0.0722));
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
                float qLuma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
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
    return min(shade, 0.18) * darkGate;
}

vec3 shafts(vec2 p, int flags, vec2 maskToSrc)
{
    bool battle = (flags & 16) != 0;
    float azimuth = (extra.x >= 0.0 ? extra.x * kTwoPi : kDefaultSunAzimuth) + extra.y;
    vec2 dir = vec2(clamp(cos(azimuth) * 1.15, -1.2, 1.2), -2.0);
    vec3 scatter = vec3(0.0);
    float visibility = 1.0;
    float battleAtten = battle ? 0.25 : 1.0;
    for (int i = 1; i <= 10; ++i)
    {
        vec2 q = p + dir * float(i);
        vec4 tap = surface(q);
        if (tap.a < 0.1)
            break;
        float peak = max(tap.r, max(tap.g, tap.b));
        float emitGate = battle ? smoothstep(0.72, 0.96, peak) : smoothstep(0.62, 0.92, peak);
        if (weightedEmission(tap.a))
            emitGate = 1.0;
        scatter += visibility * srgbToLinear(tap.rgb) * emitGate * battleAtten;
        float luma = dot(colorAt(q, maskToSrc), vec3(0.2126, 0.7152, 0.0722));
        visibility *= smoothstep(0.02, 0.14, luma) * (tap.a < 0.9 ? 0.52 : 0.90);
        if (visibility < 0.04)
            break;
    }
    return min(scatter * 0.022 * params.z, vec3(0.08));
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

    if (ground && fade > 0.0)
    {
        vec3 base = colorAt(p, maskToSrc);
        if (params.y > 0.0)
        {
            vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
            vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);
            float baseLuma = dot(base, vec3(0.2126, 0.7152, 0.0722));
            float darkGate = smoothstep(0.04, 0.20, baseLuma);
            shadow = min(contact(p, flags, radMax, invRadSize) * params.y * darkGate, 0.50);
        }
        if ((flags & 2) != 0)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
        }
        shadow *= fade;
    }

    vec3 shaftLight = (flags & 8) != 0 && fade > 0.0 ? shafts(p, flags, maskToSrc) : vec3(0.0);
    result = vec4(shaftLight, shadow);
}
