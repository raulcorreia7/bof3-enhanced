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
    vec4 sunDirPad;          // xy=sun_dir, z=has_mat_buf, w=reactive_world_light
    vec4 hdrShadowParams;    // x=hdr_headroom, y=shadow_strength, z=shadow_softness, w=emissive_hdr_gain
    vec4 depthWetParams;     // x=wetness, y=has_depth, z=transition_polish, w=scene_fade
    vec4 eyeCandyParams;     // x=contact_shadows, y=pbr_micro_relief, z=dynamic_caustics, w=spell_impact_fx
    vec4 eyeCandyTime;       // x=anim_time, y=is_water, z=is_battle, w=flash_reduction
    vec4 yoshikawaParams;    // x=sprite_lighting, y=spell_geometry_polish, z=gi_bounce, w=character_micro_fx
    vec4 modernParams;       // x=pbr_shading, y=shadow_maps, z=battle_modern_fx, w=status_aura_fx
    vec4 battleFocusPos;     // xy=active_actor(mask), zw=target_actor(mask), <-500 unset
    vec4 battleImpactPos;    // xy=pos(mask), z=radius, w=signed_progress (neg=shockwave)
    vec4 battleImpactColor;  // rgb=linear color, w=intensity
    vec4 directLightPos;     // xy=pos(mask), z=radius, w=spell_cast_dim
    vec4 directLightColor;   // rgb=linear color, w=strength
    vec4 auraAnchor0Pos;     // xy=pos(mask), z=kind, w=strength
    vec4 auraAnchor0Col;     // rgb=linear color, w=beam_strength
    vec4 auraAnchor1Pos;     // xy=pos(mask), z=kind, w=strength
    vec4 auraAnchor1Col;     // rgb=linear color, w=beam_strength
    vec4 expModeParams;      // x=exp_pbr, y=exp_shadow, z=exp_spell_aura, w=retail_elem_hint
    vec4 styleControlParams; // x=yoshikawa_style, y=battle_role_mode, z=split_theta, w=split_proj
};
layout(location = 0) out vec4 result;

#include "color_space.glsl"
#include "light_surface.glsl"
#include "light_coverage.glsl"
#include "depth_normals.glsl"
#include "pbr_brdf.glsl"
#include "yoshikawa_stylize.glsl"
#include "radiance_gi.glsl"
#include "battle_aura_fx.glsl"

bool sampleAuthoredMaterial(vec2 p, out vec3 outN, out float outRough, out float outMetal)
{
    outN = vec3(0.0, 0.0, 1.0);
    outRough = 0.82;
    outMetal = 0.0;
    if (sunDirPad.z <= 0.5)
        return false;
    vec2 matSz = vec2(textureSize(texMaterial, 0));
    vec4 matTex = textureLod(texMaterial, clamp(p, vec2(0.5), matSz - 0.5) / max(matSz, vec2(1.0)),
                             0.0);
    if (matTex.a < 0.5)
        return false;
    vec2 nxy = matTex.xy * 2.0 - 1.0;
    outN = safeNormalize(vec3(nxy, sqrt(max(1.0 - dot(nxy, nxy), 0.05))), vec3(0.0, 0.0, 1.0));
    outRough = clamp(matTex.z, 0.05, 1.0);
    outMetal = clamp((matTex.a - 0.5) * 2.0, 0.0, 1.0);
    return true;
}

