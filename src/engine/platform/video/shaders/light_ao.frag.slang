import color_space;
import scene_surface;
import shader_noise;
import depth_normals;
import ao_gtao;
import shadow_trace;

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
[[vk::binding(5, 2)]] Sampler2D texSoleContact;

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
    float4 shadowParams;
    float4 shadowMapParams;
    float4 domLightParams;
    float4 volume;
    float4 viewParams;
    float4 keyDirRadius;
    float4 traceParams;
    float4 localPosZR[3];
    float4 localParams[3];
    float4 groundAxisCount;
    float4 fieldCasters[16];
};

static const float kLegacyDarkGateLo = 0.04;
static const float kLegacyDarkGateHi = 0.20;
static const float kModernDarkGateLo = 0.0;
static const float kModernDarkGateHi = 0.035;
static const float kIndoorSilhouetteMin = 0.76;
static const float kIndoorSilhouetteMax = 0.96;
static const float kProjectedShadowShortDensity = 0.68;
static const float kProjectedShadowLongDensity = 0.78;

struct LightAoOut
{
    float4 gather : SV_Target0;
    float4 lightVis : SV_Target1;
};

struct ShadowSample
{
    float4 blocked;
    float2 dir;
    float2 spriteCast;
    float strength;
    float shadowLen;
    float silhouette;
};

ShadowSample traceShadows(ShadowTraceParams cfg, float3 receiver, float tag, int budget,
                          bool wantVisibility, bool casting, bool projectedActors, bool water)
{
    ShadowSample result = {};
    int count = casting && projectedActors && params.y > 0.0 ? min(int(groundAxisCount.w), 16) : 0;
    // The receiver and the nearby billboard anchors use the same light rays.
    // The visibility of the source at the feet steers the entire silhouette.
    for (int i = 0; i <= count; ++i)
    {
        float4 pose = float4(receiver, 0.0);
        float2 extent = float2(0.0);
        if (i > 0)
        {
            pose = fieldCasters[i - 1];
            // The mask extends at most two taps beyond the owning cells.
            float packed = pose.w / 256.0;
            extent = float2(floor(packed), frac(packed) * 256.0) + 2.0;
            if (any(abs(receiver.xy - pose.xy) > 2.0 * (extent.x + extent.y)))
                continue;
        }
        float3 steering = float3(0.0);
        if (wantVisibility && (i == 0 || cfg.traceParams.x > 0.5))
        {
            float4 blocked = evalLightBlockers(cfg, scene, mask, texDepth, pose.xy, pose.z,
                                                i == 0 ? tag : 1.0, budget, water, steering);
            if (i == 0)
                result.blocked = blocked;
        }
        if (!casting)
            break;
        float strength, shadowLen;
        float3 spriteCast;
        float2 dir = evalShadowDirection(cfg, radiance, cones, pose.xy, pose.z, int(params.w),
                                         projectedActors, steering, strength, shadowLen, spriteCast);
        if (i == 0)
        {
            result.dir = dir;
            result.spriteCast = spriteCast.xy;
            result.strength = strength;
            result.shadowLen = shadowLen;
            continue;
        }
        float coverage = evalFieldCaster(cfg, mask, texDepth, receiver.xy, receiver.z, pose,
                                         extent, spriteCast, strength);
        if (!shadowHasKey(cfg))
            coverage *= lerp(kIndoorSilhouetteMin, kIndoorSilhouetteMax, strength);
        result.silhouette = max(result.silhouette, coverage);
    }
    return result;
}

