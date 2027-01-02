import color_space;
import scene_surface;
import shader_noise;
import depth_normals;
import frame_context;
import water_surface;
import material_crystal_lava;
import lighting_budget;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D texDepth;
[[vk::binding(3, 2)]] Sampler2D texSurfaceAux;

[[vk::binding(0, 3)]]
cbuffer FieldUbo
{
    float4 srcRect;
    float4 maskRect;
    float4 params;        // flags, guest animation frame, normalized ground anchor
    float4 camera;
    float4 projection; // principal point, focal length, depth available
    float4 worldX;
    float4 worldY;
    float4 worldZ;
    float4 plane; // focus depth, water height, height tolerance, texture units per scene unit
    float4 airBasis;
};

[[vk::binding(1, 3)]]
cbuffer FieldModUbo
{
    float4 fogParams;
    float4 tintParams;    // rgb = albedo tint, w = linear input
    float4 reflectParams; // x=strength, y=ripple, z=zone_mask (bit0=water, bit1=wet_floor), w=hdr_active
    float4 styleParams;   // weather mode, strength (<0 CPU particles or muted), time variant, foot Z (0 unknown, -1 no depth)
    float4 fxScale;       // x=diorama_details, y=scene_detail, z=water_effects, w=ambient_particles
    float4 ambientTint;   // linear RGB shade filter, w=present
    float4 keyTint;       // linear RGB light filter, w=present
};

[[vk::binding(2, 3)]] ConstantBuffer<FrameRenderContext> frameCtx;

float4 surface(float2 p) { return loadMaskSurface(mask, maskRect, p); }
float4 surfaceClamped(float2 p) { return loadMaskSurfaceClamped(mask, maskRect, p); }
float3 colorAt(float2 p, float2 maskToSrc) { return sampleSceneColorAt(scene, srcRect, p, maskToSrc); }
float sampleViewDepth(float2 p) { return sampleViewDepth(texDepth, maskRect, p); }
float sampleActorDepth(float2 p) { return sampleActorDepth(texDepth, maskRect, p); }
bool inLightView(float2 p) { return inLightView(maskRect, p); }
bool sameReceiver(float2 p, float tag, float depth, float2 q)
{
    return sameReceiver(mask, texDepth, maskRect, p, tag, depth, q);
}
float floorVisibility(float2 p, float receiverZ, float2 support, float focal,
                      float actorZ = 0.0, float belowAnchor = 0.0)
{
    return floorVisibility(mask, texDepth, maskRect, p, receiverZ, support, focal,
                           actorZ, belowAnchor);
}
float evalWaterMask(float3 c) { return evalWaterMaskSimple(c); }
float4 visibleSurface(inout float2 p, inout float alpha)
{
    return resolveVisibleSurface(mask, srcRect, maskRect, p, alpha);
}
float actorHeight(float tag) { return decodeLegacyPositiveActorHeight(tag); }

float3 fieldRgb(float3 color)
{
    return tintParams.w > 0.5 ? sceneRgb(color) : color;
}

float3 fieldRgbAt(float2 p, float2 maskToSrc)
{
    return fieldRgb(colorAt(clamp(p, 0.5, maskRect.zw - 0.5), maskToSrc));
}

#include "field_grading_weather.slang"

