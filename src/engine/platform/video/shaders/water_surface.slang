module water_surface;

import color_space;
import frame_context;
import lighting_budget;
import scene_surface;
import shader_noise;

// Pure engine-core cooperative water classification, world-anchored ripples, and shading.
// Zero global texture or UBO bindings; receives all state via explicit module parameters.

public struct WaterRippleSample
{
    public float2 slope;
    public float height;
    public float caustic;
    public float fresnel;
    public float glint;
};

// Explicit translucent sheets can carry the full palette of the stones below them.
public float evalBiomeWaterMask(float3 colorRgb, SurfaceSample surface, FrameRenderContext ctx)
{
    if (surface.isUi || surface.isActorCaster || surface.isRaisedReceiver ||
        surface.isGlassFacet || surface.isPersistentEmitter || surface.isTransientSpell)
        return 0.0;
    if (surface.isWater)
        return 1.0;
    if (!hasSceneWater(ctx.sceneFlags))
        return 0.0;

    float3 c = saturate3(colorRgb);
    float tealWeight = saturate(ctx.waterMaskRange.w);
    float minBlue = ctx.waterMaskRange.x;
    float minCyan = ctx.waterMaskRange.y;
    float minChroma = ctx.waterMaskRange.z;

    float coolChannel = lerp(min(c.g, c.b), max(c.g, c.b), tealWeight);
    float cyanExcess = coolChannel - c.r;
    float blueLevel = lerp(c.b, max(c.b, c.g * 0.92), tealWeight);
    float maxC = max3(c);
    float minC = min(c.r, min(c.g, c.b));
    float chroma = maxC - minC;
    float luma = luma709(c);

    float cyanGate = smoothstep(minCyan, minCyan + 0.08, cyanExcess);
    float blueGate = smoothstep(minBlue, minBlue + 0.12, blueLevel);
    float chromaGate = smoothstep(minChroma, minChroma + 0.09, chroma);
    float lumaGate = smoothstep(0.04, 0.12, luma);
    return cyanGate * blueGate * chromaGate * lumaGate;
}

// World-anchored multi-octave water ripples with vessel scroll UV support and seamless 128s cycle.
public WaterRippleSample evalWorldAnchoredWaterRipples(float2 worldGroundUV, float2 boatScrollUV,
                                                       FrameRenderContext ctx)
{
    float scale = isWorldMapScene(ctx.sceneFlags) ? 1.36 : 1.0;
    float2 anchoredUV = (worldGroundUV - ctx.cameraWorldPos.xy + boatScrollUV) * scale;

    static const float kCycleSeconds = 128.0;
    float phase = (glslMod(ctx.animTime, kCycleSeconds) / kCycleSeconds) * kTwoPi;
    float2 drift = ctx.boatScrollUV.zw * ctx.animTime;
    float2 wp = anchoredUV + drift;

    // Two long swells bend a train of shorter, nearly parallel wavelets.
    // Whole phase turns at every scale keep the loop continuous.
    float2 swell = sin(float2(dot(wp, float2(0.059, 0.103)) - phase * 10.0,
                              dot(wp, float2(-0.087, 0.047)) + phase * 13.0));
    float2 q = wp + float2(5.5, 3.8) * swell.yx;
    float2 flow = sin(float2(dot(q, float2(0.014, 0.361)) - phase * 22.0,
                             dot(q, float2(-0.123, 0.231)) - phase * 17.0));
    float2 capillary = sin(float2(dot(q, float2(0.066, 0.844)) - phase * 37.0,
                                  dot(q, float2(-0.231, 0.512)) - phase * 29.0) +
                           1.15 * flow.yx);
    float2 grad = 0.26 * swell + 0.34 * flow + 0.17 * capillary;

    float yaw = ctx.cameraWorldPos.w;
    float2 axis = float2(cos(yaw), sin(yaw));

    WaterRippleSample w;
    w.slope = float2(dot(grad, float2(axis.x, -axis.y)), dot(grad, axis.yx));
    w.height = dot(swell, float2(0.56, 0.44));

    // Shape one broken crest rather than adding a bright line at every crossing.
    float fold = dot(flow, float2(0.64, 0.36)) + 0.22 * capillary.y;
    w.caustic = smoothstep(0.28, 0.96, fold);

    float grazing = saturate(0.53 - 0.55 * w.slope.y);
    w.fresnel = fresnelSchlick(1.0 - grazing, 0.02);

    float glint = capillary.x - 0.28 * swell.y + 0.16 * abs(ctx.solarHeight);
    w.glint = smoothstep(0.47, 1.03, glint) * smoothstep(0.01, 0.64, fold);
    return w;
}

