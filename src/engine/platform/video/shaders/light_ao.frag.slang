import light_coverage;
import color_space;
import shader_noise;

#ifndef LIGHT_AO_VIS_MRT
#define LIGHT_AO_VIS_MRT 1
#endif

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D radiance;
[[vk::binding(3, 2)]] Sampler2D texDepth;
[[vk::binding(4, 2)]] Sampler2D cones;

[[vk::binding(0, 3)]]
cbuffer LightAoUbo
{
    float4 srcRect;
    float4 maskRect;
    float4 params;
    float4 extra;
};

[[vk::binding(1, 3)]]
cbuffer LightAoModUbo
{
    float4 modParams;
    float4 shadowParams;    // x = shadow_strength, y = shadow_softness, z = ao_radius_scale, w = flags (1=diorama_details, 2=modern_shadows, 4=modern_lighting)
    float4 shadowMapParams; // x = focal pixels, y = has_depth, z = dom_light_x, w = dom_light_y
    float4 domLightParams;  // x = dom_light_radius, y = dom_light_strength, z = is_battle, w = exp_shadow_mode
    float4 volume;          // camera scroll in logical pixels, dust, terrain (map 1, water -1)
    float4 viewParams;      // mask-local principal point, focal pixels, valid depth
    float4 keyDirRadius;    // view direction toward the key, angular radius in radians
    float4 traceParams;     // local count, step budget, bias and reach in logical pixels
    float4 localPosZR[3];   // mask x/y, positive view Z, projected range
    float4 localParams[3];  // intensity, projected emitter radius, reserved, reserved
};

static const float kLegacyDarkGateLo = 0.04;
static const float kLegacyDarkGateHi = 0.20;
static const float kModernDarkGateLo = 0.0;
static const float kModernDarkGateHi = 0.035;
static const float kIndoorSilhouetteMin = 0.76;
static const float kIndoorSilhouetteMax = 0.96;
static const float kProjectedShadowShortDensity = 0.68;
static const float kProjectedShadowLongDensity = 0.78;

bool hasDioramaDetails()
{
    return (int(shadowParams.w + 0.5) & kLightFlagDiorama) != 0;
}

bool hasModernShadows()
{
    return (int(shadowParams.w + 0.5) & kLightFlagModernShadowMask) != 0;
}

bool hasModernLighting()
{
    return (int(shadowParams.w + 0.5) & kLightFlagWorldLightsMask) != 0;
}

#include "light_surface.slang"
#include "depth_normals.slang"
#include "ao_shadow_maps.slang"

struct LightAoOut
{
    float4 gather : SV_Target0;
#if LIGHT_AO_VIS_MRT
    float4 lightVis : SV_Target1;
#endif
};

