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
[[vk::binding(6, 2)]] Sampler2D texLightVis;

struct CombatantAnchor
{
    float4 anchorPos;              // mask position, kind, status strength
    float4 anchorCol;              // linear pigment, beam strength
    float4 footXY_viewZ_teamSign;  // projected feet, positive view Z, team
};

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
    float4 modernParams;       // PBR, scene flags, three glass bits and molten bed, battle effects, status aura
    float4 battleFocusPos;     // xy=active_actor(mask), zw=target_actor(mask), <-500 unset
    float4 battleImpactPos;    // xy=pos(mask), z=radius, w=signed_progress (neg=shockwave)
    float4 battleImpactColor;  // rgb=linear color, w=intensity
    float4 directLightPos;     // xy=pos(mask), z=radius, w=spell surface glow
    float4 directLightColor;   // rgb=linear color, w=strength
    CombatantAnchor combatants[6];
    float4 expModeParams;      // x=exp_pbr, y=exp_shadow, z=exp_spell_aura, w=retail_elem_hint
    float4 styleControlParams; // x=anchor count, y=battle_role_mode, z=split_theta, w=split_proj
    float4 viewParams;         // mask-local principal point, focal pixels, valid depth
    float4 keyDirRadius;       // view direction toward the key, angular radius
    float4 localCtrl;          // local count, valid visibility, map (+1) or gallery (-1), scenery trim
    float4 localPosZR[3];      // mask x/y, positive view Z, projected range
    float4 linearRGBI[3];      // linear RGB and intensity, same order as LightVis.gba
};

static const int kMoltenBed = 1 << 6;
static const float kCascadeDiffuseGain = 0.70;
static const float kDepthGiNormalFloor = 0.45;
static const float kWorldAdditiveLimit = 0.30;
static const float kBattleAdditiveLimit = 0.11;
static const float kBattleGiCeiling = 0.10;
static const float kIndoorGiCeiling = 0.38;
static const float kOutdoorGiCeiling = 0.22;
static const float kBurleyDiffuseMix = 0.35;
static const float kPaperShoulder = 0.72;
static const float kCavityAbsorption = 0.30;
static const float kWetStoneAbsorption = 0.16;
static const float kMultiBounceShadowMix = 0.18;

bool hasDioramaDetails()
{
    return (int(modernParams.y + 0.5) & kLightFlagDiorama) != 0;
}

bool hasModernShadows()
{
    return (int(modernParams.y + 0.5) & kLightFlagModernShadowMask) != 0;
}

bool hasMoltenBed()
{
    return (int(modernParams.y + 0.5) & kMoltenBed) != 0;
}

bool hasModernLighting()
{
    return (int(modernParams.y + 0.5) & kLightFlagWorldLightsMask) != 0;
}

#include "light_surface.slang"
#include "depth_normals.slang"
#include "radiance_gi.slang"
#include "battle_aura_fx.slang"

