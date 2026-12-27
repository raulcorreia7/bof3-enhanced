import post_common;
import color_space;

[[vk::binding(1, 2)]]
Sampler2D texEdges;
[[vk::binding(2, 2)]]
Sampler2D texCoverage;

// Intel CMAA2-inspired Z/L/U-shape aware anti-aliasing blend pass.
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float3 c = SampleClamped(b, float2(0.0, 0.0));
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
        return float4(c, 1.0);
    if (!terrainFootprint(texCoverage, vUv))
        return float4(c, 1.0);

    float2 eR = texEdges.SampleLevel(clamp(vUv + float2(invEdge.x, 0.0), uvMin, uvMax), 0.0).rg;
    float2 eB = texEdges.SampleLevel(clamp(vUv + float2(0.0, invEdge.y), uvMin, uvMax), 0.0).rg;

    // Identify Z/L-shape corners where perpendicular edges meet for extra diagonal smoothing.
    float zShape = (eR.y + eB.x + eT.x + eL.y) > 1.5 ? 0.35 : 0.22;
    float3 blend = c;
    if (hEdge > vEdge)
    {
        float3 sL = SampleClamped(b, float2(-1.0, 0.0));
        float3 sR = SampleClamped(b, float2(1.0, 0.0));
        float w = clamp(hEdge * zShape, 0.0, 0.45);
        blend = lerp(c, (sL + sR) * 0.5, w);
    }
    else
    {
        float3 sT = SampleClamped(b, float2(0.0, -1.0));
        float3 sB = SampleClamped(b, float2(0.0, 1.0));
        float w = clamp(vEdge * zShape, 0.0, 0.45);
        blend = lerp(c, (sT + sB) * 0.5, w);
    }
    return float4(blend, 1.0);
}
