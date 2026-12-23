#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D radiance;
layout(set = 2, binding = 3) uniform sampler2D gather;
layout(set = 2, binding = 4) uniform sampler2D texMaterial;
layout(set = 2, binding = 5) uniform sampler2D texDepth;
layout(set = 3, binding = 0) uniform LightUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(set = 3, binding = 1) uniform LightCompositeModUbo
{
    vec4 matGround;
    vec4 matActor;
    vec4 matRaised;
    vec4 gainRimAo;
    vec4 sunDirPad;       // xy=sun_dir, z=has_mat_buf, w=reactive_world_light
    vec4 hdrShadowParams; // x=hdr_headroom, y=shadow_strength, z=shadow_softness, w=emissive_hdr_gain
    vec4 depthWetParams;  // x=wetness, y=has_depth, z=transition_polish, w=scene_fade
    vec4 eyeCandyParams;  // x=contact_shadows, y=pbr_micro_relief, z=dynamic_caustics, w=spell_impact_fx
    vec4 eyeCandyTime;    // x=anim_time, y=is_water, z=is_battle, w=flash_reduction
    vec4 yoshikawaParams; // x=sprite_lighting, y=spell_geometry_polish, z=gi_bounce, w=character_micro_fx
};
layout(location = 0) out vec4 result;

#include "color_space.glsl"
#include "light_surface.glsl"

float sampleViewDepth(vec2 p)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(maskRect.xy + p), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

vec3 reconstructDepthNormal(vec2 p, float dC)
{
    float dR = sampleViewDepth(p + vec2(1.0, 0.0));
    float dL = sampleViewDepth(p + vec2(-1.0, 0.0));
    float dD = sampleViewDepth(p + vec2(0.0, 1.0));
    float dU = sampleViewDepth(p + vec2(0.0, -1.0));
    float dx = 0.0;
    if (dR > 0.0 && dL > 0.0)
        dx = (dR - dL) * 0.5;
    else if (dR > 0.0)
        dx = dR - dC;
    else if (dL > 0.0)
        dx = dC - dL;
    float dy = 0.0;
    if (dD > 0.0 && dU > 0.0)
        dy = (dD - dU) * 0.5;
    else if (dD > 0.0)
        dy = dD - dC;
    else if (dU > 0.0)
        dy = dC - dU;
    float maxJump = max(dC * 0.25, 1e-3);
    dx = clamp(dx, -maxJump, maxJump);
    dy = clamp(dy, -maxJump, maxJump);
    return safeNormalize(vec3(-dx * 64.0, -dy * 64.0, 1.0), vec3(0.0, 0.0, 1.0));
}

vec3 lightAtSingle(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 c0 = clamp(p / params.x, vec2(0.5), radMax) * invRadSize;
    return textureLod(radiance, c0, 0.0).rgb;
}

