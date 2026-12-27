import color_space;
import light_coverage;
import pbr_brdf;
import yoshikawa_stylize;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D radiance;
[[vk::binding(3, 2)]] Sampler2D gather;
[[vk::binding(4, 2)]] Sampler2D texMaterial;
[[vk::binding(5, 2)]] Sampler2D texDepth;

[[vk::binding(0, 3)]]
cbuffer LightUbo
{
    float4 srcRect;
    float4 maskRect;
    float4 params;
};

[[vk::binding(1, 3)]]
cbuffer LightCompositeModUbo
{
    float4 matGround;
    float4 matActor;
    float4 matRaised;
    float4 gainRimAo;
    float4 sunDirPad;          // xy=sun_dir, z=has_mat_buf, w=linear destination
    float4 hdrShadowParams;    // x=hdr_headroom, y=shadow_strength, z=shadow_softness, w=emissive_hdr_gain
    float4 depthWetParams;     // x=wetness, y=has_depth, z=focal pixels, w=scene_fade
    float4 eyeCandyParams;     // x=contact_shadows, y=pbr_micro_relief, z=impact_motion, w=spell_impact_fx
    float4 eyeCandyTime;       // x=anim_time, y=is_water, z=is_battle, w=flash_reduction
    float4 modernParams;       // x=pbr_shading, y=diorama_details, z=battle_modern_fx, w=status_aura_fx
    float4 battleFocusPos;     // xy=active_actor(mask), zw=target_actor(mask), <-500 unset
    float4 battleImpactPos;    // xy=pos(mask), z=radius, w=signed_progress (neg=shockwave)
    float4 battleImpactColor;  // rgb=linear color, w=intensity
    float4 directLightPos;     // xy=pos(mask), z=radius, w=spell_cast_dim
    float4 directLightColor;   // rgb=linear color, w=strength
    float4 auraAnchor0Pos;     // xy=pos(mask), z=kind, w=strength
    float4 auraAnchor0Col;     // rgb=linear color, w=beam_strength
    float4 auraAnchor1Pos;     // xy=pos(mask), z=kind, w=strength
    float4 auraAnchor1Col;     // rgb=linear color, w=beam_strength
    float4 expModeParams;      // x=exp_pbr, y=exp_shadow, z=exp_spell_aura, w=retail_elem_hint
    float4 styleControlParams; // x=reserved, y=battle_role_mode, z=split_theta, w=split_proj
};

#include "light_surface.slang"
#include "depth_normals.slang"
#include "radiance_gi.slang"
#include "battle_aura_fx.slang"

bool sampleAuthoredMaterial(float2 p, inout float3 outN, inout float outRough, inout float outMetal,
                            inout float ambient)
{
    if (sunDirPad.z <= 0.5)
        return false;
    float2 matSz = float2(texSize2D(texMaterial));
    float2 mp = maskRect.xy + clamp(p, float2(0.0, 0.0),
                                    max(maskRect.zw - float2(1.0, 1.0), float2(0.0, 0.0)));
    // The logical pixel centre already includes a half texel. Packed channels
    // must use the exact same coverage sample as the albedo.
    float2 pos = modernParams.y > 0.5 ? mp : mp + 0.5;
    float4 matTex = texMaterial.Load(int3(clamp(int2(pos), 0, int2(matSz) - 1), 0));
    if (matTex.a <= 0.0)
        return false;
    float2 nxy = matTex.xy * 2.0 - 1.0;
    outN = safeNormalize(float3(nxy, sqrt(max(1.0 - dot(nxy, nxy), 0.05))), float3(0.0, 0.0, 1.0));
    if (matTex.a < 0.5)
    {
        uint2 bytes = uint2(round(matTex.ba * 255.0));
        uint orm = bytes.x | (bytes.y << 8u);
        ambient = modernParams.y > 0.5 ? saturate((float(orm >> 10u) - 1.0) / 30.0) : 1.0;
        outRough = max(float((orm >> 5u) & 31u) / 31.0, 0.05);
        outMetal = float(orm & 31u) / 31.0;
    }
    else
    {
        outRough = clamp(matTex.z, 0.05, 1.0);
        outMetal = clamp((matTex.a - 0.5) * 2.0, 0.0, 1.0);
    }
    return true;
}