float4 shadeField(FragmentInput input)
{
    float2 vUv = input.vUv;
    float2 p = vUv * maskRect.zw;
    int2 srcMin = int2(srcRect.xy);
    int2 srcMax = max(int2(srcRect.xy + srcRect.zw) - int2(1, 1), srcMin);
    int2 fragPx = clamp(int2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    float2 invSceneSize = 1.0 / max(float2(texSize2D(scene)), float2(1.0, 1.0));
    float2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + float2(0.5, 0.5),
                           srcRect.xy + srcRect.zw - float2(0.5, 0.5)) *
                     invSceneSize;
    float4 result = scene.SampleLevel(sceneUv, 0.0);
    result.rgb = fieldRgb(result.rgb);
    float4 tag = visibleSurface(p, result.a);
    // At fractional widescreen offsets a logical center can lie on a
    // whole pixel. Use the same physical cell as the resolved mask.
    float2 pCell = floor(maskRect.xy + p) + 0.5 - maskRect.xy;
    // Uncovered texels cannot suppress the sky grade on adjacent scenery.
    // Only effects that travel across the surface need an interior guard.
    if (tag.a < kFirstReceiver)
        return result;

    float4 right = surfaceClamped(pCell + float2( 1.0,  0.0));
    float4 left = surfaceClamped(pCell + float2(-1.0,  0.0));
    float4 down = surfaceClamped(pCell + float2( 0.0,  1.0));
    float4 up = surfaceClamped(pCell + float2( 0.0, -1.0));
    float minNeighborA = min(min(right.a, left.a), min(down.a, up.a));

    float3 base = result.rgb;
    float visibility = smoothstep(0.04, 0.20, max3(base));
    int flags = int(params.x);
    static const int kEmbers = 1 << 17;
    static const int kFacets = 1 << 18;
    bool embers = (flags & kEmbers) != 0;
    bool glass = (flags & kFacets) != 0;
    int region = flags & 15;
    int mode = int(styleParams.x + 0.5);
    float t = params.y / 30.0;
    int palette = (flags >> 11) & 15;
    float sunPhase = camera.w;
    float sunSin = sunPhase >= 0.0 ? sin(sunPhase * kTwoPi) : 1.0;
    bool spellEmit = int(round(tag.a * 255.0)) == kSpellCoverage;
    bool actor = actorCoverage(tag.a);
    bool ground = tag.a >= kGroundCoverage;
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float outScale = max(maskToSrc.y, 1.0);
    float aa = 1.0 / outScale;
    // Preserve logical diameters at HD scales, with a small coverage lift at 1x.
    float sizeScale = lerp(0.83, 1.0, aa);

    // Never double-compose water when CompositeLighting already ran (bit 20 in flags).
    bool compositeRan = (flags & (1 << 20)) != 0;
    // The mask carries explicit tidal sheets. Height-bounded water is resolved here
    // because this pass owns the camera plane, even when lighting already ran.
    bool tidalPlane = plane.z > 0.0 && projection.w > 0.0;
    float waterScale =
        (!compositeRan || tidalPlane) && (flags & 64) != 0 && minNeighborA >= kGroundCoverage
            ? fxScale.z
            : 0.0;
    bool fishing = (flags & (1 << 19)) != 0;
    // Translucent sheets share the spell tag and never enter the opaque water composite.
    bool sheet = (flags & 64) != 0 && hasSceneWater(frameCtx.sceneFlags);
    if (sheet && fxScale.z > 0.0 && spellEmit && max3(tag.rgb) < 0.58 &&
        minNeighborA >= 252.5 / 255.0 && matchesSceneSample(result.a, false))
        base = translucentWater(p, maskToSrc, base, sunSin, fishing);
    if (waterScale > 0.0 && ground && matchesSceneSample(result.a, false))
    {
        bool tagged = !compositeRan &&
                      decodeSurfaceAux(loadMaskSurface(texSurfaceAux, maskRect, p), tag.rgb).isWater;
        float wCov = tagged ? 1.0 : waterCoverage(p, base, result.a);
        if (isWorldMapScene(frameCtx.sceneFlags) && wCov > 0.01)
        {
            float n0 = evalWaterMask(fieldRgbAt(p + float2(3.0, 0.0), maskToSrc));
            float n1 = evalWaterMask(fieldRgbAt(p + float2(-3.0, 0.0), maskToSrc));
            float n2 = evalWaterMask(fieldRgbAt(p + float2(0.0, 3.0), maskToSrc));
            float n3 = evalWaterMask(fieldRgbAt(p + float2(0.0, -3.0), maskToSrc));
            wCov *= smoothstep(0.25, 0.50, 0.25 * (n0 + n1 + n2 + n3));
        }
        if (wCov > 0.01)
        {
            SurfaceSample wSurf =
                decodeLegacyMaskSample(tag, (tagged || tidalPlane) ? kDrawFlagWaterSurface : 0u);
            CooperativeLightOut wOut = evalCooperativeWater(
                srgbToLinear(base), wSurf, frameCtx, p, frameCtx.boatScrollUV.xy, 1.0,
                frameCtx.lightingBudget, waterScale);
            base = lerp(base, linearToSrgb(wOut.displayLinear), saturate(wCov));
            if (blendedMapSample(result.a))
                visibility = max(visibility, smoothstep(0.04, 0.20, max3(base)));
        }
    }

    bool interiorGround = ground && minNeighborA >= kGroundCoverage &&
                          pCell.x >= 1.0 && pCell.y >= 1.0 &&
                          pCell.x < maskRect.z - 1.0 && pCell.y < maskRect.w - 1.0;
    if (interiorGround && params.y > 0.0 && reflectiveCoverage(tag) > 0.99 &&
        matchesSceneSample(result.a, false))
    {
        if (mode == kRain || mode == kDrizzle || mode == kStorm || mode == kShowers)
        {
            float value = luma709(base);
            float wet = smoothstep(0.09, 0.28, value) * (1.0 - smoothstep(0.63, 0.86, value));
            float ring = rainRipple(p, t, mode) * wet * saturate(abs(styleParams.y));
            base += float3(0.048, 0.064, 0.078) * ring;
        }
        else if (embers || (flags & 16) != 0 || mode == 6)
        {
            float heat = region == 6 ? 0.65 : (mode == 6 ? abs(styleParams.y) : 0.0);
            if (embers)
            {
                float2 below = p + float2(0, 5);
                if (inLightView(below))
                    heat = max(heat, luminousSeed(surface(below), false));
            }
            else if (!glass && (region == 1 || region == 4))
            {
                float2 below = p + float2(0, 5);
                float4 source = surface(below);
                float warmth = source.r - source.b;
                if (source.a >= kGroundCoverage && inLightView(below))
                {
                    float3 paint = fieldRgbAt(below, maskToSrc);
                    warmth = max(warmth, paint.r - max(paint.g, paint.b));
                }
                heat = max(heat, smoothstep(0.22, 0.58, warmth));
            }
            if (heat > 0.0)
                base = heatShimmer(p, maskToSrc, base, t, heat);
        }
    }
    if ((flags & 32768) != 0 && interiorGround)
        base = max(base + (detail(fragPx, srcMin, srcMax, result.rgb) - result.rgb) * fxScale.y,
                   float3(0.0, 0.0, 0.0));
    bool doDaylight = ((flags & 65536) != 0) && sunPhase >= 0.0;
    bool biome = !compositeRan && palette == 0 && ground && !actor && !spellEmit && max3(tag.rgb) < 0.02 &&
                 (frameCtx.oklabGradeShadow.w + frameCtx.oklabGradeMid.w +
                  frameCtx.oklabGradeHigh.w > 0.0);
    if (palette != 0 || doDaylight || biome)
    {
        float dayMix = 0.0;
        if (doDaylight)
        {
            float emitLin = smoothEmitEnergy(p, pCell, tag, left, right, up, down);
            float pixelGlow = smoothstep(0.28, 0.85, max3(base));
            float protect = smoothstep(0.05, 0.55, emitLin) * pixelGlow;
            float coreGlow =
                smoothstep(0.72, 0.98, max3(base)) * smoothstep(0.008, 0.12, emitLin);
            dayMix = (actor ? 0.62 : 1.0) * (1.0 - max(protect, coreGlow * 0.85));
        }
        // Grade the palette at paper white, retaining the relative energy of bright sources.
        float scale = fxScale.x > 0.5 ? max(max3(base), 1.0) : 1.0;
        base = gradeAndDaylight(base / scale, palette != 0 || biome, dayMix) * scale;
    }
    if (actor)
    {
        result.rgb = lerp(result.rgb, base, visibility);
        return result;
    }

    // Let painted value groups choose the shade/key mix. Keep spell cores and lamps untinted.
    if (ground && max(ambientTint.w, keyTint.w) > 0.5)
    {
        float light = smoothstep(0.16, 0.76, luma709(base));
        float amount = 0.38 * (1.0 - smoothstep(0.02, 0.30, max3(tag.rgb)));
        float3 filterColor = lerp(ambientTint.rgb, keyTint.rgb, light);
        float3 multiplier = lerp(float3(1.0, 1.0, 1.0), filterColor, amount);
        base = fxScale.x > 0.5 ? sceneRgb(sceneLinear(base) * multiplier)
                               : linearToSrgb(srgbToLinear(base) * multiplier);
    }

    if (palette == kFilmicNeutral && !spellEmit)
        base *= filmFalloff(vUv, base, max3(tag.rgb));

    if (embers || glass)
    {
        if ((ground || (glass && spellEmit && luminousSeed(tag, true) > 0.0)) &&
            matchesSceneSample(result.a, false))
            base += surfaceMote(p, t, glass, aa, sizeScale) * fxScale.w * saturate(1.0 - base);
    }
    else if ((flags & 16) != 0 && !spellEmit)
        base += particles(p, t, region, aa, sizeScale) * fxScale.w;
    if (mode != 0 && !spellEmit)
    {
        // Reduced motion keeps the sky's color and reflections without drifting particles.
        if (fxScale.x > 0.5)
            base = weatherLight(base, mode, max3(tag.rgb), abs(styleParams.y));
        if (styleParams.y > 0.0)
        {
            float3 flakes = weather(p, t, mode, aa, sizeScale);
            base += flakes * styleParams.y * saturate(1.0 - base);
        }
    }

    if (fogParams.a > 0.001 && (fxScale.x < 0.5 || !spellEmit))
    {
        // Inigo Quilez analytic exponential height + depth fog with Mie sun/moon in-scattering.
        float heightBias = exp(-max(1.0 - vUv.y, 0.0) * 1.15);
        float fogAmt = fogParams.a * clamp(0.25 + 0.75 * heightBias, 0.25, 1.0);
        float depth = sampleViewDepth(p);
        if (fxScale.x > 0.5 && (styleParams.w < 0.0 || depth <= 0.0))
            fogAmt = 0.0;
        else if (fxScale.x > 0.5)
        {
            // Prefer a stable world anchor. Camera-only scenes can still supply a visible floor.
            float floorZ = styleParams.w;
            if (floorZ == 0.0)
            {
                float2 at = params.zw * maskRect.zw;
                float2 dx = float2(8.0, 0.0);
                floorZ = groundDepth(sampleViewDepth(at - dx), sampleViewDepth(at),
                                     sampleViewDepth(at + dx));
            }
            float relativeZ = floorZ > 0.0 ? depth / floorZ - 1.0 : 0.0;
            // The interval behind the party starts clear and gains density
            // continuously, even as the camera crosses a step.
            float travel = max(relativeZ - 0.025, 0.0);
            float optical = travel * smoothstep(0.0, 0.075, travel) *
                            fogParams.a * (1.07 + 0.58 * heightBias);
            fogAmt = (1.0 - exp2(-optical * kLog2E)) * (1.0 - smoothstep(0.01, 0.22, max3(tag.rgb)));
        }
        else if (depth > 0.0 && styleParams.w >= 0.0)
        {
            // The original height blend assumes a camera translation of 4500 view units.
            float optDepth = depth * fogParams.a * (0.45 / 4500.0) * (0.65 + 0.55 * heightBias);
            fogAmt = max(fogAmt * 0.45, 1.0 - exp2(-optDepth * kLog2E));
        }
        if (fogAmt > 0.0)
            fogAmt *= mistDensity(p, t);
        float3 fogCol = fogParams.rgb;
        if (doDaylight)
        {
            float sunHorizon = pow(clamp(1.0 - abs(vUv.y - 0.18) * 1.8, 0.0, 1.0), 4.0);
            float twilight = 1.0 - smoothstep(0.0, 0.80, abs(sunSin));
            float day = smoothstep(-0.65, 0.5, sunSin);
            float3 sky = lerp(float3(0.34, 0.42, 0.66), float3(0.72, 0.83, 0.98), day);
            float cloud = saturate(6.0 * weatherCover(mode) * abs(styleParams.y));
            float3 scatter = lerp(sky, float3(1.0, 0.78, 0.58), twilight * (1.0 - cloud));
            fogCol = lerp(fogCol, scatter, sunHorizon * (0.18 + 0.14 * twilight));
        }
        float dither = (interleavedGradientNoise(input.fragCoord.xy) - 0.5) * (1.0 / 255.0);
        if (fxScale.x > 0.5)
        {
            float amount = clamp(fogAmt, 0.0, 0.28);
            if (amount > 0.0)
                base = sceneRgb(lerp(sceneLinear(base), srgbToLinear(fogCol), amount));
        }
        else
            base = lerp(base, fogCol, clamp(fogAmt + dither, 0.0, 0.48));
    }
    if (result.a >= 0.0 && (flags & (1 << 21)) != 0 && palette == 0)
    {
        float4 aux = loadMaskSurface(texSurfaceAux, maskRect, p);
        if (decodeSurfaceAux(aux, tag.rgb).isGlassFacet)
            base = shadeCrystalFacet(result.rgb, base);
    }
    if (any(tintParams.rgb != float3(1.0, 1.0, 1.0)))
        base *= tintParams.rgb;
    float3 finalRgb =
        reflectParams.w > 0.5 ? max(base, float3(0.0, 0.0, 0.0)) : clamp(base, 0.0, 1.0);
    if (result.a < 0.0 && palette == 0)
        result.a *= lerp(1.0, facetGain(result.rgb, finalRgb), visibility);
    else
        result.rgb = lerp(result.rgb, finalRgb, visibility);
    return result;
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    float4 result = shadeField(input);
    if (fxScale.x > 0.5 && reflectParams.w > 0.5)
        result.rgb = sceneLinear(result.rgb);
    return result;
}
