import post_common;
import color_space;

float RcasLuma(float3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    float3 e  = SampleClamped(b, float2( 0.0,  0.0));
    float3 n  = SampleClamped(b, float2( 0.0, -1.0));
    float3 d  = SampleClamped(b, float2(-1.0,  0.0));
    float3 f  = SampleClamped(b, float2( 1.0,  0.0));
    float3 h  = SampleClamped(b, float2( 0.0,  1.0));

    float ln = RcasLuma(n);
    float ld = RcasLuma(d);
    float le = RcasLuma(e);
    float lf = RcasLuma(f);
    float lh = RcasLuma(h);

    float nz = 0.25 * (ln + ld + lf + lh) - le;
    float lRange = max(max(max(ln, ld), max(le, lf)), lh) - min(min(min(ln, ld), min(le, lf)), lh);
    nz = -0.5 * clamp(abs(nz) / max(lRange, 1e-4), 0.0, 1.0) + 1.0;

    float3 mn4 = min(min(n, d), min(f, h));
    float3 mx4 = max(max(n, d), max(f, h));

    float peak = max(1.0, max3(max(mx4, e)));
    float3 hitMin = min(mn4, e) / max(4.0 * mx4, float3(1e-4, 1e-4, 1e-4));
    float3 hitMax = (peak - max(mx4, e)) / min(4.0 * mn4 - 4.0 * peak, float3(-1e-4, -1e-4, -1e-4));
    float3 lobeRGB = max(-hitMin, hitMax);
    float gain = params.x > 0.0 ? lerp(0.38, 0.85, smoothstep(0.75, 2.0, params.x)) : 0.85;
    float lobe = max(-0.1875, min(max3(lobeRGB), 0.0)) * (gain * nz);

    float3 outCol = (lobe * (n + d + f + h) + e) / (4.0 * lobe + 1.0);
    return float4(max(outCol, float3(0.0, 0.0, 0.0)), 1.0);
}