vec3 evalRadianceGiPass(vec2 p, vec3 baseLin, vec3 litLin, YoshikawaSurfaceInfo surf,
                        ivec2 fragPx, ivec2 srcMin, ivec2 srcMax, vec2 maskToSrc, vec2 radMax,
                        vec2 invRadSize, float lumaGate, float hdrHeadroom, bool hdrActive,
                        int flags)
{
    vec3 incomingLin = lightAt(p, radMax, invRadSize) +
                       bounce(p, surf.isSprite, maskToSrc, radMax, invRadSize);
    float qualityGain = params.x == 2.0 ? 1.04 : 1.0;
    vec3 reflectance = surf.isGround ? 0.34 + 0.52 * baseLin : 0.22 + 0.64 * baseLin;
    vec3 rawLight = incomingLin * reflectance * max(params.z, 0.0) * qualityGain;
    vec4 matProfile = surf.isGround ? matGround : (surf.isSprite ? matActor : matRaised);
    float normalStrength = matProfile.z;
    float specStrength = matProfile.w;
    float roughness = clamp(matProfile.x, 0.05, 1.0);
    float metallic = clamp(matProfile.y, 0.0, 1.0);
    vec3 surfNormal = vec3(0.0, 0.0, 1.0);
    bool hasNormal = sampleAuthoredMaterial(p, surfNormal, roughness, metallic);
    if (hasNormal)
    {
        normalStrength = max(normalStrength, 0.85);
    }
    else if (normalStrength > 0.001)
    {
        float unusedVar = 0.0;
        surfNormal = synthesizeScharrNormal(scene, fragPx, srcMin, srcMax, 0.45, unusedVar);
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
    if (wetness > 0.01 && surf.isGround)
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
        float diffMod = mix(1.0, clamp(0.55 + 0.65 * max(dot(surfNormal, L), 0.0), 0.35, 1.35),
                            clamp(normalStrength, 0.0, 2.0) * 0.65);
        rawLight *= diffMod;
        if (specStrength > 0.001)
        {
            vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));
            float shininess = mix(4.0, 64.0, (1.0 - roughness) * (1.0 - roughness));
            float spec = pow(max(dot(surfNormal, H), 0.0), shininess) * specStrength *
                         (1.0 - roughness * 0.75);
            rawLight += incomingLin * mix(vec3(1.0), baseLin, metallic) * spec * 0.35;
        }
    }
    float peak = max3(rawLight);
    float ceiling = ((flags & 16) != 0 ? 0.09 : 0.15) * (hdrActive ? hdrHeadroom : 1.0);
    vec3 exposure = rawLight * ((peak * ceiling) / max((peak + ceiling) * peak, 1e-5));
    return hdrActive ? min(litLin + exposure * lumaGate, vec3(hdrHeadroom))
                     : litLin + (1.0 - litLin) * exposure * lumaGate;
}