struct SharedSurfaceData
{
    float3 normal;
    float roughness;
    float metallic;
    float ambient;
    float normVar;
    bool hasAuthored;
    bool hasNormal;
    float3 radSingle;
};

SharedSurfaceData buildSharedSurfaceData(float2 p, float4 matProfile, YoshikawaSurfaceInfo surf,
                                         int2 fragPx, int2 srcMin, int2 srcMax, float2 radMax,
                                         float2 invRadSize, bool doGi, bool doPbr, bool isWater,
                                         int expPbr)
{
    SharedSurfaceData d;
    d.normal = float3(0.0, 0.0, 1.0);
    d.roughness = clamp(matProfile.x, 0.05, 1.0);
    d.metallic = clamp(matProfile.y, 0.0, 1.0);
    d.normVar = 0.0;
    d.ambient = 1.0;
    d.hasAuthored = sampleAuthoredMaterial(p, d.normal, d.roughness, d.metallic, d.ambient);
    d.hasNormal = d.hasAuthored;
    d.radSingle = doGi ? lightAtSingle(p, radMax, invRadSize) : float3(0.0, 0.0, 0.0);
    if (!d.hasAuthored && (matProfile.z > 0.001 || doPbr))
    {
        d.normal = synthesizeScharrNormal(scene, fragPx, srcMin, srcMax, doPbr ? 0.48 : 0.45,
                                          d.normVar);
        if (doPbr && (expPbr == 2 || expPbr == 3))
            d.normal = safeNormalize(
                lerp(d.normal, synthesizeWideMacroNormal(scene, fragPx, srcMin, srcMax), 0.35),
                float3(0.0, 0.0, 1.0));
        if (depthWetParams.y > 0.5)
        {
            float dC = sampleViewDepth(p);
            if (dC > 0.0)
                d.normal = safeNormalize(lerp(d.normal, reconstructDepthNormal(p, dC, depthWetParams.z), 0.66),
                                         float3(0.0, 0.0, 1.0));
        }
        d.hasNormal = true;
    }
    return d;
}

