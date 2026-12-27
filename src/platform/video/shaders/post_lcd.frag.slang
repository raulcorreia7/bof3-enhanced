import post_common;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float3 color = SampleClamped(b, float2(0.0, 0.0));

    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    float2 cell = frac(vUv * float2(dispW, dispH));

    float gapX = smoothstep(0.0, 0.12, cell.x) * (1.0 - smoothstep(0.88, 1.0, cell.x));
    float gapY = smoothstep(0.0, 0.14, cell.y) * (1.0 - smoothstep(0.86, 1.0, cell.y));
    float2 density = rasterDensity();
    float grid = lerp(0.84, 1.04, gapX * gapY);
    grid = lerp(1.0, grid, rasterVisibility(min(density.x, density.y), 1.5, 3.5));

    float3 sub = float3(
        smoothstep(0.0, 0.08, cell.x) * (1.0 - smoothstep(0.30, 0.42, cell.x)),
        smoothstep(0.28, 0.38, cell.x) * (1.0 - smoothstep(0.62, 0.74, cell.x)),
        smoothstep(0.60, 0.70, cell.x) * (1.0 - smoothstep(0.90, 1.0, cell.x)));
    float3 triad = lerp(float3(0.92, 0.92, 0.92), float3(1.14, 1.14, 1.14), sub);

    triad = lerp(1.0, triad, rasterVisibility(density.x, 3.0, 5.5));
    return float4(displayRgb(color * grid * triad), 1.0);
}