vec3 evalPbrShadingPass(vec2 p, vec3 baseSrgb, vec3 baseLin, vec3 litLin,
                        YoshikawaSurfaceInfo surf, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax,
                        vec2 radMax, vec2 invRadSize, float lumaGate, bool doGi, bool isWater,
                        int expPbr, float styleLvl)
{
    vec4 pbrProfile = surf.isGround ? matGround : (surf.isSprite ? matActor : matRaised);
    float pbrRough = clamp(pbrProfile.x, 0.05, 1.0);
    float pbrMetal = clamp(pbrProfile.y, 0.0, 1.0);
    float pbrNormStr = max(pbrProfile.z, 0.72);
    vec3 pbrN = vec3(0.0, 0.0, 1.0);
    float normVar = 0.0;
    if (!sampleAuthoredMaterial(p, pbrN, pbrRough, pbrMetal))
    {
        pbrN = synthesizeScharrNormal(scene, fragPx, srcMin, srcMax, 0.48, normVar);
        if (expPbr == 2 || expPbr == 3)
            pbrN = safeNormalize(
                mix(pbrN, synthesizeWideMacroNormal(scene, fragPx, srcMin, srcMax), 0.35),
                vec3(0.0, 0.0, 1.0));
        if (depthWetParams.y > 0.5)
        {
            float dC = sampleViewDepth(p);
            if (dC > 0.0)
                pbrN = safeNormalize(mix(pbrN, reconstructDepthNormal(p, dC), 0.68),
                                     vec3(0.0, 0.0, 1.0));
        }
        if (surf.isSprite)
            pbrN = safeNormalize(
                mix(vec3(0.0, 0.0, 1.0),
                    mix(pbrN, sampleSpriteSilhouetteNormal(p, 0.65, 0.52), 0.55), surf.inkGate),
                vec3(0.0, 0.0, 1.0));
        if (gainRimAo.w < 0.5)
            autoClassifySurfacePbr(baseSrgb, surf.maxBase, surf.isGround, surf.isSprite, isWater,
                                   pbrRough, pbrMetal);
    }
    float alpha2 = clamp(pbrRough * pbrRough * pbrRough * pbrRough + normVar, 0.048, 1.0);
    vec3 F0 = mix(vec3(0.04), baseLin, pbrMetal);
    vec3 V = vec3(0.0, 0.0, 1.0);
    if ((expPbr == 2 || expPbr == 3) && (surf.chroma > 0.15 || pbrMetal > 0.35))
        F0 = mix(F0, yoshikawaChrysmInterference(max(dot(pbrN, V), 0.0), surf.maxBase), 0.44);
    vec3 pbrLightCol = doGi ? (lightAtSingle(p, radMax, invRadSize) + vec3(0.055, 0.052, 0.048))
                            : vec3(0.11, 0.105, 0.095);
    vec3 Lkey = safeNormalize(vec3(sunDirPad.xy, 0.74), vec3(0.0, 0.0, 1.0));
    vec3 pbrSpec = evalGGXSpecular(pbrN, Lkey, V, alpha2, F0) * pbrLightCol;
    float pbrStr = max(modernParams.x, expPbr > 0 ? 0.85 : 0.0);
    if (expPbr == 1 || expPbr == 3)
        pbrSpec += yoshikawaAnisoCelAndVelvet(pbrN, Lkey, V, F0, pbrLightCol, pbrMetal,
                                              surf.isSprite, surf.inkGate);
    float ndlWrap = clamp(0.5 * dot(pbrN, Lkey) + 0.5, 0.0, 1.0);
    float pbrStyleMix = max(styleLvl, expPbr > 0 ? 1.0 : 0.0);
    vec3 neutralDiff = vec3(mix(1.0, mix(0.90, 1.08, ndlWrap),
                                clamp(pbrStr * 0.45, 0.0, 0.75) * clamp(pbrNormStr, 0.0, 1.2)));
    vec3 pbrDiffTint = mix(neutralDiff, yoshikawaPbrDiffuseTint(ndlWrap, pbrStr, pbrNormStr),
                           clamp(pbrStyleMix, 0.0, 1.0));
    if (directLightColor.w > 0.005 && directLightPos.z > 4.0)
    {
        vec2 dlv = directLightPos.xy - p;
        float dAtten = 1.0 - smoothstep(0.0, directLightPos.z, length(dlv));
        if (dAtten > 0.001)
            pbrSpec += evalGGXSpecular(pbrN, safeNormalize(vec3(dlv, 18.0), V), V, alpha2, F0) *
                       directLightColor.rgb * (dAtten * dAtten * min(directLightColor.w, 1.1));
    }
    float pbrGate = surf.isSprite ? (surf.inkGate * lumaGate) : lumaGate;
    vec3 shadedPbr = litLin * mix(vec3(1.0), pbrDiffTint, pbrGate);
    if (pbrStyleMix > 0.001)
        shadedPbr = yoshikawaGouachePigmentBoost(
            shadedPbr, surf.maxBase, pbrGate, ndlWrap,
            0.045 * min(pbrStr, 1.25) * clamp(pbrStyleMix, 0.0, 1.0));
    return shadedPbr + min(pbrSpec * (0.28 * pbrStr * pbrGate), vec3(0.075));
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

    ivec2 gatherSize = textureSize(gather, 0);
    ivec2 gatherMax = max(gatherSize - ivec2(1), ivec2(0));
    float centerGatherA = texelFetch(gather, clamp(ivec2(p), ivec2(0), gatherMax), 0).a;
    if (centerGatherA > 0.9)
        return;

    vec3 baseSrgb = result.rgb;
    int flags = int(params.w);
    bool isWater = eyeCandyTime.y > 0.5;
    YoshikawaSurfaceInfo surf = classifyYoshikawaSurface(material, baseSrgb, isWater);
    bool actor = surf.isSprite;
    bool ground = surf.isGround;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));

    float shadow = 0.0;
    if (ground && (params.y > 0.0 || (flags & 2) != 0 || modernParams.y > 0.001 ||
                   expModeParams.y > 0.5))
        shadow = filteredShadow(p, baseSrgb, maskToSrc, gatherMax, centerGatherA);

    bool isBattle = (flags & 16) != 0 || eyeCandyTime.z > 0.5;
    bool muted = eyeCandyTime.w >= 0.5;
    int expPbr = int(expModeParams.x + 0.5);
    int expShadow = int(expModeParams.y + 0.5);
    int expSpellAura = int(expModeParams.z + 0.5);
    int retailElem = int(expModeParams.w + 0.5);
    float styleLvl = styleControlParams.x;
    bool hasAuraAnchor = auraAnchor0Pos.x > -500.0 || auraAnchor1Pos.x > -500.0;
    bool doGi = params.x > 0.0;
    bool doShafts = (flags & 8) != 0 || ((expShadow == 2 || expShadow == 3) && !muted);
    bool doPbr = modernParams.x > 0.001 || expPbr > 0;
    bool doBattleModern = modernParams.z > 0.001 && isBattle;
    bool doStatusAura = (modernParams.w > 0.001 || expSpellAura >= 2) && hasAuraAnchor;
    bool doYoshikawaStyle = styleLvl > 0.001 && surf.applicable;
    if (shadow <= 0.0 && !doGi && !((flags & 4) != 0 && actor) && !doShafts &&
        !(eyeCandyParams.x > 0.001 && ground) && eyeCandyParams.y <= 0.001 &&
        !(eyeCandyParams.z > 0.001 && ground) && !(eyeCandyParams.w > 0.001 && !muted) &&
        yoshikawaParams.x <= 0.001 && !(yoshikawaParams.y > 0.001 && !muted) &&
        yoshikawaParams.z <= 0.001 && !(yoshikawaParams.w > 0.001 && actor && !muted) &&
        !(sunDirPad.w > 0.001 && actor && !muted) &&
        !(depthWetParams.z > 0.001 && depthWetParams.w < 0.999) && !doPbr &&
        modernParams.y <= 0.001 && expShadow == 0 && !doBattleModern && !doStatusAura &&
        !doYoshikawaStyle && expSpellAura == 0)
        return;

    float impactCrest = (doBattleModern && !muted)
                            ? evalBattleImpactRefraction(p, maskToSrc, invSceneSize, baseSrgb)
                            : 0.0;
    float hdrHeadroom = max(hdrShadowParams.x, 1.0);
    bool hdrActive = hdrHeadroom > 1.01;
    vec3 baseLin = hdrActive ? pow(max(baseSrgb, vec3(0.0)), vec3(2.2)) : srgbToLinear(baseSrgb);
    vec2 radMax = doGi ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
    vec2 invRadSize = doGi ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, surf.luma);
    vec3 litLin = baseLin;

    if (doGi)
        litLin = evalRadianceGiPass(p, baseLin, litLin, surf, fragPx, srcMin, srcMax, maskToSrc,
                                    radMax, invRadSize, lumaGate, hdrHeadroom, hdrActive, flags);
    if (hdrActive && any(greaterThan(material.rgb, vec3(0.02))))
        litLin = min(litLin + srgbToLinear(material.rgb) * max(hdrShadowParams.w, 0.0) *
                                  (hdrHeadroom - 1.0) * 0.45 * smoothstep(0.25, 0.80, surf.maxBase),
                     vec3(hdrHeadroom));
    if ((flags & 4) != 0 && actor)
        litLin += (1.0 - litLin) * rim(p, fragPx, srcMin, srcMax, baseSrgb, radMax, invRadSize) *
                  surf.inkGate * max(gainRimAo.x, 0.0);
    if (doShafts)
        litLin += (1.0 - litLin) *
                  textureLod(gather, clamp(p, vec2(0.5), vec2(gatherSize) - 0.5) / vec2(gatherSize),
                             0.0)
                      .rgb *
                  lumaGate;
    if (eyeCandyParams.x > 0.001 && ground)
        shadow = max(shadow, evalFootContactShadow(p, surf.luma, eyeCandyParams.x));
    if (eyeCandyParams.y > 0.001)
    {
        float relief = evalMicroReliefFactor(scene, fragPx, srcMin, srcMax, eyeCandyParams.y,
                                             sunDirPad.xy);
        litLin = max(litLin * (1.0 + relief * (actor ? 0.38 : 0.72) * (actor ? surf.inkGate : lumaGate)),
                     vec3(0.0));
    }
    if (eyeCandyParams.z > 0.001 && ground)
    {
        float nUp = depthWetParams.y > 0.5
                        ? max(reconstructDepthNormal(p, sampleViewDepth(p)).z, 0.0)
                        : 1.0;
        litLin = evalWaterCausticsAndGlint(p, baseSrgb, baseLin, litLin, surf.maxBase,
                                           eyeCandyTime.x, isWater, eyeCandyParams.z, nUp, lumaGate);
    }
    if (eyeCandyParams.w > 0.001 && !muted)
    {
        vec3 sRad = doGi ? lightAtSingle(p, radMax, invRadSize) : vec3(0.0);
        float glow = smoothstep(0.10, 0.58, max3(sRad)) * (isBattle ? 0.18 : 0.11) * eyeCandyParams.w;
        litLin += (1.0 - min(litLin, vec3(0.95))) * sRad * glow * lumaGate;
    }
    if (yoshikawaParams.x > 0.001)
    {
        if (actor && surf.inkGate > 0.001)
        {
            vec3 macroN = sampleSpriteSilhouetteNormal(p, 0.72, 0.58);
            vec3 lDir = normalize(vec3(sunDirPad.xy, 0.78));
            float celT = smoothstep(0.26, 0.76, 0.5 * dot(macroN, lDir) + 0.5);
            vec3 skyFill = mix(vec3(0.84, 0.93, 1.08), vec3(1.05, 1.02, 0.95), celT) *
                           (0.55 * max(-macroN.y, 0.0) + 0.45 * surf.crownWeight) * 0.085;
            vec3 groundBounce = vec3(1.08, 0.94, 0.78) *
                                (0.55 * max(macroN.y, 0.0) + 0.45 * surf.footWeight) * 0.095;
            vec3 celGain = mix(vec3(1.0), yoshikawaKeyShadowTint(celT) + skyFill + groundBounce,
                               clamp(0.46 * yoshikawaParams.x * surf.inkGate, 0.0, 0.85));
            vec3 celLit = yoshikawaGouachePigmentBoost(litLin * celGain, surf.maxBase, surf.inkGate,
                                                       celT, 0.065 * min(yoshikawaParams.x, 1.25));
            float cp = max3(celLit);
            if (cp > 0.92 && !hdrActive)
                celLit *= (0.92 + (cp - 0.92) / (1.0 + (cp - 0.92) * 3.0)) / cp;
            litLin = celLit;
        }
        else if (ground)
            shadow = max(shadow, evalSpriteDirectionalDropShadow(p, surf.luma, yoshikawaParams.x));
    }
    if (yoshikawaParams.y > 0.001 && !muted)
    {
        float lumSpell = smoothstep(0.32, 0.82, surf.maxBase) * smoothstep(0.14, 0.42, surf.chroma);
        if (lumSpell > 0.01 && (isBattle || surf.isLuminousSpell))
        {
            vec3 avg = (texelFetch(scene, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb +
                        texelFetch(scene, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb) *
                       0.25;
            vec3 avgLin = hdrActive ? pow(max(avg, vec3(0.0)), vec3(2.2)) : srgbToLinear(avg);
            float breathe = 1.0 + 0.015 * sin(eyeCandyTime.x * 1.4) * yoshikawaParams.y;
            litLin = mix(litLin, max(avgLin, litLin * 0.94) * breathe,
                         clamp(0.20 * yoshikawaParams.y * lumSpell, 0.0, 0.28));
        }
    }
    if (yoshikawaParams.z > 0.001 && doGi)
        evalGiMultiBounceAndPenumbra(p, ground, lumaGate, maskToSrc, radMax, invRadSize, litLin,
                                     shadow);
    if (yoshikawaParams.w > 0.001 && actor && !muted && surf.inkGate > 0.001)
    {
        float breathe = 0.65 + 0.35 * sin(eyeCandyTime.x * 1.45 + p.y * 0.05);
        bool edge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                    surface(p + vec2(0.0, -1.5)).a > 0.9;
        vec3 microAdd = edge ? mix(vec3(0.95, 0.90, 0.80), baseLin + vec3(0.25), 0.35) *
                                   (0.025 * breathe * yoshikawaParams.w)
                             : vec3(0.0);
        if (surf.maxBase > 0.42 && surf.chroma > 0.12)
        {
            float glint = pow(clamp(0.5 + 0.5 * sin(eyeCandyTime.x * 2.1 + p.x * 0.18 - p.y * 0.14),
                                    0.0, 1.0),
                              6.0);
            microAdd += baseLin * (glint * 0.05 * yoshikawaParams.w *
                                   ((isBattle || surf.isLuminousSpell) ? 1.15 : 0.85));
        }
        litLin += (1.0 - min(litLin, vec3(0.95))) * microAdd * surf.inkGate;
    }
    if (sunDirPad.w > 0.001 && actor && !muted && surf.inkGate > 0.001)
    {
        float t = eyeCandyTime.x;
        float breathe = 0.72 + 0.16 * sin(t * 0.43 + p.y * 0.03) +
                        0.08 * sin(t * 0.97 + p.x * 0.04) + 0.04 * sin(t * 1.61);
        vec3 warmCol = vec3(1.0, 0.88, 0.70);
        float falloff = 0.45;
        if (directLightColor.w > 0.005 && directLightPos.z > 4.0)
        {
            vec2 dv = p - directLightPos.xy;
            float invR = 1.0 / max(directLightPos.z, 48.0);
            falloff = exp(-dot(dv * invR, dv * invR) * 2.2);
            warmCol = mix(warmCol, directLightColor.rgb, 0.45);
        }
        else
        {
            vec2 anchor = battleFocusPos.x > -500.0 ? battleFocusPos.xy : auraAnchor0Pos.xy;
            if (anchor.x > -500.0)
            {
                vec2 dv = (p - anchor) / vec2(72.0, 64.0);
                falloff = exp(-dot(dv, dv) * 1.8);
            }
        }
        litLin += (1.0 - min(litLin, vec3(0.95))) * warmCol *
                  min(0.045 * sunDirPad.w * breathe * falloff, 0.06) * surf.inkGate;
    }
    if (doPbr)
        litLin = evalPbrShadingPass(p, baseSrgb, baseLin, litLin, surf, fragPx, srcMin, srcMax,
                                    radMax, invRadSize, lumaGate, doGi, isWater, expPbr, styleLvl);
    if (doYoshikawaStyle)
    {
        if (surf.isSprite)
        {
            YoshikawaRoleContext role =
                resolveYoshikawaRoleContext(p, styleControlParams, isBattle, surf.toweringWeight);
            bool spriteEdge = surface(p + vec2(-1.5, 0.0)).a > 0.9 ||
                              surface(p + vec2(1.5, 0.0)).a > 0.9 ||
                              surface(p + vec2(0.0, -1.5)).a > 0.9;
            litLin = yoshikawaEvalEntitySpriteStyle(litLin, surf, role,
                                                    sampleSpriteSilhouetteNormal(p, 0.72, 0.58),
                                                    sunDirPad.xy, spriteEdge, eyeCandyTime.x, p,
                                                    muted);
        }
        else
        {
            litLin = yoshikawaEvalWorldSurfaceStyle(litLin, surf, styleLvl, isWater);
        }
        if (surf.isLuminousSpell)
            litLin = yoshikawaEvalSpellLuminanceStyle(litLin, material, surf, retailElem, styleLvl,
                                                      eyeCandyTime.x, p, muted);
    }
    if (doStatusAura)
    {
        float inkG = actor ? surf.inkGate : 1.0;
        vec3 auraAdd = evalCharacterAuraAndBeam(p, auraAnchor0Pos, auraAnchor0Col, actor, inkG,
                                                surf.maxBase, eyeCandyTime.x, muted) +
                       evalCharacterAuraAndBeam(p, auraAnchor1Pos, auraAnchor1Col, actor, inkG,
                                                surf.maxBase, eyeCandyTime.x, muted);
        litLin += (1.0 - min(litLin, vec3(0.95))) * auraAdd;
    }
    if (doBattleModern)
        litLin = evalModernBattleArenaFx(p, litLin, material, ground, actor, doGi, muted,
                                         modernParams.z, actor ? surf.inkGate : 1.0, lumaGate,
                                         impactCrest, surf.toweringWeight,
                                         styleControlParams.y >= 1.75, radMax, invRadSize);
    if ((expSpellAura == 1 || expSpellAura == 3) && surf.applicable && surf.isLuminousSpell && !muted)
        litLin = evalElementalSpellPrism(p, baseSrgb, litLin, material, retailElem, eyeCandyTime.x,
                                         maskToSrc, invSceneSize, hdrActive);
    if ((expSpellAura == 2 || expSpellAura == 3) && hasAuraAnchor)
        litLin = evalSacredCrestAndTwinBeams(p, litLin, ground, actor, muted, surf.inkGate, lumaGate);
    if (depthWetParams.z > 0.001 && depthWetParams.w < 0.999)
    {
        float fadeMul = mix(1.0, clamp(depthWetParams.w, 0.0, 1.0),
                            clamp(depthWetParams.z * 0.85, 0.0, 1.0));
        litLin = min(litLin, baseLin) + max(litLin - baseLin, vec3(0.0)) * fadeMul;
    }

    shadow = clamp(shadow, 0.0, isBattle ? 0.30 : 0.40);
    litLin = applySoftKneeAdditiveLimit(baseLin, litLin, isBattle ? 0.11 : 0.18, hdrHeadroom,
                                         hdrActive);
    vec3 outLin = clamp(litLin * (1.0 - yoshikawaShadowGlaze(styleLvl, expShadow) * shadow),
                        vec3(0.0), vec3(hdrActive ? hdrHeadroom : 1.0));
    if (shadow <= 0.0 && all(equal(litLin, baseLin)))
        return;
    vec3 outSrgb = hdrActive ? pow(max(outLin, vec3(0.0)), vec3(1.0 / 2.2)) : linearToSrgb(outLin);
    result.rgb = mix(baseSrgb, outSrgb, vec3(notEqual(outLin, baseLin)));
}
