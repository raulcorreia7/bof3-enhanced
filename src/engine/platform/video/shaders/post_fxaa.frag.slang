import post_common;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 2)]]
Sampler2D texCoverage;

float edgeLuma(bool glass, float3 rgb)
{
    return luma601(glass ? paintedRgb(sceneRgb(rgb)) : rgb);
}

float probeLuma(PostBounds b, float2 pos, bool glass)
{
    if (glass)
        return luma601(sampleFacet(texSrc, pos, b.minTexel, b.maxTexel));
    return luma601(SampleClampedPos(b, pos));
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    float4 center = SamplePaint(b);
    bool glass = center.a < 0.0;
    float lumaM = edgeLuma(glass, center.rgb);
    float lumaN = edgeLuma(glass, SampleClamped(b, float2( 0.0, -1.0)));
    float lumaS = edgeLuma(glass, SampleClamped(b, float2( 0.0,  1.0)));
    float lumaW = edgeLuma(glass, SampleClamped(b, float2(-1.0,  0.0)));
    float lumaE = edgeLuma(glass, SampleClamped(b, float2( 1.0,  0.0)));

    float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaW, lumaE)));
    float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaW, lumaE)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange < max(0.0312, lumaMax * 0.125) || (!glass && !terrainFootprint(texCoverage, vUv)))
    {
        return center;
    }

    float lumaNW = edgeLuma(glass, SampleClamped(b, float2(-1.0, -1.0)));
    float lumaNE = edgeLuma(glass, SampleClamped(b, float2( 1.0, -1.0)));
    float lumaSW = edgeLuma(glass, SampleClamped(b, float2(-1.0,  1.0)));
    float lumaSE = edgeLuma(glass, SampleClamped(b, float2( 1.0,  1.0)));

    float edgeH = abs((lumaNW + lumaSW) - 2.0 * lumaW)
                + abs((lumaN + lumaS) - 2.0 * lumaM) * 2.0
                + abs((lumaNE + lumaSE) - 2.0 * lumaE);
    float edgeV = abs((lumaNW + lumaNE) - 2.0 * lumaN)
                + abs((lumaW + lumaE) - 2.0 * lumaM) * 2.0
                + abs((lumaSW + lumaSE) - 2.0 * lumaS);
    bool isHorizontal = edgeH >= edgeV;

    float luma1 = isHorizontal ? lumaN : lumaW;
    float luma2 = isHorizontal ? lumaS : lumaE;
    float grad1 = abs(luma1 - lumaM);
    float grad2 = abs(luma2 - lumaM);
    bool is1Steeper = grad1 >= grad2;
    float gradScaled = 0.25 * max(grad1, grad2);

    float stepLen = is1Steeper ? -1.0 : 1.0;
    float lumaLocalAvg = is1Steeper ? 0.5 * (luma1 + lumaM) : 0.5 * (luma2 + lumaM);

    float2 curPos = b.pos;
    if (isHorizontal)
        curPos.y += stepLen * 0.5;
    else
        curPos.x += stepLen * 0.5;

    float2 offset = isHorizontal ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float2 pos1 = curPos - offset;
    float2 pos2 = curPos + offset;

    float end1 = probeLuma(b, pos1, glass) - lumaLocalAvg;
    float end2 = probeLuma(b, pos2, glass) - lumaLocalAvg;
    bool reached1 = abs(end1) >= gradScaled;
    bool reached2 = abs(end2) >= gradScaled;

    // Progressive FXAA 3.11 step schedule: 16.5px edge reach in 5 iterations instead of 8.
    static const float kSteps[5] = { 1.0, 1.5, 2.0, 4.0, 8.0 };
    for (int i = 0; i < 5 && !(reached1 && reached2); ++i)
    {
        float2 delta = offset * kSteps[i];
        if (!reached1)
        {
            pos1 -= delta;
            end1 = probeLuma(b, pos1, glass) - lumaLocalAvg;
            reached1 = abs(end1) >= gradScaled;
        }
        if (!reached2)
        {
            pos2 += delta;
            end2 = probeLuma(b, pos2, glass) - lumaLocalAvg;
            reached2 = abs(end2) >= gradScaled;
        }
    }

    float dist1 = isHorizontal ? (b.pos.x - pos1.x) : (b.pos.y - pos1.y);
    float dist2 = isHorizontal ? (pos2.x - b.pos.x) : (pos2.y - b.pos.y);
    bool isDir1 = dist1 < dist2;
    float distFinal = min(dist1, dist2);
    float edgeThickness = max(dist1 + dist2, 1.0);
    float pixelOffset = -distFinal / edgeThickness + 0.5;

    bool isLumaCenterSmaller = lumaM < lumaLocalAvg;
    bool correctVariation = ((isDir1 ? end1 : end2) < 0.0) != isLumaCenterSmaller;
    float finalOffset = correctVariation ? pixelOffset : 0.0;

    float lumaAvg = (2.0 * (lumaN + lumaS + lumaW + lumaE) + (lumaNW + lumaNE + lumaSW + lumaSE)) * (1.0 / 12.0);
    float subpixel1 = clamp(abs(lumaAvg - lumaM) / lumaRange, 0.0, 1.0);
    float subpixel2 = (-2.0 * subpixel1 + 3.0) * subpixel1 * subpixel1;
    finalOffset = max(finalOffset, subpixel2 * subpixel2 * 0.75);

    float2 finalPos = b.pos;
    if (isHorizontal)
        finalPos.y += finalOffset * stepLen;
    else
        finalPos.x += finalOffset * stepLen;
    if (glass)
    {
        float3 rgb = sampleFacet(texSrc, finalPos, b.minTexel, b.maxTexel);
        return float4(sceneLinear(paintedRgb(rgb)), center.a);
    }
    return float4(SampleClampedPos(b, finalPos), 1.0);
}
