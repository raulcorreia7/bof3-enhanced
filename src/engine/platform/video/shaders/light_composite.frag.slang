import color_space;
import scene_surface;
import lighting_budget;
import frame_context;
import stylized_shading;
import combat_aura_fx;
import pbr_brdf;
import radiance_gi;
import depth_normals;
import water_surface;
import material_crystal_lava;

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
[[vk::binding(6, 2)]] Sampler2D texLightVis;
[[vk::binding(7, 2)]] Sampler2D texSurfaceAux;
[[vk::binding(8, 2)]] Sampler2D auraField;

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
    float4 eyeCandyTime;       // x=anim_time, y=water_strength, z=is_battle, w=flash_reduction
    float4 modernParams;       // PBR, scene flags, battle effects, status aura
    float4 battleFocusPos;     // xy=active_actor(mask), zw=target_actor(mask), <-500 unset
    float4 battleImpactPos;    // xy=pos(mask), z=radius, w=signed_progress (neg=shockwave)
    float4 battleImpactColor;  // rgb=linear color, w=intensity
    float4 directLightPos;     // xy=pos(mask), z=radius, w=spell surface glow
    float4 directLightColor;   // rgb=linear color, w=strength
    CombatantAnchor legacyCombatants[kMaxCombatantAnchors];
    float4 expModeParams;      // x=experimental PBR, y=shadow mode, z=aura mode, w=retail_elem_hint
    float4 styleControlParams; // x=anchor count, y=battle_role_mode, z=split_theta, w=split_proj
    float4 viewParams;         // mask-local principal point, focal pixels, valid depth
    float4 keyDirRadius;       // view direction toward the key, angular radius
    float4 localCtrl;          // local count, valid visibility, map (+1) or gallery (-1), scenery trim
    float4 localPosZR[3];      // mask x/y, positive view Z, projected range
    float4 linearRGBI[3];      // linear RGB and intensity, same order as LightVis.gba
};

[[vk::binding(2, 3)]] ConstantBuffer<FrameRenderContext> frameCtx;

struct CompositeStyleBundle
{
    StylizedShadingParams style;
    AuraStyle aura;
    CombatantAnchor combatants[kMaxCombatantAnchors];
    float4 auraMeta[kMaxCombatantAnchors];
    TailRow tailRows[kMaxCombatantAnchors];
};

[[vk::binding(3, 3)]] ConstantBuffer<CompositeStyleBundle> styleBundle;

struct CompositeOut
{
    float4 displayColor : SV_Target0;
    float4 bloomExcess : SV_Target1;
};

static const int kMoltenBed = 1 << 6;
static const float kCascadeDiffuseGain = 0.70;
static const float kDepthGiNormalFloor = 0.45;
static const float kBurleyDiffuseMix = 0.35;
static const float kCavityAbsorption = 0.30;
static const float kWetStoneAbsorption = 0.16;

bool hasDetails()
{
    return (frameCtx.sceneFlags & kSceneFlagDetails) != 0u;
}

bool hasModernShadows()
{
    return (frameCtx.sceneFlags & kSceneFlagModernShadows) != 0u;
}

bool hasModernLighting()
{
    return (frameCtx.sceneFlags & kSceneFlagModernLighting) != 0u;
}

bool hasMoltenBed()
{
    return (int(modernParams.y + 0.5) & kMoltenBed) != 0;
}

bool hasSkyKey()
{
    return !(hasDetails() || hasModernShadows()) || any(keyDirRadius.xyz != 0.0);
}

bool2 sampleAuthoredMaterial(float2 p, inout float3 outN, inout float outRough, inout float outMetal,
                             inout float ambient, out float extraAlpha2)
{
    extraAlpha2 = 0.0;
    if (sunDirPad.z <= 0.5)
        return bool2(false, false);
    float2 matSz = float2(texSize2D(texMaterial));
    float2 mp = maskRect.xy + clamp(p, float2(0.0, 0.0),
                                    max(maskRect.zw - float2(1.0, 1.0), float2(0.0, 0.0)));
    bool details = hasDetails();
    float4 matTex = texMaterial.Load(int3(clamp(int2(mp), int2(0, 0), int2(matSz) - int2(1, 1)), 0));
    if (matTex.a <= 0.0)
        return bool2(false, false);
    bool hasNormal = !details || any(matTex.xy > 0.0);
    if (hasNormal)
    {
        float2 nxy = matTex.xy * 2.0 - 1.0;
        outN = safeNormalize(float3(nxy, sqrt(max(1.0 - dot(nxy, nxy), 0.05))), float3(0.0, 0.0, 1.0));
    }
    if (details && matTex.a < 2.0 / 255.0)
    {
        extraAlpha2 = matTex.b;
        return bool2(hasNormal, false);
    }
    if (matTex.a < 127.5 / 255.0)
    {
        uint2 bytes = uint2(round(matTex.ba * 255.0));
        uint orm = bytes.x | (bytes.y << 8u);
        ambient = details ? saturate((float(orm >> 10u) - 1.0) / 30.0) : 1.0;
        outRough = max(float((orm >> 5u) & 31u) / 31.0, 0.05);
        outMetal = float(orm & 31u) / 31.0;
    }
    else
    {
        outRough = clamp(matTex.z, 0.05, 1.0);
        outMetal = clamp((matTex.a - 0.5) * 2.0, 0.0, 1.0);
    }
    return bool2(hasNormal, true);
}

