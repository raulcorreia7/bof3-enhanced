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
    float4 shadowParams;    // x = shadow_strength, y = shadow_softness, z = ao_radius_scale, w = diorama_details
    float4 shadowMapParams; // x = focal pixels, y = has_depth, z = dom_light_x, w = dom_light_y
    float4 domLightParams;  // x = dom_light_radius, y = dom_light_strength, z = is_battle, w = exp_shadow_mode
    float4 volume;          // camera scroll in logical pixels, suspended dust amount, reserved
    float4 viewParams;      // mask-local principal point, focal pixels, valid depth
    float4 keyDirRadius;    // view direction toward the key, angular radius in radians
    float4 traceParams;     // local count, step budget, bias and reach in logical pixels
    float4 localPosZR[3];   // mask x/y, positive view Z, projected range
    float4 localParams[3];  // intensity, projected emitter radius, reserved
};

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
    // light_composite can skip 8 mask fetches per full-res pixel. Valid shadows stay <= 0.65.
    if (material.a < 0.1)
    {
        return result;
    }
    static const float2 guardOffsets[8] = {
        float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0,  1.0), float2( 0.0, -1.0),
        float2( 1.0,  1.0), float2(-1.0,  1.0), float2( 1.0, -1.0), float2(-1.0, -1.0)
    };
    for (int i = 0; i < 8; ++i)
    {
        if (surfaceClamped(p + guardOffsets[i]).a < 0.1)
        {
            return result;
        }
    }

    int flags = int(params.w);
    int expShadow = int(domLightParams.w + 0.5);
    int budget = clamp(int(traceParams.y + 0.5), 0, 64);
    float fade = clamp(extra.w, 0.0, 1.0);
    bool isLuminousEmitter = any(material.rgb > float3(0.04, 0.04, 0.04));
    bool spell = int(material.a * 255.0 + 0.5) == 253;
    bool ground = material.a > 0.98 && !isLuminousEmitter && !spell;
    bool wantAo = (flags & 2) != 0 && modParams.x > 0.001;
    bool umbra = expShadow == 1 || expShadow == 3;
    float level = params.y > 0.0 ? params.y : (umbra ? 1.0 : 0.0);
    float cast = max(shadowParams.x, 0.0) * level;
    bool wantGroundShadow = ground && fade > 0.0 && (cast > 0.0 || wantAo);
    bool wantVolumetrics = (expShadow == 2 || expShadow == 3) && fade * modParams.y > 0.001;
    if (shadowParams.w > 0.5)
        wantVolumetrics = wantVolumetrics && params.x > 0.0 && ground;
    result.gather = 0.0;
    bool wantVisibility = false;
#if LIGHT_AO_VIS_MRT
    wantVisibility = shadowParams.w > 0.5 && viewParams.w > 0.5 && viewParams.z > 0.0 &&
                     budget > 0 && traceParams.w > 0.0 && cast * fade > 0.0 &&
                     !spell && (!isLuminousEmitter || material.a < 0.9);
#endif
    if (!wantGroundShadow && !wantVolumetrics && !wantVisibility)
        return result;
    float centerDepth = shadowMapParams.y > 0.5 ? sampleViewDepth(p) : 0.0;
    float shadow = 0.0;
    bool projectedActors = false;
    float silhouette = 0.0;
    if (wantGroundShadow)
    {
        float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
        float3 base = colorAt(p, maskToSrc);
        float2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : float2(0.5, 0.5);
        float2 invRadSize =
            params.x > 0.0 ? (1.0 / float2(texSize2D(radiance))) : float2(0.0, 0.0);
        float baseLuma = luma709(base);
        float darkGate = smoothstep(0.04, 0.20, baseLuma);
        float gtao = (centerDepth > 0.0 && (params.y > 0.0 || wantAo))
                         ? horizonGtao(p, centerDepth)
                         : 0.0;
        if (cast > 0.0 && darkGate > 0.0)
        {
            float strength, shadowLen;
            float2 spriteCast;
            float2 dir = shadowDirection(p, flags, radMax, invRadSize, strength, shadowLen, spriteCast);
            if (params.y > 0.0)
            {
                // A horizontal key still needs the ordinary depth ray. A
                // downward key casts the pose once on the receiving floor.
                projectedActors = shadowParams.w > 0.5 && all(maskRect.zw >= 2.0) &&
                                  (viewParams.w <= 0.5 || keyDirRadius.y < -0.10);
                shadow = max(contact(p, flags, dir, strength, shadowLen, budget, projectedActors),
                             gtao * 1.15);
                if (projectedActors)
                {
                    silhouette = projectedSprite(p, spriteCast, centerDepth, budget);
                    shadow = max(shadow, silhouette * ((flags & 1) != 0 ? 0.56 : 0.42));
                }
            }
            if (umbra && !(wantVisibility && centerDepth > 0.0))
                shadow = max(shadow, traceRaymarchUmbra(p, centerDepth, dir, shadowLen, budget,
                                                        projectedActors));
            shadow = min(shadow * cast * darkGate, 0.65);
        }
        if (wantAo)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
            if (centerDepth > 0.0)
                shadow = max(shadow, gtao * smoothstep(0.05, 0.22, baseLuma) * max(modParams.x, 0.0));
        }
        shadow = min(shadow, 0.65) * fade;
    }

#if LIGHT_AO_VIS_MRT
    if (wantVisibility)
        result.lightVis = traceLightVisibility(p, centerDepth, material.a, budget, cast, fade,
                                               projectedActors, silhouette);
#endif
    float3 shaftLight = float3(0.0, 0.0, 0.0);
    if (wantVolumetrics)
        shaftLight =
            min(traceEmitterVolumetrics(p, centerDepth) * modParams.y,
                float3(0.065, 0.065, 0.065)) * fade;
    result.gather = float4(shaftLight, shadow);
    return result;
}