vec3 lightAt(vec2 p, vec2 radMax, vec2 invRadSize)
{
    vec2 center = p / params.x;
    vec2 c0 = clamp(center, vec2(0.5), radMax) * invRadSize;
    if (params.x < 2.0)
        return textureLod(radiance, c0, 0.0).rgb;
    // Smooth 5-tap tent reconstruction eliminates C0 probe diamond artifacts at 2x/4x spacing.
    vec2 c1 = clamp(center + vec2(0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c2 = clamp(center + vec2(-0.5, 0.0), vec2(0.5), radMax) * invRadSize;
    vec2 c3 = clamp(center + vec2(0.0, 0.5), vec2(0.5), radMax) * invRadSize;
    vec2 c4 = clamp(center + vec2(0.0, -0.5), vec2(0.5), radMax) * invRadSize;
    return textureLod(radiance, c0, 0.0).rgb * 0.44 +
           (textureLod(radiance, c1, 0.0).rgb + textureLod(radiance, c2, 0.0).rgb +
            textureLod(radiance, c3, 0.0).rgb + textureLod(radiance, c4, 0.0).rgb) * 0.14;
}

// Gentle linear-space GI bounce avoiding over-bright actor halos.
// Uses single bilinear radiance taps and quadratic sRGB approximation since the 4-neighbor
// sum is already low-frequency and scaled by 0.04.
vec3 bounce(vec2 p, bool actor, vec2 maskToSrc, vec2 radMax, vec2 invRadSize)
{
    vec3 reflected = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 q = p + vec2(i < 2 ? -2.0 : 2.0, (i & 1) == 0 ? -2.0 : 2.0);
        float neighbor = surface(q).a;
        if (neighbor < 0.1 || surface((p + q) * 0.5).a < 0.1)
            continue;
        vec3 albedo = colorAt(q, maskToSrc);
        vec3 albedoLin = albedo * albedo;
        vec3 incidentLin = lightAtSingle(q, radMax, invRadSize);
        // Subtle albedo-tinted GI bounce keeps warm wood and cool crystal fills natural.
        vec3 tint = mix(vec3(1.0), albedoLin * 1.35, 0.55);
        reflected += incidentLin * albedoLin * tint;
        if (actor && neighbor > 0.9)
            reflected += incidentLin * mix(vec3(1.0), albedoLin, 0.35) * 0.12;
    }
    return reflected * 0.04;
}

// Opt-in rim light weighted strictly by high-res scene silhouette edges (never chunky 1x mask
// bands) and capped to <= 0.035 linear so sprites never develop bright halos.
vec3 rim(vec2 p, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax, vec3 baseSrgb, vec2 radMax,
         vec2 invRadSize)
{
    const vec2 taps[3] = vec2[3](vec2(-1.0, 0.0), vec2(0.0, -1.0), vec2(1.0, 0.0));
    const ivec2 itaps[3] = ivec2[3](ivec2(-1, 0), ivec2(0, -1), ivec2(1, 0));
    bool nearBoundary = surface(p + vec2(0.0, 1.0)).a > 0.9;
    for (int i = 0; i < 3; ++i)
        nearBoundary = nearBoundary || surface(p + taps[i]).a > 0.9;
    if (!nearBoundary)
        return vec3(0.0);

    vec3 edge = vec3(0.0);
    for (int i = 0; i < 3; ++i)
    {
        if (surface(p + taps[i]).a <= 0.9)
            continue;
        ivec2 nPx = clamp(fragPx + itaps[i], srcMin, srcMax);
        vec3 nCol = texelFetch(scene, nPx, 0).rgb;
        float contrast = max3(abs(baseSrgb - nCol));
        float sil = smoothstep(0.10, 0.28, contrast);
        if (sil <= 0.0)
            continue;
        vec3 sky = vec3(0.020, 0.026, 0.035) * (i == 1 ? 1.0 : 0.55);
        vec3 local = params.x > 0.0 ? lightAt(p + taps[i] * 5.0, radMax, invRadSize) * params.z
                                    : vec3(0.0);
        edge = max(edge, (sky + local * 0.18) * sil);
    }
    return min(edge, vec3(0.035));
}

float fetchShadowSample(ivec2 coord, ivec2 gatherMax)
{
    float s = texelFetch(gather, clamp(coord, ivec2(0), gatherMax), 0).a;
    return s > 0.9 ? 0.0 : s;
}

// Edge-preserving cross-bilateral filter/upsample of the 1x AO + soft shadow buffer.
// Uses a 2x2 bilinear-footprint bilateral upsample at >1x internal resolution with a fast
// zero-shadow early-out across the 1x gather buffer to avoid strided high-res scene fetches.
float filteredShadow(vec2 p, vec3 baseSrgb, vec2 maskToSrc, ivec2 gatherMax, float centerShadow)
{
    float baseLuma = luma709(baseSrgb);
    // Protect pure-black retail oval shadows without double-gating light_ao's luma roll-off.
    float darkGate = smoothstep(0.02, 0.08, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float soft = clamp(hdrShadowParams.z > 0.0 ? hdrShadowParams.z : 1.0, 0.25, 3.0);
    float invSoft2 = 1.0 / max(soft * soft, 0.0625);
    bool upsample = srcRect.z > maskRect.z * 1.25;
    if (upsample)
    {
        vec2 base = floor(p - 0.5) + 0.5;
        ivec2 b0 = ivec2(base);
        float s00 = fetchShadowSample(b0, gatherMax);
        float s10 = fetchShadowSample(b0 + ivec2(1, 0), gatherMax);
        float s01 = fetchShadowSample(b0 + ivec2(0, 1), gatherMax);
        float s11 = fetchShadowSample(b0 + ivec2(1, 1), gatherMax);
        if (max(max(s00, s10), max(s01, s11)) <= 0.001)
            return 0.0;

        float samples[4] = float[4](s00, s10, s01, s11);
        const vec2 offsets[4] = vec2[4](
            vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
        float kSpatialLog2 = -(1.0 / 1.45) * invSoft2 * kLog2E;
        const float kLumaLog2 = -28.0 * kLog2E;
        float sum = 0.0;
        float wSum = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            vec2 q = base + offsets[i];
            if (surface(q).a <= 0.98)
                continue;
            vec2 spDelta = q - p;
            float qLuma = luma709(colorAt(q, maskToSrc));
            float dl = qLuma - baseLuma;
            float w = exp2(dot(spDelta, spDelta) * kSpatialLog2 + (dl * dl) * kLumaLog2);
            sum += samples[i] * w;
            wSum += w;
        }
        float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
        return raw * darkGate;
    }

    vec2 center = floor(p) + 0.5;
    float kSpatialLog2 = -0.5 * invSoft2 * kLog2E;
    const float kLumaLog2 = -28.0 * kLog2E;
    float sum = 0.0;
    float wSum = 0.0;

    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            vec2 off = vec2(float(dx), float(dy));
            vec2 q = center + off;
            if (surface(q).a <= 0.98)
                continue;
            float exponent = dot(off, off) * kSpatialLog2;
            if (dx != 0 || dy != 0)
            {
                float qLuma = luma709(colorAt(q, maskToSrc));
                float dl = qLuma - baseLuma;
                exponent += (dl * dl) * kLumaLog2;
            }
            float w = exp2(exponent);
            float s = fetchShadowSample(ivec2(q), gatherMax);
            sum += s * w;
            wSum += w;
        }
    }

    float raw = wSum > 1e-4 ? (sum / wSum) : centerShadow;
    return raw * darkGate;
}