float3 evalRadianceGiPass(float2 p, float3 baseLin, float3 litLin, YoshikawaSurfaceInfo surf,
                          float4 matProfile, SharedSurfaceData sd, float2 maskToSrc, float2 radMax,
                          float2 invRadSize, float lumaGate, float hdrHeadroom, bool hdrActive,
                          int flags)
{
    float3 incomingLin = lightAt(p, radMax, invRadSize) * lerp(0.55, 1.0, sd.ambient) +
                         bounce(p, surf.isSprite, maskToSrc, radMax, invRadSize) * sd.ambient;
    float3 reflectance = surf.isGround ? 0.34 + 0.52 * baseLin : 0.22 + 0.64 * baseLin;
    float3 rawLight = incomingLin * reflectance * max(params.z, 0.0);
    float normalStrength = sd.hasAuthored ? max(matProfile.z, 0.85) : matProfile.z;
    float specStrength = matProfile.w;
    float roughness = sd.roughness;
    float metallic = sd.metallic;
    float3 surfNormal = sd.normal;
    float wetness = clamp(depthWetParams.x, 0.0, 1.0);
    if (wetness > 0.01 && surf.isGround)
    {
        roughness = lerp(roughness, 0.22, wetness);
        specStrength = max(specStrength, 0.34 * wetness);
        float fresnel = fresnelSchlick(max(surfNormal.z, 0.0), 0.04);
        rawLight +=
            float3(0.18, 0.24, 0.34) * fresnel * wetness * (0.07 + 0.22 * max3(incomingLin));
    }
    if (sd.hasNormal && (normalStrength > 0.001 || specStrength > 0.001))
    {
        float gx = max3(lightAtSingle(p + float2(3.0, 0.0), radMax, invRadSize)) -
                   max3(lightAtSingle(p - float2(3.0, 0.0), radMax, invRadSize));
        float gy = max3(lightAtSingle(p + float2(0.0, 3.0), radMax, invRadSize)) -
                   max3(lightAtSingle(p - float2(0.0, 3.0), radMax, invRadSize));
        float3 L = normalize(float3(float2(gx, gy) * 18.0 + sunDirPad.xy, 0.72));
        float diffMod = lerp(1.0, clamp(0.55 + 0.65 * max(dot(surfNormal, L), 0.0), 0.35, 1.35),
                             clamp(normalStrength, 0.0, 2.0) * 0.65);
        rawLight *= diffMod;
        if (specStrength > 0.001)
        {
            float3 H = normalize(L + float3(0.0, 0.0, 1.0));
            float shininess = lerp(4.0, 64.0, (1.0 - roughness) * (1.0 - roughness));
            float spec = pow(max(dot(surfNormal, H), 0.0), shininess) * specStrength *
                         (1.0 - roughness * 0.75);
            rawLight += incomingLin * lerp(float3(1.0, 1.0, 1.0), baseLin, metallic) * spec * 0.35;
        }
    }
    float peak = max3(rawLight);
    if (surf.isGround && lumaGate < 1.0 && depthWetParams.y > 0.5 && sampleViewDepth(p) > 0.0)
        lumaGate = smoothstep(0.008, 0.075, surf.luma);
    float ceiling = ((flags & 16) != 0 ? 0.09 : 0.15) * (hdrActive ? hdrHeadroom : 1.0);
    float3 exposure = rawLight * ((peak * ceiling) / max((peak + ceiling) * peak, 1e-5));
    // The local floor return shares the final highlight limit with the direct response.
    if (modernParams.y > 0.5 && surf.isSprite && surf.spriteHeight < 12.0 && surf.applicable)
        exposure += floorBounce(p, surf.spriteHeight, maskToSrc, radMax, invRadSize) *
                    surf.inkGate * sd.ambient * saturate(params.z);
    return hdrActive ? min(litLin + exposure * lumaGate, float3(hdrHeadroom, hdrHeadroom, hdrHeadroom))
                     : litLin + (1.0 - litLin) * exposure * lumaGate;
}

