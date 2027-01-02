import post_common;
import color_space;
import material_crystal_lava;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float4 paint = SamplePaint(b);
    float3 base = paint.rgb;
    bool linearIn = texSize.z > 0.5;
    if (linearIn)
        base = sceneRgb(base);
    float luma = luma709(base);
    float2 d = vUv * 2.0 - 1.0;
    float rim = smoothstep(0.35, 1.8, dot(d, d));
    // Cool the shadows without double-darkening luma, clamping <= base so bright text/lights hold.
    float shadows = (1.0 - smoothstep(0.25, 0.90, luma)) * (0.65 + 0.35 * rim);
    float3 coolTint = float3(0.76, 0.82, 0.95);
    float3 graded = min(base * lerp(float3(1.0, 1.0, 1.0), coolTint, shadows), base);
    if (paint.a < 0.0)
        return float4(paint.rgb, paint.a * facetGain(base, graded));
    return float4(linearIn ? sceneLinear(graded) : graded, 1.0);
}
