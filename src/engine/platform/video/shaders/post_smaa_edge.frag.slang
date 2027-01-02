import post_common;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 2)]]
Sampler2D texDepth;

[[vk::binding(1, 3)]]
cbuffer DepthRectUbo
{
    float4 depthRect;
};

float sampleDepth(float2 normUv, int2 depthMax)
{
    float2 px = depthRect.xy + clamp(normUv * depthRect.zw, float2(0.0, 0.0), depthRect.zw - 1.0);
    int2 c = clamp(int2(px), int2(0, 0), depthMax);
    return texDepth.Load(int3(c, 0)).r;
}

float edgeLuma(bool glass, float3 rgb)
{
    return luma709(glass ? paintedRgb(sceneRgb(rgb)) : rgb);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    static const float threshold = 0.08;
    static const float localContrastFactor = 2.0;

    float4 center = SamplePaint(b);
    bool glass = center.a < 0.0;
    float lC = edgeLuma(glass, center.rgb);
    float lL = edgeLuma(glass, SampleClamped(b, float2(-1.0,  0.0)));
    float lT = edgeLuma(glass, SampleClamped(b, float2( 0.0, -1.0)));

    float dL = abs(lC - lL);
    float dT = abs(lC - lT);
    float2 edges = step(float2(threshold, threshold), float2(dL, dT));
    float2 depthEdges = float2(0.0, 0.0);

    // Depth-aware edge detection aligned to page & widescreen overscan (guarded for depth > 0.0).
    int2 depthMax = max(texSize2D(texDepth) - int2(1, 1), int2(0, 0));
    float2 invSrcSpan = 1.0 / max(srcRect.zw, float2(1.0, 1.0));
    float2 normUv = (b.pos - srcRect.xy) * invSrcSpan;
    float zC = sampleDepth(normUv, depthMax);
    if (zC > 0.0)
    {
        float zL = sampleDepth(normUv + float2(-invSrcSpan.x, 0.0), depthMax);
        float zT = sampleDepth(normUv + float2(0.0, -invSrcSpan.y), depthMax);
        float zThresh = max(zC * 0.06, 1e-3);
        if (zL > 0.0 && abs(zC - zL) > zThresh)
            depthEdges.x = 1.0;
        if (zT > 0.0 && abs(zC - zT) > zThresh)
            depthEdges.y = 1.0;
    }

    if (edges.x + edges.y + depthEdges.x + depthEdges.y == 0.0)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    if (edges.x + edges.y > 0.0)
    {
        float lR  = edgeLuma(glass, SampleClamped(b, float2( 1.0,  0.0)));
        float lB  = edgeLuma(glass, SampleClamped(b, float2( 0.0,  1.0)));
        float lLL = edgeLuma(glass, SampleClamped(b, float2(-2.0,  0.0)));
        float lTT = edgeLuma(glass, SampleClamped(b, float2( 0.0, -2.0)));

        float maxDelta = max(max(dL, dT), max(abs(lC - lR), abs(lC - lB)));
        maxDelta = max(maxDelta, max(abs(lL - lLL), abs(lT - lTT)));
        edges *= step(float2(maxDelta, maxDelta), localContrastFactor * float2(dL, dT));
    }
    return float4(max(edges, depthEdges), 0.0, 1.0);
}
