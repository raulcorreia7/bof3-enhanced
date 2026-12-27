import post_common;
import color_space;

float2 WarpUv(float2 uv)
{
    float2 centered = uv * 2.0 - 1.0;
    float2 offset = centered.yx / float2(6.5, 5.2);
    centered = centered + centered * offset * offset;
    return centered * 0.5 + 0.5;
}

float3 SampleLinear(PostBounds b, float2 uv)
{
    return pow(displayRgb(SampleClampedUv(b, uv)), 2.2);
}

float3 SampleHorizRow(PostBounds b, float2 base, float du, float wM2, float wM1, float w0, float wP1, float wP2,
                      float invWSum)
{
    float3 cM2 = SampleLinear(b, base + float2(-2.0 * du, 0.0));
    float3 cM1 = SampleLinear(b, base + float2(-1.0 * du, 0.0));
    float3 c0  = SampleLinear(b, base);
    float3 cP1 = SampleLinear(b, base + float2( 1.0 * du, 0.0));
    float3 cP2 = SampleLinear(b, base + float2( 2.0 * du, 0.0));
    return (cM2 * wM2 + cM1 * wM1 + c0 * w0 + cP1 * wP1 + cP2 * wP2) * invWSum;
}

float3 SlotMask(float2 fragCoord)
{
    int x = int(fragCoord.x);
    int y = int(fragCoord.y);
    int stagger = ((x / 3) & 1) * 2;
    float slotLine = ((y + stagger) & 3) == 0 ? 0.86 : 1.0;
    int triad = x % 3;
    float3 rgbMask = select(int3(triad, triad, triad) == int3(0, 1, 2),
                            float3(1.12, 1.12, 1.12),
                            float3(0.78, 0.78, 0.78));
    return rgbMask * slotLine;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    float2 uv = WarpUv(vUv);
    if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0)))
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    PostBounds b = ComputePostBounds(vUv);
    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    float du = 1.0 / dispW;
    float dv = 1.0 / dispH;

    // Hoist horizontal Gaussian kernel weights once across all three scanline rows.
    float fx = frac(uv.x * dispW) - 0.5;
    static const float hardPix = -2.6;
    float wM2 = exp2(hardPix * (fx + 2.0) * (fx + 2.0));
    float wM1 = exp2(hardPix * (fx + 1.0) * (fx + 1.0));
    float w0  = exp2(hardPix * fx * fx);
    float wP1 = exp2(hardPix * (fx - 1.0) * (fx - 1.0));
    float wP2 = exp2(hardPix * (fx - 2.0) * (fx - 2.0));
    float invWSum = 1.0 / max(wM2 + wM1 + w0 + wP1 + wP2, 1e-4);

    float2 rowBase = float2(uv.x, (floor(uv.y * dispH) + 0.5) * dv);
    if (params.w > 0.5)
        rowBase.x = (floor(uv.x * dispW) + 0.5) * du;
    float3 rowPrev = SampleHorizRow(b, rowBase - float2(0.0, dv), du, wM2, wM1, w0, wP1, wP2, invWSum);
    float3 rowCurr = SampleHorizRow(b, rowBase, du, wM2, wM1, w0, wP1, wP2, invWSum);
    float3 rowNext = SampleHorizRow(b, rowBase + float2(0.0, dv), du, wM2, wM1, w0, wP1, wP2, invWSum);

    float fy = frac(uv.y * dispH) - 0.5;
    float luma = luma601(rowCurr);
    float hardScan = lerp(-9.5, -5.5, saturate(luma));
    float wPrev = exp2(hardScan * (fy + 1.0) * (fy + 1.0));
    float wCurr = exp2(hardScan * fy * fy);
    float wNext = exp2(hardScan * (fy - 1.0) * (fy - 1.0));
    float3 beam = rowPrev * wPrev + rowCurr * wCurr + rowNext * wNext;

    float convShift = 0.25 * du;
    float3 convR = SampleLinear(b, uv + float2( convShift, 0.0));
    float3 convB = SampleLinear(b, uv + float2(-convShift, 0.0));
    beam.r = lerp(beam.r, convR.r * wCurr, 0.12);
    beam.b = lerp(beam.b, convB.b * wCurr, 0.12);

    float2 density = rasterDensity();
    float scan = rasterVisibility(density.y, 1.5, 3.5);
    float mask = rasterVisibility(min(density.x, density.y), 2.5, 4.5);
    if (params.w > 0.5)
        beam = lerp(rowCurr, beam, scan);
    float3 masked = beam * SlotMask(fragCoord.xy) * 1.32;
    masked = lerp(beam, masked, mask);

    float2 edge = min(uv, 1.0 - uv) * float2(26.0, 20.0);
    float bezel = clamp(min(edge.x, edge.y), 0.0, 1.0);
    float2 centered = uv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.10, 0.80, 1.0);

    return float4(pow(displayRgb(masked * vignette * bezel), 1.0 / 2.2), 1.0);
}