// 4-ALU Reoriented Normal Mapping (RNM) blending a tangent micro-normal onto a base depth normal.
float3 blendNormalsRnm(float3 baseN, float3 detailN)
{
    float3 t = baseN + float3(0.0, 0.0, 1.0);
    float3 u = float3(-detailN.xy, detailN.z);
    if (t.z <= 0.001)
        return baseN;
    return safeNormalize(t * (dot(t, u) / t.z) - u, baseN);
}

struct SharedSurfaceData
{
    float3 normal;
    float roughness;
    float metallic;
    float ambient;
    float normVar;
    float extraAlpha2;
    bool authoredNormal;
    bool authoredOrm;
    bool hasNormal;
    float2 reliefGradient;
    ProbeLight light;
};

SharedSurfaceData buildSharedSurfaceData(SurfacePaint paint, float4 matProfile, float2 maskToSrc,
                                         bool doGi, bool doPbr, bool hasView)
{
    float2 p = paint.position;
    float surfaceZ = paint.depth;
    SharedSurfaceData d;
    d.normal = float3(0.0, 0.0, 1.0);
    d.roughness = clamp(matProfile.x, 0.05, 1.0);
    d.metallic = clamp(matProfile.y, 0.0, 1.0);
    d.normVar = 0.0;
    d.reliefGradient = float2(0.0, 0.0);
    d.ambient = 1.0;
    bool2 authored = sampleAuthoredMaterial(p, d.normal, d.roughness, d.metallic, d.ambient,
                                            d.extraAlpha2);
    d.authoredNormal = authored.x;
    d.authoredOrm = authored.y;
    d.hasNormal = d.authoredNormal;
    d.light = {};
    if (doGi)
        d.light = sampleProbeLight(scene, mask, radiance, texDepth, srcRect, maskRect, params.x,
                                   p, paint.tag, surfaceZ, maskToSrc, paint.tag >= kGroundCoverage);
    if (!d.authoredNormal && (matProfile.z > 0.001 || doPbr))
    {
        d.normal = synthesizeScharrNormal(scene, mask, texDepth, srcRect, maskRect, paint,
                                          doPbr ? 0.48 : 0.45, d.normVar, d.reliefGradient);
        if (doPbr && styleBundle.style.mineralStopA.w > 0.01)
            d.normal = safeNormalize(
                lerp(d.normal,
                     synthesizeWideMacroNormal(scene, mask, texDepth, srcRect, maskRect, paint),
                     0.35),
                float3(0.0, 0.0, 1.0));
        d.hasNormal = true;
    }
    if (surfaceZ > 0.0 && (d.hasNormal || (hasModernLighting() && doGi)) &&
        (!d.authoredNormal || hasView))
    {
        float2 principal = hasView ? viewParams.xy : maskRect.zw * 0.5;
        float focal = hasView ? viewParams.z : depthWetParams.z;
        float3 n = reconstructDepthNormal(texDepth, maskRect, p, surfaceZ, focal, principal,
                                          hasView);
        if (d.hasNormal)
            d.normal = blendNormalsRnm(n, d.normal);
        else
        {
            d.normal = n;
            d.hasNormal = true;
        }
    }
    return d;
}

float surfaceAbsorption(SharedSurfaceData sd, bool ground)
{
    float cavity = kCavityAbsorption * (1.0 - sd.ambient);
    float rain = ground ? smoothstep(0.22, 1.0, depthWetParams.x) : 0.0;
    float pores = sd.roughness * sd.roughness * (1.0 - sd.metallic);
    return cavity + (1.0 - cavity) * kWetStoneAbsorption * rain * pores;
}

struct LightReceiver
{
    float4 visibility;
    float z;
    int count;
};

float3 glassScatter(float2 p, float z, int glass)
{
    float3 light = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 3; ++i)
    {
        if ((glass & (1 << i)) == 0)
            continue;
        float4 lamp = localPosZR[i];
        static const float kDustReach = 0.30;
        float radius = lamp.w * kDustReach;
        float2 offset = p - lamp.xy;
        float d2 = dot(offset, offset);
        if (d2 >= radius * radius || lamp.z <= 0.0)
            continue;
        static const float kFrameDepth = 0.012;
        float front = sampleViewDepth(texDepth, maskRect, lamp.xy);
        float open = front > 0.0 ? smoothstep(1.0 - 2.0 * kFrameDepth, 1.0 - kFrameDepth,
                                              front / lamp.z)
                                 : 1.0;
        float r2 = d2 / (radius * radius);
        float span = radius * sqrt(1.0 - r2);
        float path = (z / lamp.z - 1.0) * viewParams.z;
        float transmission = smoothstep(-span, span, path);
        float amount = transmission * (1.0 - r2) * (1.0 - r2) / (1.0 + 14.0 * r2);
        light += linearRGBI[i].rgb * (linearRGBI[i].w * amount * open);
    }
    return light * (0.12 * max(params.z, 0.0));
}

float3 hiddenLampShare(float2 p, LightReceiver receiver)
{
    float3 total = float3(1.0, 1.0, 1.0);
    float3 hidden = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < receiver.count; ++i)
    {
        float4 lamp = localPosZR[i];
        if (lamp.z <= 0.0 || lamp.w <= 0.0 || linearRGBI[i].w <= 0.0)
            continue;
        float3 delta = toLocalLight(p, receiver.z, lamp, viewParams);
        float falloff = saturate(1.0 - dot(delta, delta) / (lamp.w * lamp.w));
        float3 source = linearRGBI[i].rgb * (linearRGBI[i].w * falloff * falloff);
        total += source;
        hidden += source * (1.0 - receiver.visibility[i + 1]);
    }
    return hidden / total;
}

