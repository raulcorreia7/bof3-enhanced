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
    vec4 shadowParams;    // x = shadow_strength, y = shadow_softness, z = ao_radius_scale, w = reserved
    vec4 shadowMapParams; // x = reserved, y = has_depth, z = dom_light_x, w = dom_light_y
    vec4 domLightParams;  // x = dom_light_radius, y = dom_light_strength, z = is_battle, w = exp_shadow_mode
};
layout(location = 0) out vec4 result;

#include "light_coverage.glsl"
#include "color_space.glsl"
#include "shader_noise.glsl"
#include "light_surface.glsl"
#include "depth_normals.glsl"
#include "ao_shadow_maps.glsl"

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
    int expShadow = int(domLightParams.w + 0.5);
    float fade = clamp(extra.w, 0.0, 1.0);
    bool isLuminousEmitter = any(greaterThan(material.rgb, vec3(0.04)));
    bool ground = material.a > 0.98 && !isLuminousEmitter;
    bool wantAo = (flags & 2) != 0 && modParams.x > 0.001;
    bool wantGroundShadow =
        ground && fade > 0.0 && (params.y > 0.0 || expShadow == 1 || expShadow == 3 || wantAo);
    bool wantVolumetrics = (expShadow == 2 || expShadow == 3) && fade > 0.0;
    if (!wantGroundShadow && !wantVolumetrics)
    {
        result = vec4(0.0);
        return;
    }

    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    float centerDepth = sampleViewDepth(p);
    float shadow = 0.0;
    if (wantGroundShadow)
    {
        vec3 base = colorAt(p, maskToSrc);
        vec2 radMax = params.x > 0.0 ? (ceil(maskRect.zw / params.x) - 0.5) : vec2(0.5);
        vec2 invRadSize = params.x > 0.0 ? (1.0 / vec2(textureSize(radiance, 0))) : vec2(0.0);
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
        if (expShadow == 1 || expShadow == 3)
            shadow = max(shadow, min(traceRaymarchUmbra(p, centerDepth, flags, radMax, invRadSize) *
                                         darkGate,
                                     0.65));
        if (wantAo)
        {
            shadow = max(shadow, occlusion(p, base, maskToSrc));
            if (centerDepth > 0.0)
                shadow = max(shadow, gtao * smoothstep(0.05, 0.22, baseLuma) * max(modParams.x, 0.0));
        }
        shadow *= fade;
    }

    vec3 shaftLight = vec3(0.0);
    if (wantVolumetrics)
        shaftLight = min(traceEmitterVolumetrics(p, centerDepth, maskToSrc), vec3(0.065));
    result = vec4(shaftLight, shadow);
}