void main()
{
    vec2 p = vUv * maskRect.zw;
    ivec2 srcMin = ivec2(srcRect.xy);
    ivec2 srcMax = max(ivec2(srcRect.xy + srcRect.zw) - ivec2(1), srcMin);
    ivec2 fragPx = clamp(ivec2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    result = textureLod(scene, sceneUv, 0.0);
    vec4 material = surface(p);
    if (material.a < 0.1)
        return;

    // light_ao precomputes the 1-texel UI/overlay guard band at 1x resolution into gather.a > 0.9.
    ivec2 gatherSize = textureSize(gather, 0);
    ivec2 gatherMax = max(gatherSize - ivec2(1), ivec2(0));
    float centerGatherA = texelFetch(gather, clamp(ivec2(p), ivec2(0), gatherMax), 0).a;
    if (centerGatherA > 0.9)
        return;

    vec3 baseSrgb = result.rgb;
    int flags = int(params.w);
    bool actor = material.a < 0.9;
    bool ground = material.a > 0.98;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));

    float shadow = 0.0;
    if (ground && (params.y > 0.0 || (flags & 2) != 0))
        shadow = filteredShadow(p, baseSrgb, maskToSrc, gatherMax, centerGatherA);

    bool doGi = params.x > 0.0;
    bool doRim = (flags & 4) != 0 && actor;
    bool doShafts = (flags & 8) != 0;
    bool doContact = eyeCandyParams.x > 0.001 && ground;
    bool doRelief = eyeCandyParams.y > 0.001;
    bool doCaustics = eyeCandyParams.z > 0.001 && ground;
    bool doSpellShimmer = eyeCandyParams.w > 0.001 && eyeCandyTime.w < 0.5;
    bool doSpriteLight = yoshikawaParams.x > 0.001;
    bool doSpellPolish = yoshikawaParams.y > 0.001 && eyeCandyTime.w < 0.5;
    bool doGiBounce = yoshikawaParams.z > 0.001;
    bool doCharMicro = yoshikawaParams.w > 0.001 && actor && eyeCandyTime.w < 0.5;
    bool doReactiveFill = sunDirPad.w > 0.001 && actor && eyeCandyTime.w < 0.5;
    bool doFadeDamp = depthWetParams.z > 0.001 && depthWetParams.w < 0.999;
    if (shadow <= 0.0 && !doGi && !doRim && !doShafts && !doContact && !doRelief && !doCaustics &&
        !doSpellShimmer && !doSpriteLight && !doSpellPolish && !doGiBounce && !doCharMicro &&
        !doReactiveFill && !doFadeDamp)
        return;

    float hdrHeadroom = max(hdrShadowParams.x, 1.0);
    bool hdrActive = hdrHeadroom > 1.01;
    vec3 baseLin = hdrActive ? pow(max(baseSrgb, vec3(0.0)), vec3(2.2)) : srgbToLinear(baseSrgb);
    vec2 radMax = doGi ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
    vec2 invRadSize = doGi ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);

    float maxBase = max3(baseSrgb);
    // Keep dark sprite outlines and masonry seams readable under coloured light.
    float luma = luma709(baseSrgb);
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, luma);

    vec3 litLin = baseLin;
    if (doGi)
    {
        // Linear-space Radiance Cascades GI + gentle bounce + hue-preserving soft-knee ceiling.
        // Restrained gain so 100% intensity never floods the screen in field or battle.
        vec3 incomingLin = lightAt(p, radMax, invRadSize) +
                           bounce(p, actor, maskToSrc, radMax, invRadSize);
        float qualityGain = params.x == 2.0 ? 1.04 : 1.0;
        // Sprites and raised models retain more of their painted surface colour.
        vec3 reflectance = ground ? 0.34 + 0.52 * baseLin : 0.22 + 0.64 * baseLin;
        vec3 rawLight = incomingLin * reflectance * max(params.z, 0.0) * qualityGain;
        vec4 matProfile = ground ? matGround : (actor ? matActor : matRaised);
        float normalStrength = matProfile.z;
        float specStrength = matProfile.w;
        float roughness = clamp(matProfile.x, 0.05, 1.0);
        float metallic = clamp(matProfile.y, 0.0, 1.0);
        vec3 surfNormal = vec3(0.0, 0.0, 1.0);
        bool hasNormal = false;
        if (sunDirPad.z > 0.5)
        {
            vec2 matUv = clamp(p, vec2(0.5), vec2(textureSize(texMaterial, 0)) - 0.5) /
                         max(vec2(textureSize(texMaterial, 0)), vec2(1.0));
            vec4 matTex = textureLod(texMaterial, matUv, 0.0);
            if (matTex.a >= 0.5)
            {
                vec2 nxy = matTex.xy * 2.0 - 1.0;
                float nz = sqrt(max(1.0 - dot(nxy, nxy), 0.05));
                surfNormal = normalize(vec3(nxy, nz));
                roughness = clamp(matTex.z, 0.05, 1.0);
                metallic = clamp((matTex.a - 0.5) * 2.0, 0.0, 1.0);
                normalStrength = max(normalStrength, 0.85);
                hasNormal = true;
            }
        }
        if (!hasNormal && normalStrength > 0.001)
        {
            // 3x3 Scharr edge-preserving normal synthesis (automatically superseded when
            // a mod supplies companion normal/roughness/metallic maps in texMaterial).
            float tl = luma709(texelFetch(scene, clamp(fragPx + ivec2(-1, -1), srcMin, srcMax), 0).rgb);
            float tc = luma709(texelFetch(scene, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb);
            float tr = luma709(texelFetch(scene, clamp(fragPx + ivec2(1, -1), srcMin, srcMax), 0).rgb);
            float ml = luma709(texelFetch(scene, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb);
            float mr = luma709(texelFetch(scene, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb);
            float bl = luma709(texelFetch(scene, clamp(fragPx + ivec2(-1, 1), srcMin, srcMax), 0).rgb);
            float bc = luma709(texelFetch(scene, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb);
            float br = luma709(texelFetch(scene, clamp(fragPx + ivec2(1, 1), srcMin, srcMax), 0).rgb);
            float gx = (3.0 * tl + 10.0 * ml + 3.0 * bl) - (3.0 * tr + 10.0 * mr + 3.0 * br);
            float gy = (3.0 * tl + 10.0 * tc + 3.0 * tr) - (3.0 * bl + 10.0 * bc + 3.0 * br);
            float edgeMag = length(vec2(gx, gy));
            float edgeAtten = 1.0 / (1.0 + edgeMag * 0.45);
            vec2 grad = vec2(gx, gy) * (0.28 * edgeAtten);
            surfNormal = normalize(vec3(grad, 1.0));
            if (depthWetParams.y > 0.5)
            {
                float dC = sampleViewDepth(p);
                if (dC > 0.0)
                    surfNormal = safeNormalize(mix(surfNormal, reconstructDepthNormal(p, dC), 0.65),
                                               vec3(0.0, 0.0, 1.0));
            }
            hasNormal = true;
        }
        float wetness = clamp(depthWetParams.x, 0.0, 1.0);
        if (wetness > 0.01 && ground)
        {
            roughness = mix(roughness, 0.22, wetness);
            specStrength = max(specStrength, 0.34 * wetness);
            float fresnel = fresnelSchlick(max(surfNormal.z, 0.0), 0.04);
            rawLight += vec3(0.18, 0.24, 0.34) * fresnel * wetness * (0.07 + 0.22 * max3(incomingLin));
        }
        if (hasNormal && (normalStrength > 0.001 || specStrength > 0.001))
        {
            float gx = max3(lightAtSingle(p + vec2(3.0, 0.0), radMax, invRadSize)) -
                       max3(lightAtSingle(p - vec2(3.0, 0.0), radMax, invRadSize));
            float gy = max3(lightAtSingle(p + vec2(0.0, 3.0), radMax, invRadSize)) -
                       max3(lightAtSingle(p - vec2(0.0, 3.0), radMax, invRadSize));
            vec3 L = normalize(vec3(vec2(gx, gy) * 18.0 + sunDirPad.xy, 0.72));
            float ndl = max(dot(surfNormal, L), 0.0);
            float diffMod = mix(1.0, clamp(0.55 + 0.65 * ndl, 0.35, 1.35), clamp(normalStrength, 0.0, 2.0) * 0.65);
            rawLight *= diffMod;
            if (specStrength > 0.001)
            {
                vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));
                float shininess = mix(4.0, 64.0, (1.0 - roughness) * (1.0 - roughness));
                float spec = pow(max(dot(surfNormal, H), 0.0), shininess) * specStrength *
                             (1.0 - roughness * 0.75);
                vec3 specTint = mix(vec3(1.0), baseLin, metallic);
                rawLight += incomingLin * specTint * spec * 0.35;
            }
        }
        float peak = max3(rawLight);
        float ceiling = ((flags & 16) != 0 ? 0.09 : 0.15) * (hdrActive ? hdrHeadroom : 1.0);
        float softPeak = (peak * ceiling) / (peak + ceiling);
        vec3 exposure = rawLight * (softPeak / max(peak, 1e-5));
        if (hdrActive)
        {
            litLin = min(litLin + exposure * lumaGate, vec3(hdrHeadroom));
        }
        else
        {
            litLin += (1.0 - litLin) * exposure * lumaGate;
        }
    }

    if (hdrActive && any(greaterThan(material.rgb, vec3(0.02))))
    {
        float emGain = max(hdrShadowParams.w, 0.0);
        float hdrGlowGate = smoothstep(0.25, 0.80, maxBase);
        vec3 emBoost = srgbToLinear(material.rgb) * emGain * (hdrHeadroom - 1.0) * 0.45 * hdrGlowGate;
        litLin = min(litLin + emBoost, vec3(hdrHeadroom));
    }

    if (doRim)
    {
        litLin += (1.0 - litLin) * rim(p, fragPx, srcMin, srcMax, baseSrgb, radMax, invRadSize) *
                  smoothstep(0.04, 0.22, maxBase) * max(gainRimAo.x, 0.0);
    }

    if (doShafts)
    {
        vec2 gatherUv = clamp(p, vec2(0.5), vec2(gatherSize) - 0.5) / vec2(gatherSize);
        vec3 shaftLin = textureLod(gather, gatherUv, 0.0).rgb;
        litLin += (1.0 - litLin) * shaftLin * lumaGate;
    }

    // Opt-in Sprite Ground Contact Shadows (elliptical occlusion under actor feet).
    if (doContact)
    {
        float footOcc = 0.0;
        const vec2 cTaps[5] = vec2[5](vec2(0.0, -1.5), vec2(-1.5, -2.5), vec2(1.5, -2.5),
                                      vec2(0.0, -3.5), vec2(0.0, -5.0));
        const float cWeights[5] = float[5](0.40, 0.22, 0.22, 0.16, 0.10);
        for (int i = 0; i < 5; ++i)
        {
            float m = surface(p + cTaps[i]).a;
            if (m >= 0.1 && m < 0.9)
                footOcc += cWeights[i];
        }
        float depthWeight = 1.0;
        if (depthWetParams.y > 0.5)
        {
            float dG = sampleViewDepth(p);
            float dA = sampleViewDepth(p + vec2(0.0, -2.0));
            if (dG > 0.0 && dA > 0.0)
                depthWeight = 1.0 - smoothstep(0.02, 0.14, abs(dG - dA));
        }
        float darkGate = smoothstep(0.03, 0.14, luma);
        shadow = max(shadow, clamp(footOcc * 0.32 * eyeCandyParams.x * depthWeight * darkGate, 0.0,
                                   0.32));
    }

    // Opt-in Procedural Surface Micro-Relief from high-res luminance gradients.
    if (doRelief)
    {
        float lC = luma709(baseSrgb);
        float lR = luma709(texelFetch(scene, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb);
        float lL = luma709(texelFetch(scene, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb);
        float lD = luma709(texelFetch(scene, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb);
        float lU = luma709(texelFetch(scene, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb);
        vec2 gMicro = vec2(lR - lL, lD - lU);
        float edgeAtten = 1.0 / (1.0 + length(gMicro) * 3.0);
        vec3 nMicro = normalize(vec3(-gMicro * (3.2 * eyeCandyParams.y * edgeAtten), 1.0));
        vec3 lDir = normalize(vec3(sunDirPad.xy, 0.85));
        float relief = clamp(dot(nMicro, lDir) - lDir.z, -0.22, 0.22);
        litLin = max(litLin * (1.0 + relief * (actor ? 0.38 : 0.72) * lumaGate), vec3(0.0));
    }

    // Opt-in Dynamic Water Caustics & Crystal/Metallic Specular Glint.
    if (doCaustics)
    {
        float t = eyeCandyTime.x;
        vec2 wp = p * 0.085;
        float w1 = sin(wp.x * 2.1 + t * 0.85 + cos(wp.y * 1.7 - t * 0.65));
        float w2 = cos(wp.y * 2.5 - t * 0.75 + sin(wp.x * 1.9 + t * 0.55));
        float caustic = pow(clamp(0.5 + 0.5 * (w1 * w2), 0.0, 1.0), 4.0);
        float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
        bool waterLike = eyeCandyTime.y > 0.5 || (baseSrgb.b > baseSrgb.r + 0.08 && chroma > 0.12);
        float nUp = depthWetParams.y > 0.5 ? max(reconstructDepthNormal(p, sampleViewDepth(p)).z, 0.0)
                                           : 1.0;
        if (waterLike)
        {
            vec3 cTint = vec3(0.52, 0.84, 1.0) * caustic * 0.14 * eyeCandyParams.z * nUp * lumaGate;
            litLin += (1.0 - min(litLin, vec3(0.95))) * cTint;
        }
        else if (maxBase > 0.62 && chroma > 0.16)
        {
            float glint = pow(clamp(0.5 + 0.5 * sin(t * 1.4 + wp.x * 3.1 - wp.y * 2.7), 0.0, 1.0), 8.0);
            litLin += baseLin * (glint * 0.12 * eyeCandyParams.z);
        }
    }

    // Opt-in Spell & Crit Energy Shimmer (strictly zeroed when Flash Reduction is active).
    if (doSpellShimmer)
    {
        vec3 sRad = doGi ? lightAtSingle(p, radMax, invRadSize) : vec3(0.0);
        float radPeak = max3(sRad);
        float gain = eyeCandyTime.z > 0.5 ? 0.18 : 0.11;
        float glow = smoothstep(0.10, 0.58, radPeak) * gain * eyeCandyParams.w;
        litLin += (1.0 - min(litLin, vec3(0.95))) * sRad * glow * lumaGate;
    }

    // Experimental Yoshikawa Cel-Inked Sprite Lighting & Directional Drop-Shadow.
    if (doSpriteLight)
    {
        float sprLvl = yoshikawaParams.x;
        if (actor)
        {
            // Strict dark-ink linework gate (luma < 0.18 ink lines and eyes remain untouched).
            float inkGate = smoothstep(0.10, 0.24, luma);
            if (inkGate > 0.001)
            {
                float sL = surface(p + vec2(-2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
                float sR = surface(p + vec2(2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
                float sU = surface(p + vec2(0.0, -2.5)).a < 0.9 ? 1.0 : 0.0;
                float sD = surface(p + vec2(0.0, 2.5)).a < 0.9 ? 1.0 : 0.0;
                vec3 macroN = safeNormalize(vec3((sL - sR) * 0.72, (sU - sD) * 0.58, 1.0),
                                            vec3(0.0, 0.0, 1.0));
                vec3 lDir = normalize(vec3(sunDirPad.xy, 0.78));
                float wrap = 0.5 * dot(macroN, lDir) + 0.5;
                // Cel soft-knee warm key + cool sky fill above + warm ground bounce below.
                float celKey = mix(0.86, 1.14, smoothstep(0.28, 0.76, wrap));
                vec3 skyFill = vec3(0.88, 0.94, 1.06) * max(-macroN.y, 0.0) * 0.08;
                vec3 groundBounce = vec3(1.06, 0.94, 0.80) * max(macroN.y, 0.0) * 0.09;
                vec3 celGain = mix(vec3(1.0), vec3(celKey) + skyFill + groundBounce,
                                   clamp(0.45 * sprLvl * inkGate, 0.0, 0.85));
                vec3 celLit = litLin * celGain;
                // Hue-preserving soft-knee ceiling protects cel highlights from clipping.
                float cp = max3(celLit);
                if (cp > 0.92 && !hdrActive)
                    celLit *= (0.92 + (cp - 0.92) / (1.0 + (cp - 0.92) * 3.0)) / cp;
                litLin = celLit;
            }
        }
        else if (ground)
        {
            vec2 stepDir = -normalize(vec2(sunDirPad.x, sunDirPad.y) + vec2(1e-4, 0.0));
            float castOcc = 0.0;
            for (int k = 1; k <= 4; ++k)
            {
                float m = surface(p + stepDir * (float(k) * 2.2)).a;
                if (m >= 0.1 && m < 0.9)
                    castOcc += (1.0 - float(k - 1) * 0.22) * 0.30;
            }
            float gGate = smoothstep(0.03, 0.14, luma);
            shadow = max(shadow, clamp(castOcc * 0.24 * sprLvl * gGate, 0.0, 0.25));
        }
    }

    // Experimental Spell Ribbon, Beam & Polygon Shimmer/Smoothing.
    if (doSpellPolish)
    {
        float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
        float lumSpell = smoothstep(0.32, 0.82, maxBase) * smoothstep(0.14, 0.42, chroma);
        if (lumSpell > 0.01 && (eyeCandyTime.z > 0.5 || any(greaterThan(material.rgb, vec3(0.05)))))
        {
            vec3 avg = (texelFetch(scene, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb) *
                       0.25;
            vec3 avgLin = hdrActive ? pow(max(avg, vec3(0.0)), vec3(2.2)) : srgbToLinear(avg);
            float shimmer =
                1.0 + 0.04 * sin(eyeCandyTime.x * 2.4 + (p.x + p.y) * 0.22) * yoshikawaParams.y;
            float blend = clamp(0.24 * yoshikawaParams.y * lumSpell, 0.0, 0.32);
            litLin = mix(litLin, max(avgLin, litLin * 0.92) * shimmer, blend);
        }
    }

    // Experimental Multi-Bounce Albedo GI & Contact-Hardening Penumbra Shadows.
    if (doGiBounce && doGi)
    {
        vec3 outerBounce = vec3(0.0);
        for (int i = 0; i < 4; ++i)
        {
            vec2 q = p + vec2(i < 2 ? -5.0 : 5.0, (i & 1) == 0 ? -5.0 : 5.0);
            if (surface(q).a < 0.1)
                continue;
            vec3 alb = colorAt(q, maskToSrc);
            outerBounce += lightAtSingle(q, radMax, invRadSize) * (alb * alb);
        }
        litLin += (1.0 - min(litLin, vec3(0.95))) * outerBounce *
                  (0.032 * yoshikawaParams.z * lumaGate);
        if (ground && shadow > 0.001)
        {
            // Contact-hardening: crisp tight dark near contact, softly feathered outward.
            float nearOcc = (surface(p + vec2(0.0, -1.5)).a < 0.9 ||
                             surface(p + vec2(-1.5, 0.0)).a < 0.9 ||
                             surface(p + vec2(1.5, 0.0)).a < 0.9)
                                ? 1.0
                                : 0.0;
            float penumbraScale = mix(0.86, 1.12, nearOcc);
            shadow = clamp(shadow * mix(1.0, penumbraScale, min(yoshikawaParams.z * 0.55, 1.0)),
                           0.0, 0.40);
        }
    }

    // Opt-in Yoshikawa Character/Enemy Micro FX (jewel glint + breathing rim sheen).
    if (doCharMicro)
    {
        // Strictly preserve dark ink linework (luma < 0.18 remains untouched).
        float inkGate = smoothstep(0.10, 0.24, luma);
        if (inkGate > 0.001)
        {
            float microLvl = yoshikawaParams.w;
            float t = eyeCandyTime.x;
            float breathe = 0.65 + 0.35 * sin(t * 1.45 + p.y * 0.05);
            bool edge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                        surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                        surface(p + vec2(0.0, -1.5)).a > 0.9;
            float chroma = maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
            vec3 microAdd = vec3(0.0);
            if (edge)
            {
                vec3 rimTint = mix(vec3(0.95, 0.90, 0.80), baseLin + vec3(0.25), 0.35);
                microAdd += rimTint * (0.025 * breathe * microLvl);
            }
            if (maxBase > 0.42 && chroma > 0.12)
            {
                float wave = 0.5 + 0.5 * sin(t * 2.1 + p.x * 0.18 - p.y * 0.14);
                float glint = pow(clamp(wave, 0.0, 1.0), 6.0);
                float bossPresence =
                    (eyeCandyTime.z > 0.5 || any(greaterThan(material.rgb, vec3(0.04)))) ? 1.15
                                                                                         : 0.85;
                microAdd += baseLin * (glint * 0.05 * microLvl * bossPresence);
            }
            litLin += (1.0 - min(litLin, vec3(0.95))) * microAdd * inkGate;
        }
    }

    // Opt-in Reactive World Light: gentle breathing player-proximity warm sprite fill (<= 0.06
    // linear), strictly preserving dark Yoshikawa ink linework (luma >= 0.18 gate).
    if (doReactiveFill)
    {
        float inkGate = smoothstep(0.10, 0.24, luma);
        if (inkGate > 0.001)
        {
            float t = eyeCandyTime.x;
            float breathe = 0.72 + 0.16 * sin(t * 0.43 + p.y * 0.03) +
                            0.08 * sin(t * 0.97 + p.x * 0.04) + 0.04 * sin(t * 1.61);
            vec2 normP = vUv - vec2(0.5, 0.54);
            float prox = exp(-dot(normP, normP) * 9.5);
            vec3 warmFill = vec3(1.0, 0.88, 0.70) * min(0.045 * sunDirPad.w * breathe * prox, 0.06);
            litLin += (1.0 - min(litLin, vec3(0.95))) * warmFill * inkGate;
        }
    }

    if (doFadeDamp)
    {
        float fadeAmt = clamp(depthWetParams.w, 0.0, 1.0);
        float dampMix = clamp(depthWetParams.z * 0.85, 0.0, 1.0);
        float fadeMul = mix(1.0, fadeAmt, dampMix);
        vec3 shadedBase = min(litLin, baseLin);
        vec3 added = max(litLin - baseLin, vec3(0.0));
        litLin = shadedBase + added * fadeMul;
    }

    // Unified union shadow cap keeps stacked AO, SoftShadows, ContactShadows, SpriteCastShadow,
    // and GiBouncePenumbra subtle so original ground detail always stays crisp.
    float maxShadow = (flags & 16) != 0 ? 0.30 : 0.40;
    shadow = clamp(shadow, 0.0, maxShadow);

    // Unified energy-conserving additive ceiling preserving negative-relief and 2.5D cel-wrap
    // shading (litLin < baseLin) in both battle and field scenes.
    {
        vec3 shadedBase = min(litLin, baseLin);
        vec3 added = max(litLin - baseLin, vec3(0.0));
        float peak = max3(added);
        if (peak > 1e-5)
        {
            float highlight = max3(baseLin) / hdrHeadroom;
            float gain = 1.0 - smoothstep(0.45, 0.95, highlight);
            float baseCap = ((flags & 16) != 0 ? 0.11 : 0.18) * (hdrActive ? hdrHeadroom : 1.0);
            float cap = max(baseCap * gain, 0.0);
            float limited = (peak * cap) / max(peak + cap, 1e-5);
            litLin = shadedBase + added * (limited / peak);
        }
        else
        {
            litLin = shadedBase;
        }
    }

    // Apply restrained shadow/AO in linear light space and convert back to sRGB.
    vec3 outLin = clamp(litLin * (1.0 - vec3(1.0, 0.96, 0.86) * shadow), vec3(0.0),
                        vec3(hdrActive ? hdrHeadroom : 1.0));
    if (shadow <= 0.0 && all(equal(litLin, baseLin)))
        return;
    vec3 outSrgb = hdrActive ? pow(max(outLin, vec3(0.0)), vec3(1.0 / 2.2)) : linearToSrgb(outLin);
    result.rgb = mix(baseSrgb, outSrgb, vec3(notEqual(outLin, baseLin)));
}
