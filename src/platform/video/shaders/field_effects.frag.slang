import color_space;
import light_coverage;
import shader_noise;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D texDepth;

[[vk::binding(0, 3)]]
cbuffer FieldUbo
{
    float4 srcRect;
    float4 maskRect;
    float4 params;        // flags, guest animation frame, normalized ground anchor
    float4 camera;
};

[[vk::binding(1, 3)]]
cbuffer FieldModUbo
{
    float4 fogParams;
    float4 tintParams;    // rgb = albedo tint, w = linear input
    float4 reflectParams; // x=strength, y=ripple, z=zone_mask (bit0=water, bit1=wet_floor), w=hdr_active
    float4 styleParams;   // x=weather_mode, y=color_grade, z=time_variant, w=depth_fog_scale
    float4 fxScale;       // x=diorama_details, y=scene_detail, z=water_effects, w=ambient_particles
    float4 ambientTint;   // linear RGB shade filter, w=present
    float4 keyTint;       // linear RGB light filter, w=present
};

#include "light_surface.slang"
#include "depth_normals.slang"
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
    float2 pCell = floor(p) + 0.5;
    int2 srcMin = int2(srcRect.xy);
    int2 srcMax = max(int2(srcRect.xy + srcRect.zw) - int2(1, 1), srcMin);
    int2 fragPx = clamp(int2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    float2 invSceneSize = 1.0 / max(float2(texSize2D(scene)), float2(1.0, 1.0));
    float2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + float2(0.5, 0.5),
                           srcRect.xy + srcRect.zw - float2(0.5, 0.5)) *
                     invSceneSize;
    float4 result = scene.SampleLevel(sceneUv, 0.0);
    result.rgb = fieldRgb(result.rgb);
    float4 tag = surface(pCell);
    if (tag.a < 0.1)
        return result;

    float aR = surfaceClamped(pCell + float2( 1.0,  0.0)).a;
    float aL = surfaceClamped(pCell + float2(-1.0,  0.0)).a;
    float aD = surfaceClamped(pCell + float2( 0.0,  1.0)).a;
    float aU = surfaceClamped(pCell + float2( 0.0, -1.0)).a;
    float minNeighborA = min(min(aR, aL), min(aD, aU));
    if (minNeighborA < 0.1)
        return result;

    float3 base = result.rgb;
    float visibility = smoothstep(0.04, 0.20, max3(base));
    int flags = int(params.x);
    int region = flags & 15;
    float t = params.y / 30.0;
    int palette = styleParams.y > 0.5 ? int(styleParams.y + 0.5) : ((flags >> 11) & 7);
    float sunPhase = camera.w;
    float sunSin = sunPhase >= 0.0 ? sin(sunPhase * kTwoPi) : 1.0;
    bool spellEmit = abs(tag.a - (253.0 / 255.0)) <= 0.003;
    bool actor = tag.a < 0.9;
    bool ground = tag.a > 0.98 && !spellEmit;
    float2 maskToSrc = srcRect.zw / max(maskRect.zw, float2(1.0, 1.0));
    float outScale = max(maskToSrc.y, 1.0);
    float aa = 1.0 / outScale;
    float sizeScale = clamp(pow(outScale, -0.55), 0.22, 1.0);

    bool interiorGround = ground && minNeighborA > 0.98 &&
                          pCell.x >= 1.0 && pCell.y >= 1.0 &&
                          pCell.x < maskRect.z - 1.0 && pCell.y < maskRect.w - 1.0;
    if ((flags & 32768) != 0 && interiorGround)
        base = max(base + (detail(fragPx, srcMin, srcMax, base) - base) * fxScale.y,
                   float3(0.0, 0.0, 0.0));
    bool doDaylight = ((flags & 65536) != 0) && sunPhase >= 0.0;
    if (palette != 0 || doDaylight)
    {
        float dayMix = 0.0;
        if (doDaylight)
        {
            float emitLin = smoothEmitEnergy(p);
            float pixelGlow = smoothstep(0.28, 0.85, max3(base));
            float protect = smoothstep(0.05, 0.55, emitLin) * pixelGlow;
            float coreGlow =
                smoothstep(0.72, 0.98, max3(base)) * smoothstep(0.008, 0.12, emitLin);
            dayMix = (actor ? 0.62 : 1.0) * (1.0 - max(protect, coreGlow * 0.85));
        }
        // Grade the palette at paper white, retaining the relative energy of bright sources.
        float scale = fxScale.x > 0.5 ? max(max3(base), 1.0) : 1.0;
        base = gradeAndDaylight(base / scale, palette, sunPhase, sunSin, dayMix) * scale;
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

    float2 cam = camera.xy;
    float yaw = camera.z;
    int mode = styleParams.x > 0.5 ? int(styleParams.x + 0.5) : ((flags >> 8) & 7);

    if ((flags & 64) != 0 && (fxScale.x < 0.5 || ground))
        base = max(base + (water(pCell, t, base, maskToSrc) - base) * fxScale.z,
                   float3(0.0, 0.0, 0.0));
    int reflMask = int(reflectParams.z + 0.5);
    if (reflectParams.x > 0.001 && reflMask > 0 && ground)
        base = planarReflection(pCell, t, base, maskToSrc, reflectParams.x, reflectParams.y,
                                reflMask);
    if ((flags & 16) != 0 && !(mode == 4 && region == 2) && (fxScale.x < 0.5 || ground))
        base += particles(p, t, region, cam, yaw, aa, sizeScale) * fxScale.w;
    if (mode != 0 && (fxScale.x < 0.5 || !spellEmit))
        base += weather(p, t, mode, cam, yaw, aa, sizeScale);

    if (fogParams.a > 0.001 && (fxScale.x < 0.5 || !spellEmit))
    {
        // Inigo Quilez analytic exponential height + depth fog with Mie sun/moon in-scattering.
        float heightBias = exp(-max(1.0 - vUv.y, 0.0) * 1.15);
        float fogAmt = fogParams.a * clamp(0.25 + 0.75 * heightBias, 0.25, 1.0);
        float depth = sampleViewDepth(p);
        if (fxScale.x > 0.5 && styleParams.w > 0.0)
        {
            // Both focus and aerial perspective follow the same visible floor plane.
            float2 at = params.zw * maskRect.zw;
            float2 dx = float2(8.0, 0.0);
            float floorZ = groundDepth(sampleViewDepth(at - dx), sampleViewDepth(at),
                                       sampleViewDepth(at + dx));
            float relativeZ = floorZ > 0.0 ? depth / floorZ - 1.0 : 0.0;
            float optical = max(relativeZ - 0.025, 0.0) * fogParams.a * (1.45 + 0.55 * heightBias);
            fogAmt = (1.0 - exp2(-optical * kLog2E)) * (1.0 - smoothstep(0.01, 0.22, max3(tag.rgb)));
        }
        else if (depth > 0.0 && styleParams.w > 0.0)
        {
            float optDepth = depth * fogParams.a * styleParams.w * (0.65 + 0.55 * heightBias);
            fogAmt = max(fogAmt * 0.45, 1.0 - exp2(-optDepth * kLog2E));
        }
        float3 fogCol = fogParams.rgb;
        if (doDaylight)
        {
            float sunHorizon = pow(clamp(1.0 - abs(vUv.y - 0.18) * 1.8, 0.0, 1.0), 4.0);
            float3 scatterCol = sunSin > -0.15
                                    ? float3(1.0, 0.86, 0.62)
                                    : float3(0.55, 0.66, 0.88);
            float scatterGain = sunSin > -0.15 ? 0.28 : 0.16;
            fogCol = lerp(fogCol, scatterCol, sunHorizon * scatterGain);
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
    if (any(tintParams.rgb != float3(1.0, 1.0, 1.0)))
        base *= tintParams.rgb;
    float3 finalRgb =
        reflectParams.w > 0.5 ? max(base, float3(0.0, 0.0, 0.0)) : clamp(base, 0.0, 1.0);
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
