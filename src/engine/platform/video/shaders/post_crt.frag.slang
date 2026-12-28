import post_common;
import color_space;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float3 color = SampleClamped(b, float2(0.0, 0.0));

    float dispH = max(params.y, 1.0);
    float scanPhase = frac(vUv.y * dispH) - 0.5;
    float luma = luma601(color);
    float beamWidth = lerp(0.24, 0.42, saturate(luma));
    float scanWeight = exp2(-(scanPhase * scanPhase) * (kLog2E / (beamWidth * beamWidth)));
    float scanFactor = lerp(0.76, 1.18, scanWeight);

    int triad = int(fragCoord.x) % 3;
    float3 grille = select(int3(triad, triad, triad) == int3(0, 1, 2),
                           float3(1.08, 1.08, 1.08),
                           float3(0.96, 0.96, 0.96));

    float2 centered = vUv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.08, 0.85, 1.0);
    float2 density = rasterDensity();
    scanFactor = lerp(1.0, scanFactor, rasterVisibility(density.y, 1.5, 3.5));
    grille = lerp(1.0, grille, rasterVisibility(density.x, 2.5, 4.5));
    return float4(displayRgb(color * scanFactor * grille * vignette), 1.0);
}
