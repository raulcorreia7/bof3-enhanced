module ao_gtao;

import color_space;
import depth_normals;
import scene_surface;

// Pure engine-core GTAO horizon ambient occlusion (4 fixed axes to prevent scroll shimmer)
// and depthless mask-occlusion fallback. Zero global bindings.

static const float kGtaoWaterSlopeTol = 0.018;
static const float kGtaoSolidSlopeTol = 0.002;

float horizonOccluder(float d, float center, float radius, float span, bool modern)
{
    if (d <= 0.0)
        return 0.0;
    float dz = max(center - d - center * 0.001, 0.0);
    float atten = 1.0 - smoothstep(radius, radius * 3.5, dz);
    if (modern)
    {
        float dz2 = dz * dz;
        return (dz2 / max(dz2 + span * span, 1e-8)) * atten;
    }
    return dz * rsqrt(dz * dz + span * span) * atten;
}

// Opposing-slice horizon visibility in linear view depth using 4 fixed axes.
public float evalHorizonGtao(Sampler2D texDepth, float4 maskRect, float2 p, float centerDepth,
                             float aoRadiusScale, float focalPixels, bool modern, bool water)
{
    static const float2 axes[4] = {
        float2(1.0, 0.0), float2(0.707107, 0.707107),
        float2(0.0, 1.0), float2(-0.707107, 0.707107)
    };
    float occ = 0.0;
    float aoRadiusMul = aoRadiusScale > 0.0 ? clamp(aoRadiusScale, 0.5, 2.0) : 1.0;
    float continuity = water ? 1.982 : 1.998;
    float slopeTol = water ? kGtaoWaterSlopeTol : kGtaoSolidSlopeTol;
    float radiusScale = max(centerDepth * 0.08 * aoRadiusMul, 1e-3);
    for (int i = 0; i < 4; ++i)
    {
        float2 dir = axes[i];
        float maxSinPos = 0.0;
        float maxSinNeg = 0.0;
        for (int s = 1; s <= 2; ++s)
        {
            float dist = float(s) * 2.0 * aoRadiusMul;
            float2 offset = round(dir * dist);
            float realDist = modern ? length(offset) : dist;
            if (modern && realDist < 0.5)
                continue;
            float span = realDist * centerDepth / max(focalPixels, 1.0);
            if (water && (!inLightView(maskRect, p + offset) || !inLightView(maskRect, p - offset)))
                continue;
            float dPos = sampleViewDepth(texDepth, maskRect, p + offset);
            float dNeg = sampleViewDepth(texDepth, maskRect, p - offset);
            if (dPos > 0.0 && dNeg > 0.0)
            {
                if (modern ? (abs(centerDepth / dPos + centerDepth / dNeg - 2.0) <= slopeTol)
                           : (dPos + dNeg >= centerDepth * continuity))
                    continue;
            }
            maxSinPos = max(maxSinPos, horizonOccluder(dPos, centerDepth, radiusScale, span, modern));
            maxSinNeg = max(maxSinNeg, horizonOccluder(dNeg, centerDepth, radiusScale, span, modern));
        }
        occ += 0.5 * (maxSinPos + maxSinNeg);
    }
    return min(occ * 0.07, 0.28);
}

// Depthless mask-occlusion fallback for basic GPUs and depthless conformance tests.
public float evalDepthlessOcclusion(Sampler2D scene, Sampler2D mask, float4 srcRect,
                                    float4 maskRect, float2 p, float3 base, float2 maskToSrc,
                                    float aoStrength)
{
    static const float2 dirs[8] = {
        float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0, -1.0), float2( 0.0,  1.0),
        float2( 0.7071, -0.7071), float2(-0.7071, -0.7071),
        float2( 0.7071,  0.7071), float2(-0.7071,  0.7071)
    };
    float baseLuma = luma709(base);
    float darkGate = smoothstep(0.05, 0.22, baseLuma);
    if (darkGate <= 0.001)
        return 0.0;

    float shade = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        float2 d = dirs[i];
        float radialW = (i < 4) ? 1.0 : 0.65;
        for (int r = 1; r <= 2; ++r)
        {
            float dist = float(r) * 1.25;
            float2 q = p + d * dist;
            float tag = loadMaskSurface(mask, maskRect, q).a;
            if (tag < 0.1 || tag > 0.98)
                continue;

            float w = radialW * (r == 1 ? 1.0 : 0.50);
            if (tag > 0.9)
            {
                float qLuma = luma709(sampleSceneColorAt(scene, srcRect, q, maskToSrc));
                float edgeAtten = smoothstep(0.08, 0.30, qLuma);
                shade += 0.026 * w * edgeAtten;
            }
            else if (d.y <= 0.1)
            {
                float height = decodeLegacyPositiveActorHeight(tag);
                float footWeight = 1.0 - smoothstep(0.0, 5.0, height);
                shade += 0.052 * w * footWeight;
            }
        }
    }
    return min(shade, 0.18) * darkGate * max(aoStrength, 0.0);
}
