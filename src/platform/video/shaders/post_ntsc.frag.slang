import post_common;
import color_space;

static const float kSin2Pi3 = 0.8660254037844386;

// Precomputed symmetric Gaussian kernel weights exp(-0.42*k^2) and exp(-0.14*k^2) for |k|=0..4.
static const float kWy[5] = { 1.0, 0.65704682, 0.18637398, 0.02282266, 0.00120654 };
static const float kWc[5] = { 1.0, 0.86935824, 0.57120906, 0.28365403, 0.10645869 };
static const float kInvYW = 1.0 / (1.0 + 2.0 * (0.65704682 + 0.18637398 + 0.02282266 + 0.00120654));
static const float kInvCW = 1.0 / (1.0 + 2.0 * (0.86935824 + 0.57120906 + 0.28365403 + 0.10645869));

float3 RgbToYiq(float3 c)
{
    return float3(
        luma601(c),
        dot(c, float3( 0.5957, -0.2745, -0.3213)),
        dot(c, float3( 0.2115, -0.5226,  0.3111)));
}

float3 YiqToRgb(float3 yiq)
{
    return displayRgb(float3(
        yiq.x + 0.9563 * yiq.y + 0.6210 * yiq.z,
        yiq.x - 0.2721 * yiq.y - 0.6474 * yiq.z,
        yiq.x - 1.1070 * yiq.y + 1.7046 * yiq.z));
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    float du = 1.0 / dispW;
    float2 density = rasterDensity();
    float carrier = rasterVisibility(min(density.x, density.y), 1.5, 3.0);

    float scanline = floor(vUv.y * dispH);
    float phaseBase = kTwoPi * ((vUv.x * dispW + scanline) * (1.0 / 3.0));
    float c0 = cos(phaseBase);
    float s0 = sin(phaseBase);
    // Exact period-3 phase table: cos(±2π/3) = -0.5, sin(±2π/3) = ±√3/2.
    float2 phases[3] = {
        float2(c0, s0),
        float2(-0.5 * c0 - kSin2Pi3 * s0, -0.5 * s0 + kSin2Pi3 * c0),
        float2(-0.5 * c0 + kSin2Pi3 * s0, -0.5 * s0 - kSin2Pi3 * c0)
    };

    float yAcc = 0.0;
    float iAcc = 0.0;
    float qAcc = 0.0;

    for (int k = -4; k <= 4; ++k)
    {
        int ak = abs(k);
        float3 yiq = RgbToYiq(SampleClampedUv(b, vUv + float2(float(k) * du, 0.0)));

        float2 ph = phases[(k + 6) % 3];
        float cs = ph.x;
        float sn = ph.y;
        float composite = yiq.x + yiq.y * cs + yiq.z * sn;
        float chromaCarrier = 2.0 * (composite - yiq.x * 0.85);

        float wy = kWy[ak];
        float wc = kWc[ak];

        yAcc += lerp(yiq.x, composite, 0.22 * carrier) * wy;
        iAcc += lerp(yiq.y, chromaCarrier * cs, 0.35 * carrier) * wc;
        qAcc += lerp(yiq.z, chromaCarrier * sn, 0.35 * carrier) * wc;
    }

    float3 color = YiqToRgb(float3(yAcc * kInvYW, iAcc * kInvCW, qAcc * kInvCW));
    float scanPhase = frac(vUv.y * dispH) - 0.5;
    float scanFactor = lerp(0.86, 1.04, exp2(-(scanPhase * scanPhase) * (kLog2E / 0.14)));
    // A downstream CRT pass already supplies the electron beam.
    float beam = params.w > 1.5 ? 0.0 : rasterVisibility(density.y, 1.5, 3.5);
    return float4(displayRgb(color * lerp(1.0, scanFactor, beam)), 1.0);
}
