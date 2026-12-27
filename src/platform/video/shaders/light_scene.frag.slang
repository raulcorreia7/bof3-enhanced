import light_coverage;
import color_space;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D texDepth;

[[vk::binding(0, 3)]]
cbuffer LightUbo
{
    float4 srcRect;
    float4 maskRect;
    float4 params;
};

[[vk::binding(1, 3)]]
cbuffer LightSceneModUbo
{
    float4 header; // source count, emissive gain, spell impact, selected 3D count
    float4 posRadius[16];
    float4 colorPad[16]; // linear RGB and positive view Z, zero for 2D
    float4 viewParams;   // principal point in mask pixels, focal length, depth valid
};

#include "light_surface.slang"
#include "depth_normals.slang"

// An occluder is a silhouette discontinuity. A dark floor can still receive a spell.
float depthBarrier(float2 p, float z)
{
    float4 n = float4(sampleViewDepth(p + float2(1.0, 0.0)), sampleViewDepth(p - float2(1.0, 0.0)),
                  sampleViewDepth(p + float2(0.0, 1.0)), sampleViewDepth(p - float2(0.0, 1.0)));
    float4 dz = abs(n - z) * step(0.001, n);
    float jump = max(max(dz.x, dz.y), max(dz.z, dz.w));
    return smoothstep(0.028, 0.080, jump / z);
}

// A radial source may straddle a wall before the first cascade ray is traced.
// Test the segment in logical pixels, with a bounded cost even for a full-screen flash.
float sourceVisibility(float2 receiver, float2 source, float distancePx, float depth, float sourceZ)
{
    int steps = min(8, int(distancePx / 4.0));
    float2 scale = srcRect.zw / maskRect.zw;
    float visibility = 1.0;
    for (int j = 1; j <= steps; ++j)
    {
        float s = float(j) / float(steps + 1);
        float2 q = lerp(receiver, source, s);
        if (!inLightView(q))
            break;
        float4 m = surface(q);
        if (m.a < 0.1)
            return 0.0;
        if (sourceZ > 0.0 && depth > 0.0 && m.a > 0.9 && int(m.a * 255.0 + 0.5) != 253)
        {
            float z = sampleViewDepth(q);
            if (z > 0.0)
            {
                float rayZ = 1.0 / lerp(1.0 / depth, 1.0 / sourceZ, s);
                float bias = rayZ * max(1.0 / viewParams.z, 0.001);
                if (rayZ - z > bias && rayZ - continuousDepth(q, z) > bias)
                    return 0.0;
                continue;
            }
        }
        if (m.a > 0.90 && m.a < 0.98)
            visibility = min(visibility, 0.35);
        if (m.a > 0.98 && max3(m.rgb) < 0.04)
        {
            float value = luma709(scene.Load(int3(int2(srcRect.xy + q * scale), 0)).rgb);
            float z = depth > 0.0 ? sampleViewDepth(q) : 0.0;
            if (z > 0.0)
                visibility = min(visibility, smoothstep(0.94, 0.99, z / depth));
            visibility = min(visibility, z > 0.0 ? smoothstep(0.003, 0.034, value)
                                                  : smoothstep(0.012, 0.07, value));
        }
        if (visibility <= 0.001)
            break;
    }
    return visibility;
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    float4 material = mask.Load(int3(int2(maskRect.xy + input.fragCoord.xy), 0));
    // UI/overlay/empty pixels strictly block radiance and never emit light.
    if (material.a < 0.1)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float3 base = scene.Load(int3(int2(srcRect.xy + input.vUv * srcRect.zw), 0)).rgb;
    float luma = luma709(base);
    float peak = max3(material.rgb);
    float chroma = peak - min(material.r, min(material.g, material.b));
    bool battle = (int(params.w) & 16) != 0;
    // Spectral/chroma-gated automatic light emission: rejects flat neutral white terrain
    // while lifting warm flames, cool chrysm, and vivid elemental effects naturally.
    float baseThresh = battle ? smoothstep(0.72, 0.96, peak) : smoothstep(0.62, 0.92, peak);
    float chromaGate = battle ? 1.0 : lerp(0.20, 1.0, smoothstep(0.08, 0.28, chroma));
    float emission = baseThresh * chromaGate;
    if (weightedEmission(material.a))
        emission = peak > 0.0 ? 1.0 : 0.0;
    bool has3D = header.w > 0.5 && viewParams.w > 0.5 && viewParams.z > 0.0;
    float z = (material.a > 0.98 || (has3D && material.a > 0.9))
                  ? sampleViewDepth(input.fragCoord.xy) : 0.0;
    float opacity = z > 0.0 ? max(depthBarrier(input.fragCoord.xy, z), 1.0 - smoothstep(0.003, 0.045, luma))
                            : 1.0 - smoothstep(0.012, 0.16, luma);
    if (material.a < 0.9)
    {
        opacity = max(opacity, 0.24);
        if (has3D)
            z = spriteSupportDepth(input.fragCoord.xy, clamp(actorHeight(material.a), 0.0, 60.0));
    }
    else if (material.a < 0.98)
        opacity = max(opacity, 0.34);
    // Convert emission strictly into linear light space and attenuate battle spell radiance.
    float battleAtten = battle ? 0.25 : 1.0;
    float3 emitLinear = srgbToLinear(material.rgb) * emission * battleAtten * max(header.y, 0.0);
    bool spell = int(material.a * 255.0 + 0.5) == 253;
    if (battle && spell)
        emitLinear *= 1.0 + 0.65 * header.z;
    float outOpacity = max(opacity, spell ? peak : emission);
    if (header.x > 0.5 && opacity < 0.995)
    {
        float2 maskPos = input.fragCoord.xy;
        int count = min(int(header.x + 0.5), 16);
        for (int i = 0; i < count; ++i)
        {
            float4 pr = posRadius[i];
            float d = length(maskPos - pr.xy);
            float sourceZ = has3D && i < int(header.w + 0.5) ? colorPad[i].w : 0.0;
            float range = d;
            if (sourceZ > 0.0 && z > 0.0)
                range = length(toLocalLight(maskPos, z, float4(pr.xy, sourceZ, pr.z), viewParams));
            if (range < pr.z && pr.w > 0.0)
            {
                float f = 1.0 - range / max(pr.z, 1.0);
                float falloff = f * f * sourceVisibility(maskPos, pr.xy, d, z, sourceZ);
                // The integral of the quadratic falloff over a radial path is radius / 3.
                // Opaque receivers see a single sample. Open space integrates the whole path.
                float density = lerp(min(1.0, 3.0 / max(pr.z, 1.0)), 1.0, outOpacity);
                emitLinear += colorPad[i].rgb * (pr.w * falloff * density * battleAtten);
            }
        }
    }
    return float4(emitLinear, outOpacity);
}
