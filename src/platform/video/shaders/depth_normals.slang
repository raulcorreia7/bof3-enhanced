// Shared view-depth sampling and multi-scale surface normal reconstruction.
// Requires Sampler2D texDepth, float4 maskRect, color_space, and light_surface.slang.

float sampleViewDepth(float2 p)
{
    int2 sz = texSize2D(texDepth);
    float2 local = clamp(p, float2(0.0, 0.0), max(maskRect.zw - 1.0, float2(0.0, 0.0)));
    int2 c = clamp(int2(maskRect.xy + local), int2(0, 0), sz - int2(1, 1));
    return texDepth.Load(int3(c, 0)).r;
}

float depthSlope(float lo, float center, float hi)
{
    // Opposite edges of a silhouette belong to different receivers.
    float limit = center * 0.025;
    float left = center - lo;
    float right = hi - center;
    bool lowValid = lo > 0.0 && abs(left) < limit;
    bool highValid = hi > 0.0 && abs(right) < limit;
    if (lowValid && highValid)
        return abs(left - right) < center * 0.003 ? (left + right) * 0.5
                                                 : (abs(left) < abs(right) ? left : right);
    return lowValid ? left : (highValid ? right : 0.0);
}

float3 reconstructDepthNormal(float2 p, float dC, float focal)
{
    float dR = sampleViewDepth(p + float2(1.0, 0.0));
    float dL = sampleViewDepth(p + float2(-1.0, 0.0));
    float dD = sampleViewDepth(p + float2(0.0, 1.0));
    float dU = sampleViewDepth(p + float2(0.0, -1.0));
    float2 slope = float2(depthSlope(dL, dC, dR), depthSlope(dU, dC, dD)) / max(dC, 1e-3);
    // Cross product of the view-space tangents to Z * ((p - centre) / focal, 1).
    return safeNormalize(float3(-focal * slope, 1.0 + dot(p - 0.5 * maskRect.zw, slope)),
                         float3(0.0, 0.0, 1.0));
}

// Edge-preserving 3x3 Scharr luminance normal synthesis (eliminates duplicate kernels).
float3 synthesizeScharrNormal(Sampler2D sceneTex, int2 fragPx, int2 srcMin, int2 srcMax,
                              float attenMul, out float outNormVar)
{
    float tl = luma709(sceneTex.Load(int3(clamp(fragPx + int2(-1, -1), srcMin, srcMax), 0)).rgb);
    float tc = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, -1), srcMin, srcMax), 0)).rgb);
    float tr = luma709(sceneTex.Load(int3(clamp(fragPx + int2(1, -1), srcMin, srcMax), 0)).rgb);
    float ml = luma709(sceneTex.Load(int3(clamp(fragPx + int2(-1, 0), srcMin, srcMax), 0)).rgb);
    float mr = luma709(sceneTex.Load(int3(clamp(fragPx + int2(1, 0), srcMin, srcMax), 0)).rgb);
    float bl = luma709(sceneTex.Load(int3(clamp(fragPx + int2(-1, 1), srcMin, srcMax), 0)).rgb);
    float bc = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, 1), srcMin, srcMax), 0)).rgb);
    float br = luma709(sceneTex.Load(int3(clamp(fragPx + int2(1, 1), srcMin, srcMax), 0)).rgb);
    float gx = (3.0 * tl + 10.0 * ml + 3.0 * bl) - (3.0 * tr + 10.0 * mr + 3.0 * br);
    float gy = (3.0 * tl + 10.0 * tc + 3.0 * tr) - (3.0 * bl + 10.0 * bc + 3.0 * br);
    float edgeMag = length(float2(gx, gy));
    outNormVar = clamp(edgeMag * edgeMag * 0.18, 0.0, 0.42);
    float edgeAtten = 1.0 / (1.0 + edgeMag * attenMul);
    return safeNormalize(float3(float2(gx, gy) * (0.28 * edgeAtten), 1.0), float3(0.0, 0.0, 1.0));
}

float3 synthesizeWideMacroNormal(Sampler2D sceneTex, int2 fragPx, int2 srcMin, int2 srcMax)
{
    float wl = luma709(sceneTex.Load(int3(clamp(fragPx + int2(-3, 0), srcMin, srcMax), 0)).rgb);
    float wr = luma709(sceneTex.Load(int3(clamp(fragPx + int2(3, 0), srcMin, srcMax), 0)).rgb);
    float wu = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, -3), srcMin, srcMax), 0)).rgb);
    float wd = luma709(sceneTex.Load(int3(clamp(fragPx + int2(0, 3), srcMin, srcMax), 0)).rgb);
    return safeNormalize(float3(float2(wl - wr, wu - wd) * 1.4, 1.0), float3(0.0, 0.0, 1.0));
}

float3 sampleSpriteSilhouetteNormal(float2 p, float sx, float sy)
{
    float sL = surface(p + float2(-2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
    float sR = surface(p + float2(2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
    float sU = surface(p + float2(0.0, -2.5)).a < 0.9 ? 1.0 : 0.0;
    float sD = surface(p + float2(0.0, 2.5)).a < 0.9 ? 1.0 : 0.0;
    return safeNormalize(float3((sL - sR) * sx, (sU - sD) * sy, 1.0), float3(0.0, 0.0, 1.0));
}