[shader("fragment")]
LightAoOut main(FragmentInput input)
{
    int lightFlags = int(shadowParams.w + 0.5);
    bool details = (lightFlags & 1) != 0;
    bool modernShadows = (lightFlags & 2) != 0;
    bool modernLighting = (lightFlags & 4) != 0;

    ShadowTraceParams cfg;
    cfg.srcRect = srcRect;
    cfg.maskRect = maskRect;
    cfg.params = params;
    cfg.extra = extra;
    cfg.modParams = modParams;
    cfg.shadowParams = shadowParams;
    cfg.shadowMapParams = shadowMapParams;
    cfg.domLightParams = domLightParams;
    cfg.volume = volume;
    cfg.viewParams = viewParams;
    cfg.keyDirRadius = keyDirRadius;
    cfg.traceParams = traceParams;
    cfg.localPosZR = localPosZR;
    cfg.localParams = localParams;
    cfg.groundAxis = groundAxisCount.xyz;
    cfg.details = details;
    cfg.modernShadows = modernShadows;
    cfg.modernLighting = modernLighting;

    float2 p = input.fragCoord.xy;
    float4 material = loadMaskSurface(mask, maskRect, p);
    LightAoOut result;
    result.gather = float4(0.0, 0.0, 0.0, 1.0);
    result.lightVis = float4(1.0, 1.0, 1.0, 1.0);
    if (material.a < 0.1)
        return result;

    float4 footprint = maskRect;
    if (modernShadows)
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

    bool wantVolumetrics = (expShadow == 2 || expShadow == 3) && fade * modParams.y > 0.001;
    if (details)
        wantVolumetrics = wantVolumetrics && params.x > 0.0 && ground;
    result.gather = float4(0.0, 0.0, 0.0, 0.0);

    bool wantVisibility = modernShadows && viewParams.w > 0.5 && viewParams.z > 0.0 &&
                          budget > 0 && traceParams.w > 0.0 && cast * fade > 0.0 &&
                          (shadowHasKey(cfg) || traceParams.x > 0.5) &&
                          !spell && (!isLuminousEmitter || material.a < 0.9);
    bool deck = modernShadows && cast > 0.0 && viewParams.w > 0.5 && !isLuminousEmitter &&
                raisedSurface(material.a);
    bool wantGroundShadow = ground && fade > 0.0 && (cast > 0.0 || wantAo);
    if (!deck && !wantGroundShadow && !wantVolumetrics && !wantVisibility)
        return result;

    float centerDepth = shadowMapParams.y > 0.5 ? sampleViewDepth(texDepth, maskRect, p) : 0.0;
    if (deck && centerDepth > 0.0)
    {
        float2 slope = planeGradient(texDepth, maskRect, p, centerDepth);
        wantGroundShadow = fade > 0.0 && deckReceiver(slope, viewParams.z);
    }

    float shadow = 0.0;
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float3 base = wantGroundShadow ? sampleSceneColorAt(scene, srcRect, p, maskToSrc)
                                   : float3(0.0, 0.0, 0.0);
    bool water = wantGroundShadow && volume.w < -0.5 && isWaveSurface(material.a, base);
    bool projectedActors = modernShadows && all(maskRect.zw >= 2.0) &&
                           (!shadowHasKey(cfg) || viewParams.w <= 0.5 || keyDirRadius.y < -0.10);
    bool receiver = viewParams.w <= 0.5 || centerDepth > 0.0;
    float baseLuma = luma709(base);
    float darkGate = modernShadows ? smoothstep(kModernDarkGateLo, kModernDarkGateHi, baseLuma)
                                   : smoothstep(kLegacyDarkGateLo, kLegacyDarkGateHi, baseLuma);
    bool casting = wantGroundShadow && cast > 0.0 && (modernShadows || darkGate > 0.0) && receiver;
    ShadowSample ray = traceShadows(cfg, float3(p, centerDepth), material.a, budget,
                                    wantVisibility, casting, projectedActors, water);
    float silhouette = ray.silhouette;

    if (wantGroundShadow)
    {
        if (casting)
        {
            float actorShadow = 0.0;
            if (params.y > 0.0)
            {
                float2 hit = evalContactShadow(cfg, mask, texDepth, p, centerDepth, flags, ray.dir,
                                               ray.strength, ray.shadowLen, budget, projectedActors);
                shadow = deck ? 0.0 : (projectedActors ? hit.y : max(hit.x, hit.y));
                if (projectedActors)
                {
                    if (groundAxisCount.w <= 0.0)
                    {
                        silhouette = evalProjectedSprite(cfg, mask, texDepth, p, ray.spriteCast,
                                                         centerDepth, ray.strength);
                        if (!shadowHasKey(cfg))
                            silhouette *= lerp(kIndoorSilhouetteMin, kIndoorSilhouetteMax,
                                               ray.strength);
                    }
                    float density = (flags & 1) != 0 ? kProjectedShadowLongDensity
                                                     : kProjectedShadowShortDensity;
                    float coverage = max(hit.x, silhouette * density);
                    if (volume.w <= 0.5)
                        coverage = max(coverage,
                                       0.42 * evalSoleContact(cfg, mask, texDepth, texSoleContact,
                                                              p, centerDepth));
                    float darkPaint = 1.0 - smoothstep(0.035, 0.18, baseLuma);
                    actorShadow = projectedOpacity(coverage, cast) * (1.0 + 0.16 * darkPaint);
                }
            }
            if (!deck && umbra && shadowHasKey(cfg) && !(wantVisibility && centerDepth > 0.0))
                shadow = max(shadow, evalRaymarchUmbra(cfg, scene, mask, texDepth, p, centerDepth,
                                                       ray.dir, ray.shadowLen, budget,
                                                       projectedActors, water));
            shadow = max(shadow * cast * darkGate, actorShadow);
            if (modernShadows)
                shadow = castOpacity(shadow, baseLuma);
        }
        if (!deck && wantAo && receiver && darkGate > 0.0)
        {
            float ao = centerDepth > 0.0
                           ? evalHorizonGtao(texDepth, maskRect, p, centerDepth, shadowParams.z,
                                             shadowMapParams.x, modernLighting, water) *
                                 smoothstep(0.05, 0.22, baseLuma) * modParams.x
                           : evalDepthlessOcclusion(scene, mask, srcRect, maskRect, p, base,
                                                    maskToSrc, modParams.x);
            shadow = max(shadow, ao);
        }
        if (volume.w > 0.5)
            shadow *= 0.58;
        shadow = min(shadow, modernShadows ? kMaxProjectedOpacity : 0.65) * fade;
    }

    if (wantVisibility)
        result.lightVis = evalLightVisibility(cfg, ray.blocked, p, centerDepth, cast, fade, ray.dir,
                                              silhouette);

    float3 shaftLight = float3(0.0, 0.0, 0.0);
    if (wantVolumetrics)
        shaftLight = min(evalEmitterVolumetrics(cfg, mask, radiance, texDepth, p, centerDepth) *
                             modParams.y,
                         float3(0.065, 0.065, 0.065)) *
                     fade;
    result.gather = float4(shaftLight, shadow);
    return result;
}
