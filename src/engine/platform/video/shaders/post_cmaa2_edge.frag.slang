import post_common;
import color_space;
import material_crystal_lava;

// Intel CMAA2-inspired edge classification pass (detects local-max horizontal/vertical edges).
[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    static const float kEdgeThreshold = 0.0625;
    static const float kLocalContrast = 1.5;

    float4 center = SamplePaint(b);
    float3 c = center.rgb;
    float3 r = SampleClamped(b, float2(1.0, 0.0));
    float3 d = SampleClamped(b, float2(0.0, 1.0));
    float3 l = SampleClamped(b, float2(-1.0, 0.0));
    float3 t = SampleClamped(b, float2(0.0, -1.0));
    // Classify all five taps in the painted domain used by the blend.
    [branch] if (center.a < 0.0)
    {
        c = paintedRgb(sceneRgb(c));
        r = paintedRgb(sceneRgb(r));
        d = paintedRgb(sceneRgb(d));
        l = paintedRgb(sceneRgb(l));
        t = paintedRgb(sceneRgb(t));
    }
    float lC = luma709(c);
    float lR = luma709(r);
    float lB = luma709(d);
    float lL = luma709(l);
    float lT = luma709(t);
    float dH = max(abs(lC - lR), abs(lC - lL));
    float dV = max(abs(lC - lB), abs(lC - lT));
    float eR = abs(lC - lR);
    float eB = abs(lC - lB);
    float maxAdj = max(max(dH, dV), 1e-4);

    float maskR = (eR >= kEdgeThreshold && eR * kLocalContrast >= maxAdj) ? 1.0 : 0.0;
    float maskB = (eB >= kEdgeThreshold && eB * kLocalContrast >= maxAdj) ? 1.0 : 0.0;
    return float4(maskR, maskB, 0.0, 1.0);
}
