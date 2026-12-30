import scene_surface;
import color_space;
import depth_normals;

struct FragmentInput
{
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

struct GroundLight
{
    float4 source; // glass XY, view Z, selected intensity
    float4 foot;   // centre of the receiving plane or volume, view Z, spread
    float4 color;  // linear RGB and glass half-width in logical pixels (zero for a mount)
};

[[vk::binding(1, 3)]]
cbuffer LightSceneModUbo
{
    float4 header; // source count, emissive gain, spell impact, dynamic 3D count
    float4 posRadius[16];
    float4 colorPad[16]; // linear RGB and positive view Z, zero for 2D
    float4 viewParams;   // principal point in mask pixels, focal length, depth valid
    GroundLight ground[3];
};

// An occluder is a silhouette discontinuity. A dark floor can still receive a spell.
float depthBarrier(float2 p, float z)
{
    float4 n = float4(sampleViewDepth(texDepth, maskRect, p + float2(1.0, 0.0)),
                      sampleViewDepth(texDepth, maskRect, p - float2(1.0, 0.0)),
                      sampleViewDepth(texDepth, maskRect, p + float2(0.0, 1.0)),
                      sampleViewDepth(texDepth, maskRect, p - float2(0.0, 1.0)));
    float4 dz = abs(n - z) * step(0.001, n);
    float jump = max(max(dz.x, dz.y), max(dz.z, dz.w));
    static const float kBarrierStart = 0.012;
    return smoothstep(kBarrierStart, kReceiverDepthBreak, jump / z);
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
        if (!inLightView(maskRect, q))
            break;
        float4 m = loadMaskSurface(mask, maskRect, q);
        if (m.a < 0.1)
            return 0.0;
        // A translucent cast can cross the source segment without owning any terrain.
        if (int(m.a * 255.0 + 0.5) == 253)
            continue;
        if (sourceZ > 0.0 && depth > 0.0 && m.a > 0.9)
        {
            float z = sampleViewDepth(texDepth, maskRect, q);
            if (z > 0.0)
            {
                float rayZ = 1.0 / lerp(1.0 / depth, 1.0 / sourceZ, s);
                float bias = rayZ * max(1.0 / viewParams.z, 0.001);
                if (rayZ - z > bias && rayZ - continuousDepth(texDepth, maskRect, q, z) > bias)
                    return 0.0;
                continue;
            }
        }
        if (m.a > 0.90 && m.a < 0.98)
            visibility = min(visibility, 0.35);
        if (m.a > 0.98 && max3(m.rgb) < 0.04)
        {
            float4 tap = scene.Load(int3(int2(srcRect.xy + q * scale), 0));
            if (!matchesSceneSample(tap.a, false))
                continue;
            float value = luma709(tap.rgb);
            float z = depth > 0.0 ? sampleViewDepth(texDepth, maskRect, q) : 0.0;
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

// The mount defines a plane. Suspended glass instead lights the nearby
// geometry inside a finite volume, including beams above ground level.
float3 groundBounce(float2 p, float z, float opacity, bool raised)
{
    float3 bounce = 0.0;
    for (int i = 0; i < 3; ++i)
    {
        GroundLight lamp = ground[i];
        if (lamp.source.w <= 0.0)
            break;
        bool suspended = lamp.color.w > 0.0;
        if (raised && !suspended)
            continue;
        float3 delta = toLocalLight(p, z, lamp.foot, viewParams);
        float radius = lamp.foot.w;
        float r2 = dot(delta, delta) / (radius * radius);
        if (r2 >= 1.0)
            continue;
        float weight = (1.0 - r2) * (1.0 - r2);
        float3 end = lamp.source.xyz;
        if (suspended)
        {
            // Stop the visibility segment at the outside of the glass.
            // A ray to the centre would hit the lantern's own opaque frame.
            static const float kCornerDistance = 1.7320508; // half-diagonal of a cube
            float outside = saturate(kCornerDistance * lamp.color.w / max(length(delta), 0.001));
            end.z = lerp(end.z, z, outside);
            end.xy = lerp(end.xy, p, outside * z / end.z);
            weight *= 1.0 / (1.0 + 4.0 * r2);
        }
        else
        {
            float3 axis = toLocalLight(lamp.foot.xy, lamp.foot.z, lamp.source, viewParams);
            float plane = abs(dot(delta, safeNormalize(axis, float3(0.0, 1.0, 0.0)))) / radius;
            weight *= 1.0 - smoothstep(0.20, 0.44, plane);
        }
        if (weight <= 0.0)
            continue;
        float visibility = sourceVisibility(p, end.xy, length(p - end.xy), z, end.z);
        float density = lerp(min(1.0, 3.0 / radius), 1.0, opacity);
        bounce = max(bounce, lamp.color.rgb * (weight * visibility * lamp.source.w * density));
    }
    static const float kGroundReturn = 1.15;
    return bounce * (kGroundReturn * saturate(header.y));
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
    float2 src = srcRect.xy + input.fragCoord.xy * (srcRect.zw / maskRect.zw);
    float4 paint = scene.Load(int3(int2(src), 0));
    float3 base = matchesSceneSample(paint.a, actorCoverage(material.a)) ? paint.rgb : 0.0;
    float luma = luma709(base);
    float peak = max3(material.rgb);
    float chroma = peak - min(material.r, min(material.g, material.b));
    bool battle = (int(params.w) & 16) != 0;
    // Spectral/chroma-gated automatic light emission: rejects flat neutral white terrain
    // while lifting warm flames, cool crystals, and vivid elemental effects naturally.
    float baseThresh = battle ? smoothstep(0.72, 0.96, peak) : smoothstep(0.62, 0.92, peak);
    float chromaGate = battle ? 1.0 : lerp(0.20, 1.0, smoothstep(0.08, 0.28, chroma));
    float emission = baseThresh * chromaGate;
    if (weightedEmission(material.a))
        emission = peak > 0.0 ? 1.0 : 0.0;
    bool glass = ground[0].color.w > 0.0 || ground[1].color.w > 0.0 || ground[2].color.w > 0.0;
    bool has3D = header.w > 0.5 && viewParams.w > 0.5 && viewParams.z > 0.0;
    float z = (material.a > 0.98 || ((glass || has3D) && material.a > 0.9))
                  ? sampleViewDepth(texDepth, maskRect, input.fragCoord.xy) : 0.0;
    // Dark wood and stone still transport light along the same surface.
    // Black voids and depth breaks remain opaque even beside an emitter.
    static const float kBlackFloor = 0.003;
    static const float kLitFloor = 0.035;
    static const float kBlackPaint = 0.012;
    static const float kLitPaint = 0.085;
    float opacity = z > 0.0 ? max(depthBarrier(input.fragCoord.xy, z),
                                   1.0 - smoothstep(kBlackFloor, kLitFloor, luma))
                            : 1.0 - smoothstep(kBlackPaint, kLitPaint, luma);
    if (material.a < 0.9)
    {
        // An actor blocks the same fraction of each ray in every palette.
        static const float kActorOpacity = 0.32;
        opacity = kActorOpacity;
        if (has3D)
            z = spriteSupportDepth(mask, texDepth, maskRect, input.fragCoord.xy,
                                   decodeLegacyPositiveActorHeight(material.a));
    }
    else if (material.a < kGroundCoverage)
    {
        static const float kPropOpacity = 0.065;
        opacity = max(opacity, kPropOpacity);
    }
    // A broad spell contributes along a segment. Bound its density without
    // turning a bright ribbon into an opaque wall in the cascade field.
    static const float kBattleAttenuation = 0.32;
    bool spell = int(round(material.a * 255.0)) == kSpellCoverage;
    bool mounted = material.a >= kRaisedCoverage && material.a < kGroundCoverage && !spell;
    float battleAtten = battle && !mounted ? kBattleAttenuation : 1.0;
    float3 emitLinear = srgbToLinear(material.rgb) * emission * battleAtten * max(header.y, 0.0);
    emitLinear *= windowTransmission(material);
    if (spell)
    {
        opacity = min(opacity, 0.05);
        emitLinear *= (battle ? 1.0 + 0.65 * header.z : 1.0) * 0.25;
    }
    float outOpacity = spell ? opacity : max(opacity, emission);
    if (ground[0].source.w > 0.0 && (material.a == 1.0 || (glass && mounted)) &&
        peak == 0.0 && z > 0.0 && opacity < 0.995)
    {
        static const float kRsmAlbedoFloor = 0.12;
        static const float kRsmAlbedoTintWeight = 0.65;
        static const float kRsmMinReflectance = 0.35;
        float3 floorAlb = srgbToLinear(base);
        float floorPeak = max3(floorAlb);
        float3 bounceTint =
            lerp(float3(1.0, 1.0, 1.0), floorAlb / max(floorPeak, kRsmAlbedoFloor),
                 kRsmAlbedoTintWeight) *
            (kRsmMinReflectance + (1.0 - kRsmMinReflectance) * floorPeak);
        emitLinear = groundBounce(input.fragCoord.xy, z, opacity, mounted) * bounceTint;
    }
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