[shader("fragment")]
LightAoOut main(FragmentInput input)
{
    float2 p = input.fragCoord.xy;
    float4 material = surface(p);
    LightAoOut result;
    result.gather = float4(0.0, 0.0, 0.0, 1.0);
#if LIGHT_AO_VIS_MRT
    result.lightVis = 1.0;
#endif
    // Encode UI/overlay/empty pixels and their 1-texel guard band as alpha = 1.0 (> 0.9) so
    // light_composite can skip 8 mask fetches per full-res pixel.
    if (material.a < 0.1)
    {
        return result;
    }
    float4 footprint = maskRect;
    if (hasModernShadows())
        footprint.xy = floor(maskRect.xy + 0.5);
    if (coverageNearby(mask, p, footprint, true))
        return result;

    int flags = int(params.w);
    int expShadow = int(domLightParams.w + 0.5);
    int budget = clamp(int(traceParams.y + 0.5), 0, 64);
    if (volume.w > 0.5)
        budget = min(budget, 6);
    float fade = clamp(extra.w, 0.0, 1.0);
    bool isLuminousEmitter = any(material.rgb > float3(0.04, 0.04, 0.04));
    bool spell = int(material.a * 255.0 + 0.5) == 253;
    bool ground = material.a > 0.98 && !isLuminousEmitter && !spell;
    bool wantAo = (flags & 2) != 0 && modParams.x > 0.001;
    bool umbra = expShadow == 1 || expShadow == 3;
    float level = params.y > 0.0 ? params.y : (umbra ? 1.0 : 0.0);
    float cast = max(shadowParams.x, 0.0) * level;

    bool details = hasDioramaDetails();
    bool modernShadows = hasModernShadows();
    bool wantVolumetrics = (expShadow == 2 || expShadow == 3) && fade * modParams.y > 0.001;
    if (details)
        wantVolumetrics = wantVolumetrics && params.x > 0.0 && ground;
    result.gather = 0.0;
    bool wantVisibility = false;
#if LIGHT_AO_VIS_MRT
    wantVisibility = modernShadows && viewParams.w > 0.5 && viewParams.z > 0.0 &&
                     budget > 0 && traceParams.w > 0.0 && cast * fade > 0.0 &&
                     (hasKey() || traceParams.x > 0.5) &&
                     !spell && (!isLuminousEmitter || material.a < 0.9);
#endif
    bool deck = modernShadows && cast > 0.0 && viewParams.w > 0.5 && !isLuminousEmitter &&
                raisedSurface(material.a);
    bool wantGroundShadow = ground && fade > 0.0 && (cast > 0.0 || wantAo);
    if (!deck && !wantGroundShadow && !wantVolumetrics && !wantVisibility)
        return result;
    float centerDepth = shadowMapParams.y > 0.5 ? sampleViewDepth(p) : 0.0;
    // The top of a moving platform and its rail share a raised tag.
    // Only receding depth towards the top of the image can support feet.
    if (deck && centerDepth > 0.0)
    {
        float2 incline = planeGradient(p, centerDepth, 1.0) * viewParams.z;
        wantGroundShadow = fade > 0.0 && incline.y < -0.5 && abs(incline.x) < -incline.y;
    }
    float shadow = 0.0;
    float2 dir = 0.0;
    float silhouette = 0.0;
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float3 base = wantGroundShadow ? colorAt(p, maskToSrc) : float3(0.0);
    bool water = wantGroundShadow && volume.w < -0.5 && waveSurface(material.a, base);
    float3 steeringBlockers = 0.0;
#if LIGHT_AO_VIS_MRT
    float4 blocked = 0.0;
    if (wantVisibility)
        blocked = traceLightBlockers(p, centerDepth, material.a, budget, water, steeringBlockers);
#endif
    if (wantGroundShadow)
    {
        float baseLuma = luma709(base);
        float darkGate = modernShadows ? smoothstep(kModernDarkGateLo, kModernDarkGateHi, baseLuma)
                                       : smoothstep(kLegacyDarkGateLo, kLegacyDarkGateHi, baseLuma);
        // A mask-only scene still receives contact shading. A missing depth
        // inside a projected room is a hole, not a continuation of its floor.
        bool receiver = viewParams.w <= 0.5 || centerDepth > 0.0;
        if (cast > 0.0 && (modernShadows || darkGate > 0.0) && receiver)
        {
            bool projectedActors = modernShadows && all(maskRect.zw >= 2.0) &&
                                   (!hasKey() || viewParams.w <= 0.5 || keyDirRadius.y < -0.10);
            float strength, shadowLen;
            float2 spriteCast;
            dir = shadowDirection(p, centerDepth, flags, projectedActors, steeringBlockers,
                                  strength, shadowLen, spriteCast);
            float actorShadow = 0.0;
            if (params.y > 0.0)
            {
                float2 hit = contact(p, centerDepth, flags, dir, strength, shadowLen, budget,
                                     projectedActors);
                shadow = deck ? 0.0 : (projectedActors ? hit.y : max(hit.x, hit.y));
                if (projectedActors)
                {
                    silhouette = projectedSprite(p, spriteCast, centerDepth, strength);
                    if (!hasKey())
                        silhouette *= lerp(kIndoorSilhouetteMin, kIndoorSilhouetteMax, strength);
                    float density = (flags & 1) != 0 ? kProjectedShadowLongDensity
                                                     : kProjectedShadowShortDensity;
                    float coverage = max(hit.x, silhouette * density);
                    // Ambient contact stays beneath the stance through a change
                    // of key, even when both shoes lie past the pose anchor.
                    if (volume.w <= 0.5)
                        coverage = max(coverage, 0.42 * soleContact(p, centerDepth));
                    // A black gap in a grate still belongs to the same floor.
                    // Keep coverage across it and preserve contrast in the
                    // few available dark tones without lifting black paint.
                    float darkPaint = 1.0 - smoothstep(0.035, 0.18, baseLuma);
                    actorShadow = projectedOpacity(coverage, cast) * (1.0 + 0.16 * darkPaint);
                }
            }
            if (!deck && umbra && hasKey() && !(wantVisibility && centerDepth > 0.0))
                shadow = max(shadow, traceRaymarchUmbra(p, centerDepth, dir, shadowLen, budget,
                                                        projectedActors, water));
            shadow = max(shadow * cast * darkGate, actorShadow);
            if (modernShadows)
                shadow = castOpacity(shadow, baseLuma);
        }
        // Depth horizons replace mask AO when geometry is available. The AO
        // control owns this contribution independently of the shadow slider.
        if (!deck && wantAo && receiver && darkGate > 0.0)
        {
            float ao = centerDepth > 0.0
                           ? horizonGtao(p, centerDepth, water) *
                                 smoothstep(0.05, 0.22, baseLuma) * modParams.x
                           : occlusion(p, base, maskToSrc);
            shadow = max(shadow, ao);
        }
        if (volume.w > 0.5)
            shadow *= 0.58;
        shadow = min(shadow, modernShadows ? kMaxProjectedOpacity : 0.65) * fade;
    }

#if LIGHT_AO_VIS_MRT
    if (wantVisibility)
        result.lightVis = lightVisibility(blocked, p, centerDepth, cast, fade, dir, silhouette);
#endif
    float3 shaftLight = float3(0.0, 0.0, 0.0);
    if (wantVolumetrics)
        shaftLight =
            min(traceEmitterVolumetrics(p, centerDepth) * modParams.y,
                float3(0.065, 0.065, 0.065)) * fade;
    result.gather = float4(shaftLight, shadow);
    return result;
}