float3 shadingKey(bool hasView)
{
    float3 key = hasView ? float3(keyDirRadius.xy, -keyDirRadius.z) : float3(0.0, 0.0, 0.0);
    // An enclosed room can orient material highlights without adding a sky caster.
    if (!hasSkyKey() && frameCtx.indoorDefaultDir.w > 0.5)
        return safeNormalize(frameCtx.indoorDefaultDir.xyz, float3(0.0, 0.0, 1.0));
    return safeNormalize(key, normalize(float3(sunDirPad.xy, 0.74)));
}

bool hasDirectImpulse()
{
    return directLightColor.w > 0.005 && directLightPos.z > 4.0;
}

bool touchesGlass(float2 p)
{
    // Each gather covers a 2x2 corner of the deband and AA footprint.
    // Single diagonal taps can straddle narrow tips and miss the entire facet.
    float2 size = float2(texSize2D(texSurfaceAux));
    float2 low = float2(1.0, maskRect.y + 1.0);
    float2 high = float2(size.x - 1.0, maskRect.y + maskRect.w - 1.0);
    // Debanding uses a logical texel. The edge and blend each reach one output pixel.
    float2 radius = 1.0 + 2.0 * maskRect.zw / srcRect.zw;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 delta = 2.0 * float2(i & 1, i >> 1) - 1.0;
        float2 uv = clamp(floor(maskRect.xy + p + delta * radius + 0.5), low, high) / size;
        float4 flags = gatherChannel(texSurfaceAux, uv, 0);
        if (any((uint4(round(flags * 255.0)) & kSurfaceFlagGlassFacet) != 0u))
            return true;
    }
    return false;
}