// Normal and ORM companions are independent. In Diorama, a missing map
// leaves the other map and the corresponding procedural fallback intact.
bool2 sampleAuthoredMaterial(float2 p, inout float3 outN, inout float outRough, inout float outMetal,
                             inout float ambient)
{
    if (sunDirPad.z <= 0.5)
        return bool2(false, false);
    float2 matSz = float2(texSize2D(texMaterial));
    float2 mp = maskRect.xy + clamp(p, float2(0.0, 0.0),
                                    max(maskRect.zw - float2(1.0, 1.0), float2(0.0, 0.0)));
    // The logical pixel centre already includes a half texel. Packed channels
    // must use the exact same coverage sample as the albedo.
    bool details = hasDioramaDetails();
    float4 matTex = texMaterial.Load(int3(clamp(int2(mp), 0, int2(matSz) - 1), 0));
    if (matTex.a <= 0.0)
        return bool2(false, false);
    bool hasNormal = !details || any(matTex.xy > 0.0);
    if (hasNormal)
    {
        float2 nxy = matTex.xy * 2.0 - 1.0;
        outN = safeNormalize(float3(nxy, sqrt(max(1.0 - dot(nxy, nxy), 0.05))), float3(0.0, 0.0, 1.0));
    }
    if (details && matTex.a < 2.0 / 255.0)
        return bool2(hasNormal, false);
    if (matTex.a < 0.5)
    {
        uint2 bytes = uint2(round(matTex.ba * 255.0));
        uint orm = bytes.x | (bytes.y << 8u);
        ambient = hasDioramaDetails() ? saturate((float(orm >> 10u) - 1.0) / 30.0) : 1.0;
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

struct SharedSurfaceData
{
    float3 normal;
    float roughness;
    float metallic;
    float ambient;
    float normVar;
    bool authoredNormal;
    bool authoredOrm;
    bool hasNormal;
    float2 reliefGradient;
    ProbeLight light;
};

SharedSurfaceData buildSharedSurfaceData(SurfacePaint paint, float4 matProfile, float2 maskToSrc,
                                         bool doGi, bool doPbr, bool hasView, int expPbr)
{
    float2 p = paint.position;
    float surfaceZ = paint.depth;
    SharedSurfaceData d;
    d.normal = float3(0.0, 0.0, 1.0);
    d.roughness = clamp(matProfile.x, 0.05, 1.0);
    d.metallic = clamp(matProfile.y, 0.0, 1.0);
    d.normVar = 0.0;
    d.reliefGradient = 0.0;
    d.ambient = 1.0;
    bool2 authored = sampleAuthoredMaterial(p, d.normal, d.roughness, d.metallic, d.ambient);
    d.authoredNormal = authored.x;
    d.authoredOrm = authored.y;
    d.hasNormal = d.authoredNormal;
    d.light = {};
    if (doGi)
        d.light = lightAt(p, paint.tag, surfaceZ, maskToSrc, paint.tag >= kGroundCoverage);
    if (!d.authoredNormal && (matProfile.z > 0.001 || doPbr))
    {
        d.normal = synthesizeScharrNormal(paint, doPbr ? 0.48 : 0.45,
                                          d.normVar, d.reliefGradient);
        if (doPbr && (expPbr == 2 || expPbr == 3))
            d.normal = safeNormalize(
                lerp(d.normal, synthesizeWideMacroNormal(paint), 0.35),
                float3(0.0, 0.0, 1.0));
        d.hasNormal = true;
    }
    if (surfaceZ > 0.0 && (d.hasNormal || (hasModernLighting() && doGi)) &&
        (!d.authoredNormal || hasView))
    {
        float2 principal = hasView ? viewParams.xy : maskRect.zw * 0.5;
        float focal = hasView ? viewParams.z : depthWetParams.z;
        float3 n = reconstructDepthNormal(p, surfaceZ, focal, principal, hasView);
        if (d.authoredNormal)
        {
            // Reorient tangent detail around the plane of the receiving wall
            // or stair. A neutral normal must reproduce the depth normal.
            float3 axis = n + float3(0.0, 0.0, 1.0);
            float3 detail = float3(-d.normal.xy, d.normal.z);
            if (axis.z > 0.001)
                d.normal = axis * (dot(axis, detail) / axis.z) - detail;
        }
        else if (d.hasNormal)
            d.normal = safeNormalize(lerp(d.normal, n, 0.66), float3(0.0, 0.0, 1.0));
        else
        {
            d.normal = n;
            d.hasNormal = true;
        }
    }
    return d;
}

// Painted ambient light survives even without a cascade input. Only the
// diffuse underpaint darkens in cavities and porous wet ground. Direct
// reflections and emissive paint keep their own exposure.
float surfaceAbsorption(SharedSurfaceData sd, bool ground)
{
    float cavity = kCavityAbsorption * (1.0 - sd.ambient);
    float rain = ground ? smoothstep(0.22, 1.0, depthWetParams.x) : 0.0;
    float pores = sd.roughness * sd.roughness * (1.0 - sd.metallic);
    return cavity + (1.0 - cavity) * kWetStoneAbsorption * rain * pores;
}

// Compress only the added light above paper white's shoulder. One gain
// retains the hue of a lantern and cannot darken an already bright wall.
float3 rollPaperHighlights(float3 pigment, float3 lit)
{
    float paint = max3(pigment);
    float peak = max3(lit);
    float start = max(kPaperShoulder, paint);
    if (peak <= start)
        return lit;
    float over = peak - start;
    float roll = over * over / max((1.0 - start + over) * (peak - paint), 1e-6);
    return lit - max(lit - pigment, 0.0) * roll;
}

// A zero view direction represents a ceiling. Local and reflected light
// still use the authored surface response beneath it.
bool hasSkyKey()
{
    return !hasModernShadows() || any(keyDirRadius.xyz != 0.0);
}

struct LightReceiver
{
    float4 visibility;
    float z;
    int count;
};

// Integrate a finite cloud of illuminated dust up to the nearest visible
// surface. A foreground beam cuts the path short, even beside the glass.
float3 glassScatter(float2 p, float z, int glass)
{
    float3 light = 0.0;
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
        // The near corner of the cage may be closer than the optical centre.
        // A foreground wall in front of the entire cage hides its corona.
        static const float kFrameDepth = 0.012;
        float front = sampleViewDepth(lamp.xy);
        float open = front > 0.0 ? smoothstep(1.0 - 2.0 * kFrameDepth, 1.0 - kFrameDepth,
                                             front / lamp.z) : 1.0;
        float r2 = d2 / (radius * radius);
        float span = radius * sqrt(1.0 - r2);
        float path = (z / lamp.z - 1.0) * viewParams.z;
        float transmission = smoothstep(-span, span, path);
        float amount = transmission * (1.0 - r2) * (1.0 - r2) / (1.0 + 14.0 * r2);
        light += linearRGBI[i].rgb * (linearRGBI[i].w * amount * open);
    }
    return light * (0.12 * max(params.z, 0.0));
}

// A cascade probe mixes the projected fixtures with untracked and reflected light.
// Reserve one share for that indirect field. A blocked lamp can remove only its
// own incident colour, leaving other lamps, bounce and authored emission intact.
float3 hiddenLampShare(float2 p, LightReceiver receiver)
{
    float3 total = 1.0;
    float3 hidden = 0.0;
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

float3 evalRadianceGiPass(float2 p, float3 baseLin, float3 litLin, YoshikawaSurfaceInfo surf,
                          float4 matProfile, SharedSurfaceData sd, float2 maskToSrc,
                          float lumaGate, float hdrHeadroom, bool hdrActive,
                          int flags, float surfaceZ, LightReceiver receiver)
{
    float3 incident = sd.light.incident * lerp(0.55, 1.0, sd.ambient);
    float3 incomingLin = incident + sd.light.bounce * sd.ambient;
    float3 reflectance = surf.isGround ? 0.34 + 0.52 * baseLin : 0.22 + 0.64 * baseLin;
    // The diffuse return shares its gain with the floor under a sprite.
    // Wet highlights and specular reflections retain the incident energy.
    bool openSky = hasModernShadows() && hasSkyKey();
    float diffuseGain = kCascadeDiffuseGain * (hasMoltenBed() ? 0.50 : (openSky ? 0.75 : 1.0));
    float3 rawLight = incomingLin * reflectance * (diffuseGain * max(params.z, 0.0));
    float normalStrength =
        sd.authoredNormal ? max(matProfile.z, 0.85)
                          : (hasModernLighting() && surfaceZ > 0.0
                                 ? max(matProfile.z, kDepthGiNormalFloor)
                                 : matProfile.z);
    float specStrength = matProfile.w;
    float roughness = sd.roughness;
    float metallic = sd.metallic;
    float3 surfNormal = sd.normal;
    float wetness = clamp(depthWetParams.x, 0.0, 1.0);
    if (wetness > 0.01 && surf.isGround)
    {
        roughness = wetRoughness(roughness, wetness);
        specStrength = max(specStrength, 0.34 * wetness);
        float fresnel = fresnelSchlick(max(surfNormal.z, 0.0), 0.04);
        rawLight +=
            float3(0.18, 0.24, 0.34) * fresnel * wetness * (0.07 + 0.22 * max3(incomingLin));
    }
    if (sd.hasNormal && (normalStrength > 0.001 || specStrength > 0.001))
    {
        static const float kDirectionalGain = 72.0;
        float2 sky = hasSkyKey() ? sunDirPad.xy : float2(0.0, 0.0);
        float3 L = normalize(float3(sd.light.gradient * kDirectionalGain + sky, 0.72));
        float diffMod = lerp(1.0, clamp(0.55 + 0.65 * max(dot(surfNormal, L), 0.0), 0.35, 1.35),
                             clamp(normalStrength, 0.0, 2.0) * 0.65);
        rawLight *= diffMod;
        if (specStrength > 0.001)
        {
            float3 H = normalize(L + float3(0.0, 0.0, 1.0));
            float shininess = lerp(4.0, 64.0, (1.0 - roughness) * (1.0 - roughness));
            // Flat irradiance has no preferred specular direction.
            static const float kSpecularContrast = 0.10;
            float directionality = saturate(length(sd.light.gradient) /
                                            max(kSpecularContrast * max3(incident), 1e-5));
            float spec = pow(max(dot(surfNormal, H), 0.0), shininess) * specStrength * directionality *
                         (1.0 - roughness * 0.75);
            rawLight += incomingLin * lerp(float3(1.0, 1.0, 1.0), baseLin, metallic) * spec * 0.35;
        }
    }
    float peak = max3(rawLight);
    if (surf.isGround && lumaGate < 1.0 && surfaceZ > 0.0)
        lumaGate = smoothstep(0.008, 0.075, surf.luma);
    float baseCeiling =
        (flags & 16) != 0 ? kBattleGiCeiling
                          : (hasModernLighting() && !hasSkyKey() ? kIndoorGiCeiling
                                                                 : kOutdoorGiCeiling);
    float ceiling = baseCeiling * (hdrActive ? hdrHeadroom : 1.0);
    float3 exposure = rawLight * ((peak * ceiling) / max((peak + ceiling) * peak, 1e-5));
    if (receiver.count > 0 && any(receiver.visibility.yzw < 1.0))
    {
        // Keep the same highlight knee for the open channels as on the unshadowed pixel.
        float3 projected = incident / max(incomingLin, 1e-5);
        exposure *= 1.0 - hiddenLampShare(p, receiver) * projected;
    }
    // Diffuse return is reflected through the painted dye. Leave room
    // for the local floor under the same combined highlight limit.
    if (surf.isSprite)
    {
        static const float kDiffuseShare = 0.025;
        exposure = min(exposure, baseLin * kDiffuseShare);
    }
    if (hasModernLighting() && surf.isSprite && surf.spriteHeight < 12.0 && surf.applicable)
        exposure += floorBounce(p, surf.spriteHeight, maskToSrc) *
                    surf.inkGate * sd.ambient * saturate(params.z) * kCascadeDiffuseGain;
    return hdrActive ? min(litLin + exposure * lumaGate, float3(hdrHeadroom, hdrHeadroom, hdrHeadroom))
                     : litLin + (1.0 - litLin) * exposure * lumaGate;
}

float3 shadingKey(bool hasView)
{
    float3 key = hasView ? float3(keyDirRadius.xy, -keyDirRadius.z) : float3(0.0, 0.0, 0.0);
    return safeNormalize(key, normalize(float3(sunDirPad.xy, 0.74)));
}

// Each projected source owns its own visibility. The key can go behind a wall
// without turning off a lantern on the camera side of that wall.
float3 localLighting(float2 p, LightReceiver receiver, float3 diffuse, float3 n, float alpha2,
                     float3 f0, float specular, float3 edgeNormal, float3 multiScatter,
                     float specOcc, bool modern)
{
    float3 light = 0.0;
    for (int i = 0; i < receiver.count; ++i)
    {
        float4 lamp = localPosZR[i];
        float strength = receiver.visibility[i + 1] * linearRGBI[i].w;
        if (strength <= 0.0 || lamp.z <= 0.0 || lamp.w <= 0.0)
            continue;
        float3 delta = toLocalLight(p, receiver.z, lamp, viewParams);
        float falloff = 1.0 - dot(delta, delta) / (lamp.w * lamp.w);
        if (falloff <= 0.0)
            continue;
        float3 V = float3(0.0, 0.0, 1.0);
        float3 L = safeNormalize(float3(delta.xy, -delta.z), V);
        float3 response = diffuse * saturate(dot(n, L) * 0.75 + 0.25);
        float3 specTerm = modern ? evalGGXSpecularCorrelated(n, L, V, alpha2, f0) * multiScatter
                                 : evalGGXSpecular(n, L, V, alpha2, f0);
        response += min(specTerm, 0.32) * (0.28 * specular * specOcc);
        // The gallery lamps light only the outward-facing contour.
        // Visibility is shared with the floor shadow, even at grazing angles.
        if (localCtrl.z < -0.5)
            response += 0.13 * saturate(dot(edgeNormal.xy, L.xy)) * (1.0 - edgeNormal.z);
        light += response * linearRGBI[i].rgb * (strength * falloff * falloff);
    }
    return light * max(params.z, 0.0);
}

bool hasDirectImpulse()
{
    return directLightColor.w > 0.005 && directLightPos.z > 4.0;
}

float3 evalPbrShadingPass(float2 p, float3 baseSrgb, float3 baseLin, float3 litLin,
                          YoshikawaSurfaceInfo surf, float4 pbrProfile, SharedSurfaceData sd,
                          float lumaGate, bool doGi, bool isWater, int expPbr, float3 silhouette,
                          float3 Lkey, LightReceiver receiver, float3 pbrN, float aoVis)
{
    bool modern = hasModernLighting();
    float pbrRough = sd.roughness;
    float pbrMetal = sd.metallic;
    float pbrNormStr = max(pbrProfile.z, 0.72);
    if (!sd.authoredOrm && gainRimAo.w < 0.5)
    {
        bool details = hasDioramaDetails();
        bool wet = isWater && (!details || (surf.isGround && !surf.isLuminousSpell &&
                                            evalWaterMask(baseSrgb) > 0.25));
        autoClassifySurfacePbr(baseSrgb, surf.maxBase, surf.isGround, surf.isSprite, wet, details,
                               surf.isLuminousSpell, pbrRough, pbrMetal);
    }
    if (modern && depthWetParams.x > 0.01 && surf.isGround)
        pbrRough = wetRoughness(pbrRough, depthWetParams.x);
    float alpha2 = filterGgxAlpha2(pbrRough, sd.normVar,
                                   modern ? kModernMinGgxAlpha2 : kDefaultMinGgxAlpha2);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseLin, pbrMetal);
    float3 V = float3(0.0, 0.0, 1.0);
    float ndv = max(dot(pbrN, V), 1e-3);
    float3 multiScatter = modern ? evalGgxMultiScatterComp(ndv, pbrRough, F0) : float3(1.0, 1.0, 1.0);
    float specOcc = modern ? evalSpecOcclusion(ndv, aoVis, pbrRough) : 1.0;
    if ((expPbr == 2 || expPbr == 3) && (surf.chroma > 0.15 || pbrMetal > 0.35))
        F0 = lerp(F0, yoshikawaChrysmInterference(max(dot(pbrN, V), 0.0), surf.maxBase), 0.44);
    float3 pbrLightCol = doGi ? (sd.light.incident + float3(0.055, 0.052, 0.048))
                              : float3(0.11, 0.105, 0.095);
    pbrLightCol *= receiver.visibility.x;
    float3 pbrSpec = (modern ? evalGGXSpecularCorrelated(pbrN, Lkey, V, alpha2, F0)
                             : evalGGXSpecular(pbrN, Lkey, V, alpha2, F0)) *
                     pbrLightCol;
    float pbrStr = max(modernParams.x, expPbr > 0 ? 0.85 : 0.0);
    if (expPbr == 1 || expPbr == 3)
        pbrSpec += yoshikawaAnisoCelAndVelvet(pbrN, Lkey, V, F0, pbrLightCol, pbrMetal,
                                              surf.isSprite, surf.inkGate);
    float ndlWrap = clamp(0.5 * dot(pbrN, Lkey) + 0.5, 0.0, 1.0);
    float pbrStyleMix = expPbr > 0 ? 1.0 : 0.0;
    float3 hemiHarmony = lerp(float3(0.92, 0.96, 1.04), float3(1.03, 1.00, 0.96), ndlWrap);
    float burleyMod =
        modern ? lerp(1.0,
                      evalBurleyDiffuse(max(dot(pbrN, Lkey), 0.0), max(dot(pbrN, V), 0.0),
                                        max(dot(V, safeNormalize(Lkey + V, V)), 0.0), pbrRough),
                      kBurleyDiffuseMix)
               : 1.0;
    float3 neutralDiff = lerp(float3(1.0, 1.0, 1.0),
                              hemiHarmony * lerp(0.90, 1.08, ndlWrap) * burleyMod,
                              clamp(pbrStr * 0.45, 0.0, 0.75) * clamp(pbrNormStr, 0.0, 1.2));
    // A broad sky should not repaint the sunlit side of a field.
    if (modern && hasSkyKey())
        neutralDiff = lerp(float3(1.0), neutralDiff, 0.60);
    float3 pbrDiffTint = lerp(neutralDiff, yoshikawaPbrDiffuseTint(ndlWrap, pbrStr, pbrNormStr),
                              clamp(pbrStyleMix, 0.0, 1.0));
    if (receiver.count == 0 && hasDirectImpulse())
    {
        float2 dlv = directLightPos.xy - p;
        float dAtten = 1.0 - smoothstep(0.0, directLightPos.z, length(dlv));
        if (dAtten > 0.001)
        {
            float3 Ldir = safeNormalize(float3(dlv, 18.0), V);
            float3 dSpec = modern ? evalGGXSpecularCorrelated(pbrN, Ldir, V, alpha2, F0)
                                  : evalGGXSpecular(pbrN, Ldir, V, alpha2, F0);
            pbrSpec += dSpec * directLightColor.rgb * (dAtten * dAtten * min(directLightColor.w, 1.1));
        }
    }
    pbrSpec *= multiScatter * specOcc;
    float pbrGate = surf.isSprite ? (surf.inkGate * lumaGate) : lumaGate;
    float3 shadedPbr = litLin * lerp(float3(1.0, 1.0, 1.0), pbrDiffTint,
                                      pbrGate * receiver.visibility.x);
    if (pbrStyleMix > 0.001 && hasSkyKey())
        shadedPbr = yoshikawaGouachePigmentBoost(
            shadedPbr, surf.maxBase, pbrGate, ndlWrap,
            0.045 * min(pbrStr, 1.25) * clamp(pbrStyleMix, 0.0, 1.0));
    if (receiver.count > 0 && pbrGate > 0.0)
    {
        // A visible mounted lamp also illuminates the face of its support.
        // Only a shadow-tested surface can receive this direct pool alongside GI.
        static const float kLampDiffuse = 0.32;
        static const float kMountDiffuse = 0.65;
        static const float kMountReflectance = 0.065;
        bool mount = modern && localCtrl.y > 0.5 && !surf.isSprite && !surf.isLuminousSpell;
        float diffuseGain = doGi ? (mount ? kMountDiffuse : 0.0) : kLampDiffuse;
        float3 pigment = doGi && mount ? max(baseLin, kMountReflectance) : baseLin;
        float3 diffuse = pigment * ((1.0 - pbrMetal) * diffuseGain);
        shadedPbr += localLighting(p, receiver, diffuse, pbrN, alpha2, F0, pbrStr, silhouette,
                                   multiScatter, specOcc, modern) *
                     pbrGate;
    }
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
    float4 result = scene.Load(int3(fragPx, 0));
    float3 baseSrgb = result.rgb;
    bool linearOut = sunDirPad.w > 0.5;
    if (linearOut)
        result.rgb = sceneLinear(baseSrgb);
    float4 material = visibleSurface(p, result.a);

    int2 gatherSize = texSize2D(gather);
    int2 gatherMax = max(gatherSize - int2(1, 1), int2(0, 0));
    bool modernShadows = hasModernShadows();
    int2 owner = clamp(int2(modernShadows ? receiverPosition(p) : p), 0, gatherMax);
    float centerGatherA = gather.Load(int3(owner, 0)).a;
    bool covered = material.a >= 0.1 && centerGatherA <= 0.9;

    int flags = int(params.w);
    bool isWater = eyeCandyTime.y > 0.5;
    YoshikawaSurfaceInfo surf = classifyYoshikawaSurface(material, baseSrgb, isWater);
    bool actor = surf.isSprite;
    int coverage = int(material.a * 255.0 + 0.5);
    bool spell = coverage == 253;
    bool ground = surf.isGround && !spell;
    // A probe on a logical boundary must read the same texel as its owner.
    // Approximate division can round an exact integer ratio down by one ULP.
    float2 scale = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float2 whole = round(scale);
    float2 maskToSrc = select(whole * maskRect.zw == srcRect.zw, whole, scale);

    float surfaceZ = covered && depthWetParams.y > 0.5 && !actor && !spell ? sampleViewDepth(p) : 0.0;
    bool isBattle = (flags & 16) != 0 || eyeCandyTime.z > 0.5;
    bool muted = eyeCandyTime.w >= 0.5;
    int expPbr = int(expModeParams.x + 0.5);
    int expShadow = int(expModeParams.y + 0.5);
    int expSpellAura = int(expModeParams.z + 0.5);
    int retailElem = int(expModeParams.w + 0.5);
    int anchorCount = isBattle ? clamp(int(styleControlParams.x + 0.5), 0, 6) : 0;
    bool details = hasDioramaDetails();
    bool modernLighting = hasModernLighting();
    bool hasView =
        (details || modernLighting) && viewParams.w > 0.5 && viewParams.z > 0.0 &&
        depthWetParams.y > 0.5;
    bool hasShadowView =
        modernShadows && viewParams.w > 0.5 && viewParams.z > 0.0 && depthWetParams.y > 0.5;
    bool useVis = hasShadowView && localCtrl.y > 0.5 && !spell;
    bool doGi = params.x > 0.0;
    bool doShafts = (expShadow == 2 || expShadow == 3) && !muted &&
                    (!details || (doGi && ground && !surf.isLuminousSpell));
    bool doPbr = modernParams.x > 0.001 || expPbr > 0;
    bool doBattleModern = modernParams.z > 0.001 && isBattle;
    bool doStatusAura = (modernParams.w > 0.001 || expSpellAura >= 2) && anchorCount > 0 && !spell;
    bool doPresence = details && anchorCount > 0 && (doBattleModern || (flags & 4) != 0);
    // LightAo already carries modern contact. Only the continuous battle
    // anchors can add a second footprint without restamping the 1x mask.
    bool gatheredFeet = modernShadows && params.y > 0.0;
    bool doContact = eyeCandyParams.x > 0.001 && ground &&
                     (!gatheredFeet || (details && anchorCount > 0));
    bool localActive = (hasView && doPbr) || (hasShadowView && doGi && useVis);
    int localCount = localActive && !spell ? clamp(int(localCtrl.x + 0.5), 0, 3) : 0;
    bool shadePbr = doPbr && (hasSkyKey() || localCtrl.x > 0.0 || hasDirectImpulse());
    float4 matProfile = surf.isGround ? matGround : (surf.isSprite ? matActor : matRaised);
    SurfacePaint paint = {fragPx, p, material.a, surfaceZ, surf.luma};
    SharedSurfaceData sd = {};
    if (covered && (doGi || doPbr))
        sd = buildSharedSurfaceData(paint, matProfile, maskToSrc, doGi, doPbr, hasView, expPbr);
    float3 silhouette = float3(0.0, 0.0, 1.0);
    if (covered && actor &&
        ((shadePbr && !sd.authoredNormal) || doBattleModern || doStatusAura || doPresence))
        silhouette = sampleSpriteSilhouetteNormal(p, 0.65, 0.52);
    float3 pbrN = sd.normal;
    if (shadePbr)
    {
        if (actor && !sd.authoredNormal)
            pbrN = safeNormalize(lerp(float3(0.0, 0.0, 1.0), lerp(pbrN, silhouette, 0.55), surf.inkGate),
                                 float3(0.0, 0.0, 1.0));
        // Only uniform light controls may skip the derivative. Masked pixels
        // supply their coverage before leaving the quad.
        sd.normVar = normalVariance(pbrN, sd.normVar, covered);
    }
    if (!covered)
        return result;

    float shadow = 0.0;
    bool deck = modernShadows && raisedSurface(material.a) && centerGatherA > 0.0;
    bool readShadow = deck || (ground && (params.y > 0.0 || (flags & 2) != 0 || expModeParams.y > 0.5));
    bool reconstruct = modernShadows && surfaceZ > 0.0 && (readShadow || useVis);
    float4 visibility = 1.0;
    if (reconstruct)
    {
        float projected = centerGatherA;
        reconstructShadows(p, gatherMax, surfaceZ, raisedSurface(material.a), useVis,
                           projected, visibility);
        if (readShadow)
            shadow = projected;
    }
    else if (readShadow)
        shadow = filteredShadow(p, surf.luma, maskToSrc, gatherMax, centerGatherA, surfaceZ, deck);

    bool trimPaint = localCtrl.w > 0.0 && coverage == 255 && !any(material.rgb > 0.0);
    if (!trimPaint && shadow <= 0.0 && !doGi && !((flags & 4) != 0 && actor) && !doShafts &&
        !doContact && !useVis && eyeCandyParams.y <= 0.001 &&
        !doPbr &&
        expShadow == 0 && !doBattleModern && !doStatusAura && expSpellAura == 0)
        return result;

    bool motion = eyeCandyParams.z > 0.5 && !muted;
    bool refract = doBattleModern && motion && !actor && abs(battleImpactPos.w) > 0.001;
    float impactCrest = refract ? evalBattleImpactRefraction(p, maskToSrc, invSceneSize, baseSrgb)
                                : 0.0;
    float hdrHeadroom = max(hdrShadowParams.x, 1.0);
    bool hdrActive = hdrHeadroom > 1.01;
    float3 baseLin = (linearOut && !refract) ? result.rgb : sceneLinear(baseSrgb);
    float lumaGate = smoothstep(0.025, actor ? 0.21 : 0.15, surf.luma);
    int match = -1;
    if (anchorCount > 0 && ((actor && (doPresence || doStatusAura || localCount > 0)) ||
                            (details && doContact)))
        match = nearestCombatant(p, surf.spriteHeight, surfaceZ, anchorCount, actor);
    float4 foot = 0.0;
    if (match >= 0)
        foot = combatants[match].footXY_viewZ_teamSign;
    LightReceiver receiver;
    receiver.z = surfaceZ;
    if (actor && localCount > 0)
        receiver.z = foot.z > 0.0 ? foot.z : spriteSupportDepth(p, surf.spriteHeight);
    receiver.count = receiver.z > 0.0 ? localCount : 0;
    receiver.visibility = 1.0;
    if (useVis)
    {
        if (reconstruct)
            receiver.visibility = visibility;
        else
        {
            receiver.visibility = texLightVis.Load(int3(owner, 0));
        }
        float shade = (1.0 - receiver.visibility.x) * (actor ? 0.20 * surf.inkGate : 0.38);
        shadow = max(shadow, shade * lumaGate);
    }
    if (!hasSkyKey())
        receiver.visibility.x = 0.0;
    if (doContact)
    {
        float strength = eyeCandyParams.x * saturate(depthWetParams.w);
        if (!modernShadows && details && params.y > 0.0)
            strength *= params.y * max(hdrShadowParams.y, 0.0);
        float contact = gatheredFeet ? 0.0 : evalFootContactShadow(p, surf.luma, strength);
        if (match >= 0)
            contact = max(contact, combatantFootShadow(p, foot.xyz, surfaceZ, strength) * lumaGate);
        if (gatheredFeet)
            contact = projectedOpacity(contact, params.y * max(hdrShadowParams.y, 0.0));
        shadow = max(shadow, modernShadows ? castOpacity(contact, surf.luma) : contact);
    }
    float limit = modernShadows ? (isBattle ? 0.74 : kMaxProjectedOpacity) : (isBattle ? 0.45 : 0.58);
    shadow = clamp(shadow, 0.0, limit);
    // Keep ink, paper white, authored emission and sprite palettes intact.
    // The trim affects reflected scene paint, never the incoming lamp energy.
    float trim = trimPaint ? localCtrl.w * saturate(depthWetParams.w) *
                                smoothstep(0.035, 0.18, surf.luma) *
                                (1.0 - smoothstep(0.70, 0.96, surf.maxBase))
                          : 0.0;
    float3 pigment = baseLin * (1.0 - trim);
    if (modernLighting && doPbr && !actor && !spell && !any(material.rgb > 0.0))
    {
        float absorb = surfaceAbsorption(sd, ground);
        float diffuse = lumaGate * (1.0 - smoothstep(0.74, 0.96, surf.maxBase));
        pigment *= 1.0 - absorb * diffuse * saturate(depthWetParams.w);
    }
    // Cool the gallery stone in shade, leaving the glass, sprites and
    // display white alone. Full scenery brightness restores the native paint.
    if (localCtrl.z < -0.5 && trim > 0.0 && doGi)
        pigment *= 1.0 - trim * float3(1.35, 1.10, 0.42);
    float3 litLin = pigment;
    bool edge = silhouette.z < 0.99;
    float3 key = shadingKey(hasView);

    if (doGi)
        litLin = evalRadianceGiPass(p, baseLin, litLin, surf, matProfile, sd, maskToSrc,
                                    lumaGate, hdrHeadroom, hdrActive, flags, surfaceZ, receiver);
    if (hdrActive && any(material.rgb > float3(0.02, 0.02, 0.02)))
        litLin = min(litLin + srgbToLinear(material.rgb) * windowTransmission(material) *
                                  max(hdrShadowParams.w, 0.0) *
                                  (hdrHeadroom - 1.0) * 0.45 * smoothstep(0.25, 0.80, surf.maxBase),
                     float3(hdrHeadroom, hdrHeadroom, hdrHeadroom));
    if ((flags & 4) != 0 && actor)
        litLin += max(1.0 - litLin / hdrHeadroom, float3(0.0, 0.0, 0.0)) *
                  rim(p, sd.light.incident) *
                  surf.inkGate * max(gainRimAo.x, 0.0);
    if (doShafts && ground)
        litLin += max(1.0 - litLin / hdrHeadroom, float3(0.0, 0.0, 0.0)) *
                  gather.Load(int3(clamp(int2(p), int2(0, 0), gatherMax), 0)).rgb *
                  lumaGate;
    if (eyeCandyParams.y > 0.001 && hasSkyKey())
    {
        float2 gradient = sd.reliefGradient;
        if (!sd.hasNormal || sd.authoredNormal)
            gradient = microReliefGradient(paint);
        float relief = evalMicroReliefFactor(gradient, eyeCandyParams.y, sunDirPad.xy);
        litLin = max(
            litLin * (1.0 + relief * (actor ? 0.38 : 0.72) * (actor ? surf.inkGate : lumaGate)),
            float3(0.0, 0.0, 0.0));
    }
    if (doGi && eyeCandyParams.w > 0.001 && !muted)
    {
        float3 sRad = sd.light.incident;
        float glow = smoothstep(0.10, 0.58, max3(sRad)) * (isBattle ? 0.18 : 0.11) * eyeCandyParams.w;
        litLin += (1.0 - min(litLin, float3(0.95, 0.95, 0.95))) * sRad * glow * lumaGate;
    }
    if (shadePbr)
        litLin = evalPbrShadingPass(p, baseSrgb, baseLin, litLin, surf, matProfile, sd, lumaGate,
                                    doGi, isWater, expPbr, silhouette, key, receiver, pbrN,
                                    modernLighting ? saturate(1.0 - shadow) : 1.0);
    if (actor && match >= 0 && doPresence && surf.applicable)
    {
        float rimGain = (flags & 4) != 0 ? max(gainRimAo.x, 0.0) : 0.0;
        litLin += combatantPresence(silhouette, key, foot.w, receiver.visibility.x, surf.inkGate, rimGain);
    }
    if (doStatusAura || (doBattleModern && ground && anchorCount > 0))
        litLin = evalCombatantAuras(p, litLin, surf, muted, lumaGate, surfaceZ, anchorCount, match,
                                    edge, expSpellAura == 2 || expSpellAura == 3);
    if (doBattleModern)
        litLin = evalModernBattleArenaFx(p, litLin, material, ground, actor, doGi, muted,
                                         modernParams.z, actor ? surf.inkGate : 1.0, lumaGate,
                                         impactCrest, surf.toweringWeight,
                                         styleControlParams.y >= 1.75, edge, sd.light.incident, surfaceZ);
    if ((expSpellAura == 1 || expSpellAura == 3) && surf.applicable && surf.isLuminousSpell &&
        motion && (!details || spell))
        litLin = evalElementalSpellPrism(p, baseSrgb, litLin, material, retailElem, eyeCandyTime.x,
                                         maskToSrc, invSceneSize, hdrActive);
    // Bits above the scene flags identify finite glass sources by local slot.
    static const int kFirstGlassBit = 3;
    int glass = (int(modernParams.y + 0.5) >> kFirstGlassBit) & 7;
    if (glass != 0 && modernLighting && doGi && !actor && !spell && surfaceZ > 0.0)
        litLin += glassScatter(p, surfaceZ, glass);
    // Ground and walkable decks receive all reflected light through the same
    // shadow. Bound their combined spill against the paint, including in HDR.
    bool shadedFloor = (isBattle || modernShadows) && (ground || deck);
    float additiveLimit = isBattle ? kBattleAdditiveLimit : kWorldAdditiveLimit;
    if (isBattle && shadedFloor)
    {
        static const float kFloorSpill = 0.30;
        float paintLimit = kFloorSpill * max3(pigment) / hdrHeadroom;
        additiveLimit = min(additiveLimit, paintLimit) * (1.0 - shadow);
    }
    // Magma already has a painted exposure cycle. Bound the added light
    // on automatic hot tiles without dimming the pool they cast on stone.
    if (hasMoltenBed() && coverage == 255 && material.r > material.g)
        additiveLimit = min(additiveLimit, 0.012);
    litLin = actor
        ? boundActorLight(surf, pigment, litLin, edge, shadow)
        : applySoftKneeAdditiveLimit(pigment, litLin, additiveLimit, hdrHeadroom, hdrActive);
    if (modernLighting && !actor && !hdrActive)
        litLin = rollPaperHighlights(pigment, litLin);
    float maxOut = hdrActive ? hdrHeadroom : 1.0;
    // Contact shadows attenuate reflected floor light along with its paint.
    // Otherwise an illuminated floor loses contrast directly under the boots.
    float3 shaded = shadedFloor ? litLin : min(litLin, pigment);
    float3 shadowFactor = yoshikawaShadowGlaze(expShadow) * shadow;
    if (modernLighting && shadow > 0.0)
    {
        float3 mbVis = evalMultiBounceAo(saturate(1.0 - shadow), clamp(baseLin, 0.0, 1.0));
        shadowFactor = lerp(shadowFactor, yoshikawaShadowGlaze(expShadow) * (1.0 - mbVis),
                            kMultiBounceShadowMix);
    }
    float3 outLin = clamp(litLin - shaded * shadowFactor,
                          float3(0.0, 0.0, 0.0), float3(maxOut, maxOut, maxOut));
    // A self-lit sprite still owns its height and ink. Add a small share of
    // its local emission after the reflected-light limit, preserving white edges.
    if (modernLighting && doGi && actor && !weightedEmission(material.a) && max3(material.rgb) > 0.0)
    {
        float gain = saturate(params.z * hdrShadowParams.w) * (muted ? 0.04 : 0.10);
        float3 headroom = saturate(1.0 - outLin);
        outLin += sceneLinear(material.rgb) * headroom * (gain * surf.inkGate);
        return float4(linearOut ? outLin : sceneRgb(outLin), result.a);
    }
    // Authored panes are light sources, independent of the pigment's diffuse response.
    // Height-tagged actors and translucent spell ribbons retain their painted values.
    if (modernLighting && doGi && (coverage == 254 || coverage == 241) &&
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
