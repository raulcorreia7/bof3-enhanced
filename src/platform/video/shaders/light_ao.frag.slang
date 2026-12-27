import light_coverage;
import color_space;
import shader_noise;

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
};

#include "light_surface.slang"
#include "depth_normals.slang"
#include "ao_shadow_maps.slang"

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    float2 p = input.fragCoord.xy;
    float4 material = surface(p);
    // Encode UI/overlay/empty pixels and their 1-texel guard band as alpha = 1.0 (> 0.9) so
    // light_composite can skip 8 mask fetches per full-res pixel. Valid shadows stay <= 0.50.
    if (material.a < 0.1)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    static const float2 guardOffsets[8] = {
        float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0,  1.0), float2( 0.0, -1.0),
        float2( 1.0,  1.0), float2(-1.0,  1.0), float2( 1.0, -1.0), float2(-1.0, -1.0)
    };
    for (int i = 0; i < 8; ++i)
    {
        if (surfaceClamped(p + guardOffsets[i]).a < 0.1)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
    }

    int flags = int(params.w);
    int expShadow = int(domLightParams.w + 0.5);
    float fade = clamp(extra.w, 0.0, 1.0);
    bool isLuminousEmitter = any(material.rgb > float3(0.04, 0.04, 0.04));
    bool ground = material.a > 0.98 && !isLuminousEmitter;
    bool wantAo = (flags & 2) != 0 && modParams.x > 0.001;
    bool wantGroundShadow =
        ground && fade > 0.0 && (params.y > 0.0 || expShadow == 1 || expShadow == 3 || wantAo);
    bool wantVolumetrics = (expShadow == 2 || expShadow == 3) && fade * modParams.y > 0.001;
    if (shadowParams.w > 0.5)
        wantVolumetrics = wantVolumetrics && params.x > 0.0 && ground;
    if (!wantGroundShadow && !wantVolumetrics)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float centerDepth = sampleViewDepth(p);
    float shadow = 0.0;
    if (wantGroundShadow)
    {
        float3 base = colorAt(p, maskToSrc);
        float2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : float2(0.5, 0.5);
        float2 invRadSize =
            params.x > 0.0 ? (1.0 / float2(texSize2D(radiance))) : float2(0.0, 0.0);
        float baseLuma = luma709(base);
        float darkGate = smoothstep(0.04, 0.20, baseLuma);
        float gtao = (centerDepth > 0.0 && (params.y > 0.0 || wantAo))
                         ? horizonGtao(p, centerDepth)
                         : 0.0;
        if (params.y > 0.0)
        {
            float shadowMul = max(shadowParams.x, 0.0);
            float contactVal = contact(p, flags, radMax, invRadSize);
            if (centerDepth > 0.0)
                contactVal = max(contactVal, gtao * 1.15);
            shadow = min(contactVal * params.y * shadowMul * darkGate, 0.65);
        }
        if ((expShadow == 1 || expShadow == 3) && shadowParams.x > 0.0)
            shadow = max(shadow, min(traceRaymarchUmbra(p, centerDepth, flags, radMax, invRadSize) *
                                         darkGate * shadowParams.x,
                                     0.65));
        if (wantAo)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
            if (centerDepth > 0.0)
                shadow = max(shadow, gtao * smoothstep(0.05, 0.22, baseLuma) * max(modParams.x, 0.0));
        }
        shadow *= fade;
    }

    float3 shaftLight = float3(0.0, 0.0, 0.0);
    if (wantVolumetrics)
        shaftLight =
            min(traceEmitterVolumetrics(p, centerDepth) * modParams.y,
                float3(0.065, 0.065, 0.065)) * fade;
    return float4(shaftLight, shadow);
}