float3 evalPbrShadingPass(float2 p, float3 baseSrgb, float3 baseLin, float3 litLin,
                          YoshikawaSurfaceInfo surf, float4 pbrProfile, SharedSurfaceData sd,
                          float lumaGate, bool doGi, bool isWater, int expPbr)
{
    float pbrRough = sd.roughness;
    float pbrMetal = sd.metallic;
    float pbrNormStr = max(pbrProfile.z, 0.72);
    float3 pbrN = sd.normal;
    if (!sd.hasAuthored)
    {
        if (surf.isSprite)
            pbrN = safeNormalize(
                lerp(float3(0.0, 0.0, 1.0),
                     lerp(pbrN, sampleSpriteSilhouetteNormal(p, 0.65, 0.52), 0.55), surf.inkGate),
                float3(0.0, 0.0, 1.0));
        if (gainRimAo.w < 0.5)
            autoClassifySurfacePbr(baseSrgb, surf.maxBase, surf.isGround, surf.isSprite, isWater,
                                   pbrRough, pbrMetal);
    }
    float alpha2 = filterGgxAlpha2(pbrRough, pbrN, sd.normVar);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseLin, pbrMetal);
    float3 V = float3(0.0, 0.0, 1.0);
    if ((expPbr == 2 || expPbr == 3) && (surf.chroma > 0.15 || pbrMetal > 0.35))
        F0 = lerp(F0, yoshikawaChrysmInterference(max(dot(pbrN, V), 0.0), surf.maxBase), 0.44);
    float3 pbrLightCol = doGi ? (sd.radSingle + float3(0.055, 0.052, 0.048))
                              : float3(0.11, 0.105, 0.095);
    float3 Lkey = safeNormalize(float3(sunDirPad.xy, 0.74), float3(0.0, 0.0, 1.0));
    float3 pbrSpec = evalGGXSpecular(pbrN, Lkey, V, alpha2, F0) * pbrLightCol;
    float pbrStr = max(modernParams.x, expPbr > 0 ? 0.85 : 0.0);
    if (expPbr == 1 || expPbr == 3)
        pbrSpec += yoshikawaAnisoCelAndVelvet(pbrN, Lkey, V, F0, pbrLightCol, pbrMetal,
                                              surf.isSprite, surf.inkGate);
    float ndlWrap = clamp(0.5 * dot(pbrN, Lkey) + 0.5, 0.0, 1.0);
    float pbrStyleMix = expPbr > 0 ? 1.0 : 0.0;
    float3 hemiHarmony = lerp(float3(0.92, 0.96, 1.04), float3(1.03, 1.00, 0.96), ndlWrap);
    float3 neutralDiff = lerp(float3(1.0, 1.0, 1.0), hemiHarmony * lerp(0.90, 1.08, ndlWrap),
                              clamp(pbrStr * 0.45, 0.0, 0.75) * clamp(pbrNormStr, 0.0, 1.2));
    float3 pbrDiffTint = lerp(neutralDiff, yoshikawaPbrDiffuseTint(ndlWrap, pbrStr, pbrNormStr),
                              clamp(pbrStyleMix, 0.0, 1.0));
    if (directLightColor.w > 0.005 && directLightPos.z > 4.0)
    {
        float2 dlv = directLightPos.xy - p;
        float dAtten = 1.0 - smoothstep(0.0, directLightPos.z, length(dlv));
        if (dAtten > 0.001)
            pbrSpec += evalGGXSpecular(pbrN, safeNormalize(float3(dlv, 18.0), V), V, alpha2, F0) *
                       directLightColor.rgb * (dAtten * dAtten * min(directLightColor.w, 1.1));
    }
    float pbrGate = surf.isSprite ? (surf.inkGate * lumaGate) : lumaGate;
    float3 shadedPbr = litLin * lerp(float3(1.0, 1.0, 1.0), pbrDiffTint, pbrGate);
    if (pbrStyleMix > 0.001)
        shadedPbr = yoshikawaGouachePigmentBoost(
            shadedPbr, surf.maxBase, pbrGate, ndlWrap,
            0.045 * min(pbrStr, 1.25) * clamp(pbrStyleMix, 0.0, 1.0));
    return shadedPbr + min(pbrSpec * (0.28 * pbrStr * pbrGate), float3(0.075, 0.075, 0.075));
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    float2 vUv = input.vUv;
    float2 p = vUv * maskRect.zw;
    int2 srcMin = int2(srcRect.xy);
    int2 srcMax = max(int2(srcRect.xy + srcRect.zw) - int2(1, 1), srcMin);
    int2 fragPx = clamp(int2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    float2 invSceneSize = 1.0 / max(float2(texSize2D(scene)), float2(1.0, 1.0));
    float2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + float2(0.5, 0.5),
                           srcRect.xy + srcRect.zw - float2(0.5, 0.5)) *
                     invSceneSize;
    float4 result = scene.SampleLevel(sceneUv, 0.0);
    float3 baseSrgb = result.rgb;
    bool linearOut = sunDirPad.w > 0.5;
    if (linearOut)
        result.rgb = sceneLinear(baseSrgb);
    float4 material = surface(p);
    if (material.a < 0.1)
        return result;

    int2 gatherSize = texSize2D(gather);
    int2 gatherMax = max(gatherSize - int2(1, 1), int2(0, 0));
    float centerGatherA = gather.Load(int3(clamp(int2(p), int2(0, 0), gatherMax), 0)).a;
    if (centerGatherA > 0.9)
        return result;

    int flags = int(params.w);
    bool isWater = eyeCandyTime.y > 0.5;
    YoshikawaSurfaceInfo surf = classifyYoshikawaSurface(material, baseSrgb, isWater);
    bool actor = surf.isSprite;
    bool ground = surf.isGround;
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));

    float shadow = 0.0;
    if (ground && (params.y > 0.0 || (flags & 2) != 0 || expModeParams.y > 0.5))
        shadow = filteredShadow(p, baseSrgb, maskToSrc, gatherMax, centerGatherA);

    bool isBattle = (flags & 16) != 0 || eyeCandyTime.z > 0.5;
    bool muted = eyeCandyTime.w >= 0.5;
    int expPbr = int(expModeParams.x + 0.5);
    int expShadow = int(expModeParams.y + 0.5);
    int expSpellAura = int(expModeParams.z + 0.5);
    int retailElem = int(expModeParams.w + 0.5);
    bool hasAuraAnchor = auraAnchor0Pos.x > -500.0 || auraAnchor1Pos.x > -500.0;
    bool doGi = params.x > 0.0;
    bool doShafts = (expShadow == 2 || expShadow == 3) && !muted &&
                    (modernParams.y < 0.5 || (doGi && ground && !surf.isLuminousSpell));
    bool doPbr = modernParams.x > 0.001 || expPbr > 0;
    bool doBattleModern = modernParams.z > 0.001 && isBattle;
    bool doStatusAura = (modernParams.w > 0.001 || expSpellAura >= 2) && hasAuraAnchor;
    if (shadow <= 0.0 && !doGi && !((flags & 4) != 0 && actor) && !doShafts &&
        !(eyeCandyParams.x > 0.001 && ground) && eyeCandyParams.y <= 0.001 &&
        !(eyeCandyParams.w > 0.001 && !muted) && !doPbr &&
        expShadow == 0 && !doBattleModern && !doStatusAura && expSpellAura == 0)
        return result;

    float impactCrest = (doBattleModern && eyeCandyParams.z > 0.5 && !muted)
                            ? evalBattleImpactRefraction(p, maskToSrc, invSceneSize, baseSrgb)
                            : 0.0;
    float hdrHeadroom = max(hdrShadowParams.x, 1.0);
    bool hdrActive = hdrHeadroom > 1.01;
    float3 baseLin = (linearOut && impactCrest <= 0.0) ? result.rgb : sceneLinear(baseSrgb);
    float2 radMax = doGi ? (ceil(maskRect.zw / params.x) - 0.5) : float2(0.5, 0.5);
    float2 invRadSize = doGi ? (1.0 / float2(texSize2D(radiance))) : float2(0.0, 0.0);
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, surf.luma);
    float3 litLin = baseLin;
    float4 matProfile = surf.isGround ? matGround : (surf.isSprite ? matActor : matRaised);
    SharedSurfaceData sd = {};
    if (doGi || doPbr || (eyeCandyParams.w > 0.001 && !muted))
        sd = buildSharedSurfaceData(p, matProfile, surf, fragPx, srcMin, srcMax, radMax,
                                    invRadSize, doGi, doPbr, isWater, expPbr);

    if (doGi)
        litLin = evalRadianceGiPass(p, baseLin, litLin, surf, matProfile, sd, maskToSrc, radMax,
                                    invRadSize, lumaGate, hdrHeadroom, hdrActive, flags);
    if (hdrActive && any(material.rgb > float3(0.02, 0.02, 0.02)))
        litLin = min(litLin + srgbToLinear(material.rgb) * max(hdrShadowParams.w, 0.0) *
                                  (hdrHeadroom - 1.0) * 0.45 * smoothstep(0.25, 0.80, surf.maxBase),
                     float3(hdrHeadroom, hdrHeadroom, hdrHeadroom));
    if ((flags & 4) != 0 && actor)
        litLin += max(1.0 - litLin / hdrHeadroom, float3(0.0, 0.0, 0.0)) *
                  rim(p, fragPx, srcMin, srcMax, baseSrgb, radMax, invRadSize) *
                  surf.inkGate * max(gainRimAo.x, 0.0);
    if (doShafts)
        litLin += max(1.0 - litLin / hdrHeadroom, float3(0.0, 0.0, 0.0)) *
                  gather.SampleLevel(
                            clamp(p, float2(0.5, 0.5), float2(gatherSize) - 0.5) /
                                float2(gatherSize),
                            0.0)
                      .rgb *
                  lumaGate;
    if (eyeCandyParams.x > 0.001 && ground)
        shadow = max(shadow, evalFootContactShadow(p, surf.luma, eyeCandyParams.x));
    if (eyeCandyParams.y > 0.001)
    {
        float relief = evalMicroReliefFactor(scene, fragPx, srcMin, srcMax, eyeCandyParams.y,
                                             sunDirPad.xy);
        litLin = max(
            litLin * (1.0 + relief * (actor ? 0.38 : 0.72) * (actor ? surf.inkGate : lumaGate)),
            float3(0.0, 0.0, 0.0));
    }
    if (eyeCandyParams.w > 0.001 && !muted)
    {
        float3 sRad = doGi ? sd.radSingle : float3(0.0, 0.0, 0.0);
        float glow = smoothstep(0.10, 0.58, max3(sRad)) * (isBattle ? 0.18 : 0.11) * eyeCandyParams.w;
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) * sRad * glow * lumaGate;
    }
    if (doPbr)
        litLin = evalPbrShadingPass(p, baseSrgb, baseLin, litLin, surf, matProfile, sd, lumaGate,
                                    doGi, isWater, expPbr);
    if (doStatusAura)
    {
        float inkG = actor ? surf.inkGate : 1.0;
        float3 auraAdd = evalCharacterAuraAndBeam(p, auraAnchor0Pos, auraAnchor0Col, actor, inkG,
                                                  surf.maxBase, eyeCandyTime.x, muted) +
                         evalCharacterAuraAndBeam(p, auraAnchor1Pos, auraAnchor1Col, actor, inkG,
                                                  surf.maxBase, eyeCandyTime.x, muted);
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) * auraAdd;
    }
    if (doBattleModern)
        litLin = evalModernBattleArenaFx(p, litLin, material, ground, actor, doGi, muted,
                                         modernParams.z, actor ? surf.inkGate : 1.0, lumaGate,
                                         impactCrest, surf.toweringWeight,
                                         styleControlParams.y >= 1.75, radMax, invRadSize);
    if ((expSpellAura == 1 || expSpellAura == 3) && surf.applicable && surf.isLuminousSpell &&
        !muted)
        litLin = evalElementalSpellPrism(p, baseSrgb, litLin, material, retailElem, eyeCandyTime.x,
                                         maskToSrc, invSceneSize, hdrActive);
    if ((expSpellAura == 2 || expSpellAura == 3) && hasAuraAnchor)
        litLin =
            evalSacredCrestAndTwinBeams(p, litLin, ground, actor, muted, surf.inkGate, lumaGate);

    shadow = clamp(shadow, 0.0, isBattle ? 0.30 : 0.40);
    litLin = applySoftKneeAdditiveLimit(baseLin, litLin, isBattle ? 0.11 : 0.18, hdrHeadroom,
                                        hdrActive);
    float maxOut = hdrActive ? hdrHeadroom : 1.0;
    float3 outLin = clamp(litLin * (1.0 - yoshikawaShadowGlaze(expShadow) * shadow),
                          float3(0.0, 0.0, 0.0), float3(maxOut, maxOut, maxOut));
    // Authored panes are light sources, independent of the pigment's diffuse response.
    // Height-tagged actors and translucent spell ribbons retain their painted values.
    int coverage = int(material.a * 255.0 + 0.5);
    if (modernParams.y > 0.5 && doGi && (coverage == 254 || coverage == 241) &&
        max3(material.rgb) > 0.0)
    {
        float strength = saturate(params.z * hdrShadowParams.w) * (muted ? 0.40 : 1.0);
        float3 emitted = sceneLinear(material.rgb) * min(hdrHeadroom, 1.35) * strength;
        outLin = max(outLin, emitted);
        return float4(linearOut ? outLin : sceneRgb(outLin), result.a);
    }
    if (linearOut)
        return float4(outLin, result.a);
    if (shadow <= 0.0 && all(litLin == baseLin))
        return result;
    float3 outSrgb = hdrActive ? pow(max(outLin, float3(0.0, 0.0, 0.0)),
                                     float3(1.0 / 2.2, 1.0 / 2.2, 1.0 / 2.2))
                               : linearToSrgb(outLin);
    result.rgb = float3(outLin.r != baseLin.r ? outSrgb.r : baseSrgb.r,
                        outLin.g != baseLin.g ? outSrgb.g : baseSrgb.g,
                        outLin.b != baseLin.b ? outSrgb.b : baseSrgb.b);
    return result;
}
