import post_common;
import color_space;
import material_crystal_lava;

[[vk::binding(1, 2)]]
Sampler2D texEdges;
[[vk::binding(2, 2)]]
Sampler2D texCoverage;

// Intel CMAA2-inspired Z/L/U-shape aware anti-aliasing blend pass.
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float4 center = SamplePaint(b);
    float3 c = center.rgb;
    float2 edgeSize = max(float2(texSize2D(texEdges)), float2(1.0, 1.0));
    float2 invEdge = 1.0 / edgeSize;
    float2 uvMin = 0.5 * invEdge;
    float2 uvMax = 1.0 - uvMin;

    float2 eC = texEdges.SampleLevel(clamp(vUv, uvMin, uvMax), 0.0).rg;
    float2 eL = texEdges.SampleLevel(clamp(vUv + float2(-invEdge.x, 0.0), uvMin, uvMax), 0.0).rg;
    float2 eT = texEdges.SampleLevel(clamp(vUv + float2(0.0, -invEdge.y), uvMin, uvMax), 0.0).rg;

    float hEdge = eC.x + eL.x;
    float vEdge = eC.y + eT.y;
    if (hEdge + vEdge <= 0.01)
        return center;
    if (center.a >= 0.0 && !terrainFootprint(texCoverage, vUv))
        return center;

    float2 eR = texEdges.SampleLevel(clamp(vUv + float2(invEdge.x, 0.0), uvMin, uvMax), 0.0).rg;
    float2 eB = texEdges.SampleLevel(clamp(vUv + float2(0.0, invEdge.y), uvMin, uvMax), 0.0).rg;

    // Identify Z/L-shape corners where perpendicular edges meet for extra diagonal smoothing.
    float zShape = (eR.y + eB.x + eT.x + eL.y) > 1.5 ? 0.35 : 0.22;
    float2 axis = hEdge > vEdge ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float3 a = SampleClamped(b, -axis);
    float3 bTap = SampleClamped(b, axis);
    float weight = clamp(max(hEdge, vEdge) * zShape, 0.0, 0.45);
    if (center.a < 0.0)
    {
        float3 pair = (paintedRgb(sceneRgb(a)) + paintedRgb(sceneRgb(bTap))) * 0.5;
        float3 rgb = paintedRgb(lerp(paintedRgb(sceneRgb(c)), pair, weight));
        return float4(sceneLinear(rgb), center.a);
    }
    float3 blend = lerp(c, (a + bTap) * 0.5, weight);
    return float4(blend, 1.0);
}
