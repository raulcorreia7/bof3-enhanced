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

float sampleActorAlpha(ivec2 px, ivec2 maxPx)
{
    return texelFetch(texBattleActor, clamp(px, ivec2(0), maxPx), 0).a;
}

vec2 actorOutlineMetrics(ivec2 px, ivec2 maxPx)
{
    bool cMissing =
        sampleActorAlpha(px + ivec2(-1, 0), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(1, 0), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(0, -1), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(0, 1), maxPx) < 0.4;
    if (cMissing)
        return vec2(1.0, 0.0);

    bool dMissing =
        sampleActorAlpha(px + ivec2(-1, -1), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(1, -1), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(-1, 1), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(1, 1), maxPx) < 0.4;
    if (dMissing)
        return vec2(0.80, 0.0);

    bool innerMissing =
        sampleActorAlpha(px + ivec2(-2, 0), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(2, 0), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(0, -2), maxPx) < 0.4 ||
        sampleActorAlpha(px + ivec2(0, 2), maxPx) < 0.4;
    return vec2(0.0, innerMissing ? 1.0 : 0.0);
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

    bool isParty = actor.a < 0.8;
    // Party: deep sapphire-to-azure fill, luminous ice-cyan rim, midnight contrast keyline.
    // Enemy: deep crimson-to-ember fill, vivid amber-vermilion rim, dark crimson keyline.
    vec3 fillDark = isParty ? vec3(0.08, 0.24, 0.56) : vec3(0.46, 0.08, 0.09);
    vec3 fillLight = isParty ? vec3(0.24, 0.66, 0.98) : vec3(0.96, 0.34, 0.16);
    vec3 rimColor = isParty ? vec3(0.46, 0.93, 1.00) : vec3(1.00, 0.54, 0.22);
    vec3 keyline = isParty ? vec3(0.03, 0.09, 0.22) : vec3(0.18, 0.03, 0.04);

    vec2 outline = actorOutlineMetrics(apx, actorMax);
    float rim = outline.x;
    float innerBevel = outline.y;
    float bgLuma = luma709(clamp(base.rgb, vec3(0.0), vec3(1.0)));
    float brightBgBoost = smoothstep(0.45, 0.90, bgLuma);
    float hdrRimGain = params.w > 0.5 ? 1.08 : 1.0;

    vec3 outRgb;
    if (mode == 1)
    {
        vec3 fill = mix(fillDark, fillLight, 0.24 + 0.76 * luma709(actor.rgb));
        float fillAlpha = mix(0.56, 0.70, brightBgBoost);
        vec3 body = mix(base.rgb, fill, fillAlpha);
        body = mix(body, keyline, innerBevel * mix(0.32, 0.48, brightBgBoost));
        vec3 rimBase = mix(body, keyline, brightBgBoost * 0.25);
        outRgb = mix(rimBase, rimColor * hdrRimGain, rim * 0.88);
    }
    else
    {
        vec3 spriteColor = mix(actor.rgb, actor.rgb * mix(vec3(1.0), fillLight, 0.35), 0.20);
        float bodyAlpha = mix(0.56, 0.64, brightBgBoost);
        vec3 body = mix(base.rgb, spriteColor, bodyAlpha);
        body = mix(body, keyline, innerBevel * mix(0.28, 0.44, brightBgBoost));
        vec3 rimBase = mix(body, keyline, brightBgBoost * 0.30);
        outRgb = mix(rimBase, rimColor * hdrRimGain, rim * 0.84);
    }
    result.rgb = params.w > 0.5 ? max(outRgb, vec3(0.0)) : clamp(outRgb, vec3(0.0), vec3(1.0));
}