[shader("fragment")]
CompositeOut main(FragmentInput input)
{
    float2 vUv = input.vUv;
    float2 p = vUv * maskRect.zw;
    int2 srcMin = int2(srcRect.xy);
    int2 srcMax = max(int2(srcRect.xy + srcRect.zw) - int2(1, 1), srcMin);
    int2 fragPx = clamp(int2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    float4 result = scene.Load(int3(fragPx, 0));
    float3 baseSrgb = result.rgb;
    bool linearOut = sunDirPad.w > 0.5;
    if (linearOut)
        result.rgb = sceneLinear(baseSrgb);

    float4 material = resolveVisibleSurface(mask, srcRect, maskRect, p, result.a);
    CompositeOut outColor;
    outColor.displayColor = result;
    outColor.bloomExcess = float4(0.0, 0.0, 0.0, 1.0);

    float4 auxTexel = loadMaskSurface(texSurfaceAux, maskRect, p);
    SurfaceSample surf = (auxTexel.a > 0.01)
                             ? decodeSurfaceAux(auxTexel, material.rgb)
                             : decodeLegacyMaskSample(material, 0u);

    bool visibleFacet = surf.isGlassFacet && !surf.isActorCaster;
    bool shadowPlane = !linearOut && !hasModernLighting() && !hasDetails();
    bool deferGlass = (linearOut || shadowPlane) &&
                      (frameCtx.sceneFlags & kSceneFlagGlassFacets) != 0u &&
                      !surf.isActorCaster && !surf.isUi && !surf.isTransientSpell;
    [branch] if (deferGlass)
    {
        // A non-violet neighbor can still decide a violet texel's AA weights.
        bool filterGlass = (frameCtx.sceneFlags & kSceneFlagFilterGlass) != 0u;
        deferGlass = visibleFacet || (filterGlass && touchesGlass(p));
        if (linearOut && deferGlass)
            outColor.displayColor.a = kLinearGlassSample;
    }

    int2 gatherSize = texSize2D(gather);
    int2 gatherMax = max(gatherSize - int2(1, 1), int2(0, 0));
    bool modernShadows = hasModernShadows();
    int2 owner = clamp(int2(modernShadows ? receiverPosition(maskRect, p) : p), int2(0, 0), gatherMax);
    float centerGatherA = gather.Load(int3(owner, 0)).a;
    bool covered = material.a >= 0.1 && centerGatherA <= 0.9 && !surf.isUi;

    int flags = int(params.w);
    bool actor = surf.isActorCaster;
    int coverage = int(material.a * 255.0 + 0.5);
    bool spell = coverage == 253 || surf.isTransientSpell;
    bool ground = surf.isGroundReceiver && !spell;

    float2 scale = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float2 whole = round(scale);
    float2 maskToSrc = select(whole * maskRect.zw == srcRect.zw, whole, scale);

    float surfaceZ = covered && depthWetParams.y > 0.5 && !actor && !spell
                         ? sampleViewDepth(texDepth, maskRect, p)
                         : 0.0;
    bool isBattle = isArenaScene(frameCtx.sceneFlags) || (flags & 16) != 0 || eyeCandyTime.z > 0.5;
    bool muted = (styleBundle.aura.auraFlags & kAuraFlagMuted) != 0u || eyeCandyTime.w >= 0.5;
    int anchorCount = !isWorldMapScene(frameCtx.sceneFlags)
                          ? clamp(int(styleControlParams.x + 0.5), 0, kMaxCombatantAnchors)
                          : 0;
    bool details = hasDetails();
    bool modernLighting = hasModernLighting();
    bool worldBounce = details || modernLighting;
    bool hasView = worldBounce && viewParams.w > 0.5 && viewParams.z > 0.0 &&
                   depthWetParams.y > 0.5;
    bool hasShadowView = modernShadows && viewParams.w > 0.5 && viewParams.z > 0.0 &&
                         depthWetParams.y > 0.5;
    bool useVis = hasShadowView && localCtrl.y > 0.5 && !spell;
    bool doGi = params.x > 0.0;
    bool doShafts = eyeCandyTime.w < 0.5 && (!details || (doGi && ground && !surf.isTransientSpell)) &&
                    any(gather.Load(int3(clamp(int2(p), int2(0, 0), gatherMax), 0)).rgb > 0.0005);
    bool doPbr = modernParams.x > 0.001 || expModeParams.x > 0.0;
    bool biome = worldBounce && ground && !actor && !surf.isWater &&
                 !surf.isGlassFacet && !surf.isPersistentEmitter && coverage == 255 &&
                 frameCtx.oklabGradeShadow.w + frameCtx.oklabGradeMid.w + frameCtx.oklabGradeHigh.w > 0.0;
    bool doBattleModern = modernParams.z > 0.001 && isBattle;
    bool doStatusAura = (modernParams.w > 0.001 && styleBundle.aura.effectLevel > 0.001) &&
                        anchorCount > 0 && !spell;
    bool doPresence = details && anchorCount > 0 && (doBattleModern || (flags & 4) != 0);
    bool gatheredFeet = modernShadows && params.y > 0.0;
    bool doContact = eyeCandyParams.x > 0.001 && ground &&
                     (!gatheredFeet || (details && anchorCount > 0));
    bool localActive = (modernLighting && hasView && doPbr) || (hasShadowView && doGi && useVis);
    int localCount = localActive && !spell ? clamp(int(localCtrl.x + 0.5), 0, 3) : 0;
    bool shadePbr = doPbr && (hasSkyKey() || (modernLighting && localCtrl.x > 0.0) ||
                              hasDirectImpulse());

    float baseLuma = luma709(baseSrgb);
    float maxBase = max3(baseSrgb);
    float inkGate = stylizedInkGate(baseLuma, frameCtx.lightingBudget.actorInkThresholdLo,
                                    frameCtx.lightingBudget.actorInkThresholdHi);
    float4 matProfile = ground ? matGround : (actor ? matActor : matRaised);
    SurfacePaint paint = {fragPx, p, material.a, surfaceZ, baseLuma};

    SharedSurfaceData sd = {};
    if (covered && (doGi || doPbr))
        sd = buildSharedSurfaceData(paint, matProfile, maskToSrc, doGi, doPbr, hasView);
    float3 silhouette = float3(0.0, 0.0, 1.0);
    if (covered && actor &&
        ((shadePbr && !sd.authoredNormal) || doBattleModern || doPresence))
        silhouette = sampleSpriteSilhouetteNormal(mask, maskRect, p, 0.65, 0.52);

    float3 pbrN = sd.normal;
    if (shadePbr)
    {
        if (actor && !sd.authoredNormal)
            pbrN = safeNormalize(
                lerp(float3(0.0, 0.0, 1.0), lerp(pbrN, silhouette, 0.55), inkGate),
                float3(0.0, 0.0, 1.0));
        // Quad-uniform derivative BEFORE any non-uniform early return.
        sd.normVar = normalVariance(pbrN, sd.normVar, covered);
    }

    if (!covered)
        return outColor;

    // Reconstruct cast shadow and visibility.
    float shadow = 0.0;
    // A clear center sample can still share a penumbra with the adjacent deck texel.
    bool deck = hasShadowView && raisedSurface(material.a) && !any(material.rgb > 0.04);
    bool readShadow = deck || (ground && (params.y > 0.0 || (flags & 2) != 0));
    bool reconstruct = modernShadows && surfaceZ > 0.0 && (readShadow || useVis);
    float4 visibility = float4(1.0, 1.0, 1.0, 1.0);
    if (reconstruct)
    {
        float projected = centerGatherA;
        reconstructShadows(mask, gather, texDepth, texLightVis, maskRect, p, gatherMax, surfaceZ,
                           raisedSurface(material.a), viewParams.z, useVis, projected, visibility);
        if (readShadow)
            shadow = projected;
    }
    else if (readShadow)
    {
        shadow = evalFilteredShadow(scene, mask, gather, texDepth, srcRect, maskRect, p, baseLuma,
                                    maskToSrc, gatherMax, centerGatherA, surfaceZ, deck,
                                    modernShadows, hdrShadowParams.z, depthWetParams.y > 0.5,
                                    viewParams.w > 0.5);
    }

    bool trimPaint = localCtrl.w > 0.0 && coverage == 255 && !any(material.rgb > 0.0);
    bool isWater = hasSceneWater(frameCtx.sceneFlags) || surf.isWater;
    if (!biome && !trimPaint && shadow <= 0.0 && !doGi && !((flags & 4) != 0 && actor) && !doShafts &&
        !doContact && !useVis && eyeCandyParams.y <= 0.001 && !doPbr && !doBattleModern &&
        !doStatusAura && !isWater)
        return outColor;

    float3 baseLin = linearOut ? result.rgb : sceneLinear(baseSrgb);
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, baseLuma);

    int match = -1;
    if (anchorCount > 0 && ((actor && (doPresence || localCount > 0)) ||
                            (details && doContact)))
        match = nearestCombatant(styleBundle.combatants, anchorCount, p, surf, surfaceZ);
    float4 foot = match >= 0 ? styleBundle.combatants[match].footXY_viewZ_teamSign
                             : float4(0.0, 0.0, 0.0, 0.0);

    LightReceiver receiver;
    receiver.z = surfaceZ;
    if (actor && localCount > 0)
        receiver.z = foot.z > 0.0 ? foot.z
                                  : spriteSupportDepth(mask, texDepth, maskRect, p,
                                                       max(surf.actorHeight, 0.0));
    receiver.count = receiver.z > 0.0 ? localCount : 0;
    receiver.visibility = float4(1.0, 1.0, 1.0, 1.0);
    if (useVis)
    {
        receiver.visibility = reconstruct ? visibility : texLightVis.Load(int3(owner, 0));
        float shade = (1.0 - receiver.visibility.x) * (actor ? 0.20 * inkGate : 0.38);
        shadow = max(shadow, shade * lumaGate);
    }
    if (!hasSkyKey())
        receiver.visibility.x = 0.0;

    if (doContact)
    {
        float strength = eyeCandyParams.x * saturate(depthWetParams.w);
        bool useFootHeight = details || modernShadows;
        float contact = gatheredFeet ? 0.0
                                     : evalFootContactShadow(mask, texDepth, srcRect, maskRect, p,
                                                             baseLuma, strength, useFootHeight,
                                                             depthWetParams.y > 0.5,
                                                             viewParams.w > 0.5, viewParams.z,
                                                             isWorldMapScene(frameCtx.sceneFlags));
        if (match >= 0)
        {
            float fVis = (depthWetParams.y > 0.5 && viewParams.w > 0.5 && surfaceZ > 0.0)
                             ? floorVisibility(mask, texDepth, maskRect, p, surfaceZ, foot.xy,
                                               viewParams.z, foot.z)
                             : 1.0;
            contact = max(contact,
                          evalCombatantFootShadow(p, foot.xyz, surfaceZ, fVis, strength,
                                                  depthWetParams.y > 0.5 && viewParams.w > 0.5) *
                              lumaGate);
        }
        if (gatheredFeet)
            contact = projectedOpacity(contact, params.y * max(hdrShadowParams.y, 0.0));
        shadow = max(shadow, modernShadows ? castOpacity(contact, baseLuma) : contact);
    }

    float limit = frameCtx.lightingBudget.shadowMaxOpacity;
    shadow = clamp(shadow, 0.0, limit);
    float shadowVis = saturate(1.0 - shadow);
    float aoVis = modernLighting ? saturate(1.0 - shadow * 0.45) : 1.0;

    float trim = trimPaint ? localCtrl.w * saturate(depthWetParams.w) *
                                 smoothstep(0.035, 0.18, baseLuma) *
                                 (1.0 - smoothstep(0.70, 0.96, maxBase))
                           : 0.0;
    float3 pigment = baseLin * (1.0 - trim);
    if (worldBounce && (doPbr || (sd.authoredOrm && sd.ambient < 0.999)) && !actor && !spell &&
        !any(material.rgb > 0.0))
    {
        float absorb = surfaceAbsorption(sd, ground);
        float diffuse = lumaGate * (1.0 - smoothstep(0.74, 0.96, maxBase));
        pigment *= 1.0 - absorb * diffuse * saturate(depthWetParams.w);
    }
    if (localCtrl.z < -0.5 && trim > 0.0 && doGi)
        pigment *= 1.0 - trim * float3(1.35, 1.10, 0.42);

    // Accumulate unified cooperative lighting terms.
    float3 directKey = float3(0.0, 0.0, 0.0);
    float3 directLocal = float3(0.0, 0.0, 0.0);
    float3 specular = float3(0.0, 0.0, 0.0);
    float3 giDiffuse = float3(0.0, 0.0, 0.0);
    float3 spellAccent = float3(0.0, 0.0, 0.0);
    float metallic = 0.0;
    float fresnelVal = 0.0;
    float3 key = shadingKey(hasView);
    float3 V = float3(0.0, 0.0, 1.0);

    // 1. Radiance Cascades GI term.
    if (doGi)
    {
        float3 incident = sd.light.incident * lerp(0.55, 1.0, sd.ambient);
        float3 incomingLin = incident + sd.light.bounce * sd.ambient;
        float3 reflectance = ground ? (0.34 + 0.52 * baseLin) : (0.22 + 0.64 * baseLin);
        bool openSky = modernShadows && hasSkyKey();
        float diffuseGain = kCascadeDiffuseGain * (hasMoltenBed() ? 0.50 : (openSky ? 0.75 : 1.0));
        bool giHdr = (frameCtx.lightingBudget.budgetFlags & kBudgetFlagHdrActive) != 0u ||
                     frameCtx.lightingBudget.hdrHeadroom > 1.01;
        float3 sdrHeadroom = giHdr ? float3(1.0, 1.0, 1.0) : saturate(float3(1.0, 1.0, 1.0) - pigment);
        float3 invPigment = float3(1.0, 1.0, 1.0) / max(pigment, float3(1e-4, 1e-4, 1e-4));
        float3 giTerm = incomingLin * reflectance * sdrHeadroom * invPigment *
                        (diffuseGain * max(params.z, 0.0));
        if (receiver.count > 0 && any(receiver.visibility.yzw < 1.0))
        {
            float3 projected = incident / max(incomingLin, 1e-5);
            giTerm *= 1.0 - hiddenLampShare(p, receiver) * projected;
        }
        float giGate = (ground && lumaGate < 1.0 && surfaceZ > 0.0)
                           ? smoothstep(0.008, 0.075, baseLuma)
                           : lumaGate;
        if (actor)
            giTerm = min(giTerm, float3(0.025, 0.025, 0.025));
        giDiffuse += giTerm * giGate;
        if (worldBounce && actor && surf.actorHeight >= 0.0 && surf.actorHeight < 12.0)
            giDiffuse += evalFloorBounce(scene, mask, radiance, texDepth, srcRect, maskRect,
                                         params.x, p, surf.actorHeight, maskToSrc) *
                         invPigment * (inkGate * sd.ambient * saturate(params.z) * kCascadeDiffuseGain);
    }

    // 2. PBR & stylized shading lobes (single correlated GGX + UBO-driven stylized cel/velvet).
    if (shadePbr)
    {
        float pbrRough = sd.roughness;
        float pbrMetal = sd.metallic;
        if (!sd.authoredOrm && gainRimAo.w < 0.5)
        {
            bool wet = isWater && ground && evalBiomeWaterMask(baseSrgb, surf, frameCtx) > 0.25;
            autoClassifySurfacePbr(baseSrgb, maxBase, ground, actor, wet, details, spell, pbrRough,
                                   pbrMetal);
        }
        if (sd.extraAlpha2 > 0.0)
            pbrRough = mipRoughness(pbrRough, sd.extraAlpha2);
        if (modernLighting && depthWetParams.x > 0.01 && ground)
            pbrRough = wetRoughness(pbrRough, depthWetParams.x);
        metallic = pbrMetal;
        float alpha2 = filterGgxAlpha2(pbrRough, sd.normVar,
                                       modernLighting ? kModernMinGgxAlpha2 : kDefaultMinGgxAlpha2);
        float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseLin, pbrMetal);
        float ndv = max(dot(pbrN, V), 1e-3);
        fresnelVal = fresnelSchlick(ndv, max3(F0));
        float3 multiScatter = modernLighting ? evalGgxMultiScatterComp(ndv, pbrRough, F0)
                                             : float3(1.0, 1.0, 1.0);
        float specOcc = modernLighting ? evalSpecOcclusion(ndv, aoVis, pbrRough) : 1.0;
        if (styleBundle.style.mineralStopA.w > 0.01 &&
            (maxBase - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b)) > 0.15 || pbrMetal > 0.35))
            F0 = lerp(F0, mineralInterferenceTint(ndv, maxBase, styleBundle.style), 0.44);

        float pbrStr = max(modernParams.x, styleBundle.style.coolShadowTint.w > 0.30 ? 0.85 : 0.0);
        float pbrGate = actor ? (inkGate * lumaGate) : lumaGate;
        float3 pbrLightCol = (doGi ? (sd.light.incident + float3(0.055, 0.052, 0.048))
                                   : float3(0.11, 0.105, 0.095)) *
                             receiver.visibility.x;
        float3 ggxSpec = evalGGXSpecularCorrelated(pbrN, key, V, alpha2, F0) * pbrLightCol;
        StylizedLobeOut styLobe = evalAnisoCelAndVelvet(pbrN, key, V, F0, pbrLightCol, pbrMetal,
                                                        sd.normVar, surf, inkGate,
                                                        styleBundle.style);
        float ndlWrap = saturate(0.5 * dot(pbrN, key) + 0.5);
        float burleyMod =
            modernLighting
                ? lerp(1.0,
                       evalBurleyDiffuse(max(dot(pbrN, key), 0.0), ndv,
                                         max(dot(V, safeNormalize(key + V, V)), 0.0), pbrRough),
                       kBurleyDiffuseMix)
                : 1.0;
        float3 styleTint = stylizedPbrDiffuseTint(ndlWrap, pbrStr, max(matProfile.z, 0.72),
                                                  styleBundle.style);
        if (!actor)
        {
            pigment = lerp(pigment, pigment * styleTint * burleyMod, pbrGate * receiver.visibility.x);
            if (styleBundle.style.warmKeyTint.w > 0.001 && hasSkyKey())
                pigment = gouachePigmentBoost(pigment, maxBase, pbrGate, ndlWrap, styleBundle.style);
        }

        specular += (ggxSpec + styLobe.specularLobe) * (multiScatter * specOcc * 0.28 * pbrStr * pbrGate);

        // Local 3D lights (pre-occluded by LightVis.gba).
        for (int i = 0; modernLighting && i < receiver.count; ++i)
        {
            float4 lamp = localPosZR[i];
            float strength = receiver.visibility[i + 1] * linearRGBI[i].w;
            if (strength <= 0.0 || lamp.z <= 0.0 || lamp.w <= 0.0)
                continue;
            float3 delta = toLocalLight(p, receiver.z, lamp, viewParams);
            float falloff = 1.0 - dot(delta, delta) / (lamp.w * lamp.w);
            if (falloff <= 0.0)
                continue;
            float3 L = safeNormalize(float3(delta.xy, -delta.z), V);
            float3 lampCol = linearRGBI[i].rgb * (strength * falloff * falloff * max(params.z, 0.0));
            directLocal += lampCol * (saturate(dot(pbrN, L) * 0.75 + 0.25) * 0.45 * pbrGate);
            float3 lSpec = evalGGXSpecularCorrelated(pbrN, L, V, alpha2, F0) * multiScatter;
            specular += min(lSpec, float3(0.32, 0.32, 0.32)) * lampCol * (0.28 * pbrStr * specOcc * pbrGate);
        }

        if (receiver.count == 0 && hasDirectImpulse())
        {
            float2 dlv = directLightPos.xy - p;
            float dAtten = 1.0 - smoothstep(0.0, directLightPos.z, length(dlv));
            if (dAtten > 0.001)
            {
                float3 Ldir = safeNormalize(float3(dlv, 18.0), V);
                float3 dSpec = evalGGXSpecularCorrelated(pbrN, Ldir, V, alpha2, F0);
                specular += dSpec * directLightColor.rgb *
                            (dAtten * dAtten * min(directLightColor.w, 1.1) * 0.28 * pbrStr * pbrGate);
            }
        }
    }

    // 3. Cooperative water lighting lobes (evaluated once here; FieldEffects skips water when CompositeLighting ran).
    if (isWater && ground && !spell)
    {
        WaterLobesOut waterLobes = evalWaterLightingLobes(
            baseLin, surf, frameCtx, p, frameCtx.boatScrollUV.xy, shadowVis, eyeCandyTime.y);
        directKey += waterLobes.directKey;
        specular += waterLobes.specular;
        giDiffuse += waterLobes.giDiffuse;
        fresnelVal = max(fresnelVal, waterLobes.fresnel);
    }

    // 4. Silhouette rim, volumetric shafts, micro-relief, glass scatter, and combatant presence/auras.
    if ((flags & 4) != 0 && actor)
        directKey += evalSilhouetteRim(mask, maskRect, p, sd.light.incident, params.z) *
                     inkGate * max(gainRimAo.x, 0.0);
    if (doShafts && ground)
        spellAccent += gather.Load(int3(clamp(int2(p), int2(0, 0), gatherMax), 0)).rgb * lumaGate;
    if (eyeCandyParams.y > 0.001 && hasSkyKey())
    {
        float2 gradient = (!sd.hasNormal || sd.authoredNormal)
                              ? microReliefGradient(scene, mask, texDepth, srcRect, maskRect, paint)
                              : sd.reliefGradient;
        float relief = evalMicroReliefFactor(gradient, eyeCandyParams.y, sunDirPad.xy);
        pigment = max(pigment * (1.0 + relief * (actor ? 0.38 : 0.72) * (actor ? inkGate : lumaGate)),
                      float3(0.0, 0.0, 0.0));
    }
    if (actor && match >= 0 && doPresence)
    {
        float rimGain = (flags & 4) != 0 ? max(gainRimAo.x, 0.0) : 0.0;
        spellAccent += evalCombatantPresence(silhouette, key, foot.w, receiver.visibility.x,
                                             inkGate, rimGain, styleBundle.aura);
    }
    if (doBattleModern && abs(battleImpactPos.w) > 0.001)
    {
        float wave = evalCombatImpactWave(p, battleImpactPos, battleImpactColor, styleBundle.aura);
        spellAccent += battleImpactColor.rgb * (wave * 0.14 * lumaGate);
    }
    if (doBattleModern && depthWetParams.y > 0.5 && ground && !any(material.rgb > 0.0) &&
        lumaGate > 0.0 && surfaceZ > 0.0)
    {
        float2 anchor = battleFocusPos.z > -500.0 ? battleFocusPos.zw : battleFocusPos.xy;
        float focusZ = anchor.x > -500.0 ? sampleViewDepth(texDepth, maskRect, anchor + float2(0.0, 3.0))
                                         : 0.0;
        if (focusZ <= 0.0)
            focusZ = sampleViewDepth(texDepth, maskRect, maskRect.zw * float2(0.50, 0.54));
        spellAccent += evalArenaDepthHaze(surfaceZ, focusZ, lumaGate, styleBundle.aura);
    }
    static const int kFirstGlassBit = 3;
    int glass = (int(modernParams.y + 0.5) >> kFirstGlassBit) & 7;
    if (glass != 0 && modernLighting && doGi && !actor && !spell && surfaceZ > 0.0)
        spellAccent += glassScatter(p, surfaceZ, glass);

    // 5. Single cooperative lighting composition + unified HDR bloomExcess extraction.
    LightingBudget budget = frameCtx.lightingBudget;
    if (hasMoltenBed() && coverage == 255 && material.r > material.g)
        budget.worldAdditiveLimit = min(budget.worldAdditiveLimit, 0.012);

    float3 tailoredAuraAdd = float3(0.0, 0.0, 0.0);
    float chromaLimit = 0.0;
    if (doStatusAura && !actor)
    {
        float2 px = floor(p) + float2(0.5, 0.5);
        int2 fieldMax = max(texSize2D(auraField) - int2(1, 1), int2(0, 0));
        float4 f = auraField.Load(int3(clamp(int2(px), int2(0, 0), fieldMax), 0));
        int row = int(floor(f.w)) - 1;
        if (row >= 0 && row < anchorCount)
        {
            float bounce = saturate(frac(f.w) * 4.0);
            float gate = smoothstep(0.015, 0.14, baseLuma);
            float pathVis = 1.0;
            float zSrc = styleBundle.combatants[row].footXY_viewZ_teamSign.z;
            if (depthWetParams.y > 0.5 && surfaceZ > 0.0 && zSrc > 0.0 && surfaceZ < zSrc * 0.96)
                pathVis = 0.0;
            bool isTailored =
                (styleBundle.aura.auraFlags & (1u << (kAuraFlagTailoredRowShift + uint(row)))) !=
                0u;
            if (isTailored)
            {
                float localY = dot(baseLin, float3(0.2126, 0.7152, 0.0722));
                float darkScale = lerp(0.65, 1.0, smoothstep(0.04, 0.08, localY));
                float brightScale = lerp(1.0, 0.55, smoothstep(0.40, 0.70, localY));
                float tailGate =
                    saturate(styleBundle.aura.sceneFade) *
                    saturate(gate) * saturate(pathVis) * darkScale * brightScale;
                float remaining = max(0.0, min(styleBundle.aura.combinedAuraCap,
                                               budget.spellAccentCap - max3(spellAccent)));
                float2 foot = styleBundle.combatants[row].footXY_viewZ_teamSign.xy;
                chromaLimit = styleBundle.tailRows[row].limits.w;
                tailoredAuraAdd =
                    tailoredLobe(styleBundle.tailRows[row], px, f, styleBundle.auraMeta[row], foot,
                                 surf, tailGate, bounce, remaining);
            }
            else
            {
                spellAccent += evalOrganicAura(px, f, styleBundle.auraMeta[row],
                                               styleBundle.combatants[row], surf, budget,
                                               styleBundle.aura, spellAccent, gate, pathVis,
                                               bounce);
            }
        }
    }

    CooperativeLightOut lit = composeCooperativeLighting(
        pigment, surf, directKey, directLocal, specular, giDiffuse, aoVis, shadowVis,
        spellAccent, fresnelVal, metallic, budget);

    float3 glazeTint = lerp(float3(1.0, 1.0, 1.0), stylizedShadowGlaze(styleBundle.style), shadow);
    float3 outLin = lit.displayLinear * glazeTint;
    float3 bloomLin = lit.bloomExcess;

    // The lightweight Diorama preset may omit the later field pass.
    if (biome)
    {
        float mid = smoothstep(0.06, 0.28, baseLuma) * (1.0 - smoothstep(0.70, 0.95, baseLuma));
        outLin = lerp(outLin, applyFrameOklabGrade(outLin, frameCtx), mid);
    }

    // Self-lit actors and authored emissive panes preserve their emissive luminance.
    float hdrHeadroom = max(budget.hdrHeadroom, 1.0);
    // The final display pass handles persistent glass after the world filters.
    bool facet = surf.isGlassFacet && surf.isPersistentEmitter && !actor && !spell;
    if (worldBounce && doGi && !facet && (coverage == 254 || coverage == 241) &&
        max3(material.rgb) > 0.0)
    {
        float strength = saturate(params.z * hdrShadowParams.w) * (muted ? 0.40 : 1.0);
        float3 emitted = sceneLinear(material.rgb) * min(hdrHeadroom, 1.35) * strength;
        outLin = max(outLin, emitted);
        bloomLin = max(bloomLin, extractBloomExcess(emitted, surf, budget));
    }

    // Apply after the world shoulder and glaze. No status energy enters bloom.
    if (max3(tailoredAuraAdd) > 0.0)
    {
        float2 before = linearToOklab(outLin).yz;
        float delta = length(linearToOklab(outLin + tailoredAuraAdd).yz - before);
        float headroom = max(0.0, hdrHeadroom - max3(outLin));
        float gain = min(chromaLimit / max(delta, 1e-6), headroom / max3(tailoredAuraAdd));
        outLin += tailoredAuraAdd * saturate(gain);
    }
    if (visibleFacet || deferGlass)
    {
        // Raised glass already contains the additive planes.
        static const float kGlassReflection = 0.25;
        float gain = facetGain(baseSrgb, sceneRgb(outLin));
        if (surf.isRaisedReceiver && visibleFacet)
            gain = lerp(1.0, gain, kGlassReflection);
        outLin = sceneLinear(baseSrgb * gain);
        bloomLin = extractBloomExcess(outLin, surf, budget);
        // Keep unlit pigment for the filters. FP16 carries gain in negative alpha.
        // The shadow-only UNORM path has spare alpha on the existing bloom target.
        if (deferGlass && shadowPlane)
        {
            outColor.bloomExcess = float4(bloomLin, saturate(gain));
            return outColor;
        }
        if (deferGlass)
        {
            result.a = kLinearGlassSample * gain;
            outLin = result.rgb;
        }
    }
    outColor.bloomExcess = float4(bloomLin, 1.0);
    if (linearOut)
    {
        outColor.displayColor = float4(outLin, result.a);
        return outColor;
    }
    if (shadow <= 0.0 && all(abs(outLin - baseLin) < 1e-6))
        return outColor;
    bool hdrActive = (budget.budgetFlags & kBudgetFlagHdrActive) != 0u || hdrHeadroom > 1.01;
    float3 outSrgb = hdrActive ? pow(max(outLin, float3(0.0, 0.0, 0.0)),
                                     float3(1.0 / 2.2, 1.0 / 2.2, 1.0 / 2.2))
                               : linearToSrgb(outLin);
    outColor.displayColor = float4(
        abs(outLin.r - baseLin.r) > 1e-6 ? outSrgb.r : baseSrgb.r,
        abs(outLin.g - baseLin.g) > 1e-6 ? outSrgb.g : baseSrgb.g,
        abs(outLin.b - baseLin.b) > 1e-6 ? outSrgb.b : baseSrgb.b,
        result.a);
    return outColor;
}