public struct WaterLobesOut
{
    public float3 directKey;
    public float3 specular;
    public float3 giDiffuse;
    public float waterMask;
    public float fresnel;
};

// Compute cooperative water lighting lobes to feed once into composeCooperativeLighting()
// in the unified composite pass (eliminating Pass 6 -> Pass 7 double shadowing or double shoulder).
public WaterLobesOut evalWaterLightingLobes(float3 baseLinear, SurfaceSample surface,
                                            FrameRenderContext ctx, float2 worldGroundUV,
                                            float2 boatScrollUV, float shadowVis,
                                            float strength)
{
    WaterLobesOut lobes = {};
    float3 base = max(baseLinear, float3(0.0, 0.0, 0.0));
    if (surface.isUi)
        return lobes;

    float waterMask = evalBiomeWaterMask(sceneRgb(saturate3(base)), surface, ctx);
    if (waterMask <= 0.001)
        return lobes;

    WaterRippleSample w = evalWorldAnchoredWaterRipples(worldGroundUV, boatScrollUV, ctx);
    float vis = saturate(shadowVis);
    float day = saturate(ctx.skyGradeParams.x);
    float cloud = saturate(ctx.skyGradeParams.y);
    float sky = isOutdoorScene(ctx.sceneFlags) ? (1.0 - cloud) * lerp(0.28, 1.0, day) : 0.20;
    float weight = waterMask * strength * smoothstep(0.0, 0.075, max3(base));
    // Keep dark water dark. Even the brightest glint borrows its hue from the painted sheet.
    float3 reflected = lerp(base, float3(0.46, 0.88, 1.10) * max3(base), 0.63);
    float crest = 0.25 * w.caustic + 0.075 * (w.height + 1.0);
    lobes.directKey = float3(crest, crest, crest) * weight * lerp(0.55, 1.0, sky);
    lobes.specular = reflected * weight * (0.64 * (0.18 + sky) * w.glint * vis + 0.31 * w.fresnel);
    lobes.giDiffuse = float3(0.05, 0.06, 0.07) * (1.0 - vis) * weight * w.caustic;
    lobes.waterMask = waterMask;
    lobes.fresnel = saturate(w.fresnel * weight);
    return lobes;
}

// Standalone cooperative water shading convenience wrapper for single-pass callers.
public CooperativeLightOut evalCooperativeWater(float3 baseLinear, SurfaceSample surface,
                                                FrameRenderContext ctx, float2 worldGroundUV,
                                                float2 boatScrollUV, float shadowVis,
                                                LightingBudget budget, float strength)
{
    CooperativeLightOut outWater;
    float3 base = max(baseLinear, float3(0.0, 0.0, 0.0));
    WaterLobesOut lobes = evalWaterLightingLobes(
        base, surface, ctx, worldGroundUV, boatScrollUV, shadowVis, strength);
    if (lobes.waterMask <= 0.001)
    {
        outWater.displayLinear = base;
        outWater.bloomExcess = float3(0.0, 0.0, 0.0);
        return outWater;
    }

    CooperativeLightOut shaded = composeCooperativeLighting(
        base, surface, lobes.directKey, float3(0.0, 0.0, 0.0), lobes.specular,
        lobes.giDiffuse, 1.0, saturate(shadowVis), float3(0.0, 0.0, 0.0), lobes.fresnel, 0.0,
        budget);

    outWater.displayLinear = lerp(base, shaded.displayLinear, lobes.waterMask);
    outWater.bloomExcess = shaded.bloomExcess * lobes.waterMask;
    return outWater;
}
