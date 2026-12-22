#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D texBattleActor;
layout(set = 3, binding = 0) uniform BattleRevealUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 result;

#include "color_space.glsl"

bool isUiOrEdge(ivec2 px, ivec2 maxPx)
{
    if (texelFetch(mask, clamp(px, ivec2(0), maxPx), 0).a < 0.1)
        return true;
    return texelFetch(mask, clamp(px + ivec2(-1, 0), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(1, 0), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(0, -1), ivec2(0), maxPx), 0).a < 0.1 ||
           texelFetch(mask, clamp(px + ivec2(0, 1), ivec2(0), maxPx), 0).a < 0.1;
}

float actorRim(ivec2 px, ivec2 maxPx)
{
    float nL = texelFetch(texBattleActor, clamp(px + ivec2(-1, 0), ivec2(0), maxPx), 0).a;
    float nR = texelFetch(texBattleActor, clamp(px + ivec2(1, 0), ivec2(0), maxPx), 0).a;
    float nU = texelFetch(texBattleActor, clamp(px + ivec2(0, -1), ivec2(0), maxPx), 0).a;
    float nD = texelFetch(texBattleActor, clamp(px + ivec2(0, 1), ivec2(0), maxPx), 0).a;
    return (nL < 0.4 || nR < 0.4 || nU < 0.4 || nD < 0.4) ? 1.0 : 0.0;
}

void main()
{
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    vec4 base = textureLod(scene, sceneUv, 0.0);
    result = base;

    int mode = int(params.x + 0.5);
    if (mode <= 0)
        return;

    vec2 p = vUv * maskRect.zw;
    ivec2 maskSize = textureSize(mask, 0);
    ivec2 maskMax = max(maskSize - ivec2(1), ivec2(0));
    ivec2 actorSize = textureSize(texBattleActor, 0);
    ivec2 actorMax = max(actorSize - ivec2(1), ivec2(0));
    ivec2 px = clamp(ivec2(maskRect.xy + p), ivec2(0), maskMax);
    ivec2 apx = clamp(ivec2(maskRect.xy + p), ivec2(0), actorMax);

    vec4 actor = texelFetch(texBattleActor, apx, 0);
    if (actor.a < 0.4)
        return;

    // Keep foreground UI and 1-texel UI borders completely untouched.
    if (isUiOrEdge(px, maskMax))
        return;

    // Only reveal behind foreground opaque geometry (mask.a > 0.91), never over visible
    // actors (0.1..0.9) or weighted translucent spell emissions (253 / 255).
    float maskA = texelFetch(mask, px, 0).a;
    if (maskA <= 0.91 || abs(maskA - (253.0 / 255.0)) <= 0.003)
        return;

    // Cool cyan-azure for party (0.6), warm amber-coral for enemies (1.0).
    vec3 tint = actor.a < 0.8 ? vec3(0.42, 0.78, 1.0) : vec3(1.0, 0.54, 0.38);
    float rim = actorRim(apx, actorMax);

    vec3 outRgb;
    if (mode == 1)
    {
        vec3 fill = tint * (0.35 + 0.65 * luma709(actor.rgb));
        outRgb = mix(base.rgb, fill, 0.46) + tint * (rim * 0.40);
    }
    else
    {
        vec3 tinted = mix(actor.rgb, actor.rgb * tint * 1.15, 0.22);
        outRgb = mix(base.rgb, tinted, 0.54) + tint * (rim * 0.28);
    }
    result.rgb = params.w > 0.5 ? max(outRgb, vec3(0.0)) : clamp(outRgb, vec3(0.0), vec3(1.0));
}
