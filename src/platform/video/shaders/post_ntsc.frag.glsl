#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

const float kSin2Pi3 = 0.8660254037844386;

// Precomputed symmetric Gaussian kernel weights exp(-0.42*k^2) and exp(-0.14*k^2) for |k|=0..4.
const float kWy[5] = float[5](1.0, 0.65704682, 0.18637398, 0.02282266, 0.00120654);
const float kWc[5] = float[5](1.0, 0.86935824, 0.57120906, 0.28365403, 0.10645869);
const float kInvYW = 1.0 / (1.0 + 2.0 * (0.65704682 + 0.18637398 + 0.02282266 + 0.00120654));
const float kInvCW = 1.0 / (1.0 + 2.0 * (0.86935824 + 0.57120906 + 0.28365403 + 0.10645869));

vec3 RgbToYiq(vec3 c)
{
    return vec3(
        luma601(c),
        dot(c, vec3( 0.5957, -0.2745, -0.3213)),
        dot(c, vec3( 0.2115, -0.5226,  0.3111)));
}

vec3 YiqToRgb(vec3 yiq)
{
    return clamp(vec3(
        yiq.x + 0.9563 * yiq.y + 0.6210 * yiq.z,
        yiq.x - 0.2721 * yiq.y - 0.6474 * yiq.z,
        yiq.x - 1.1070 * yiq.y + 1.7046 * yiq.z), 0.0, 1.0);
}

void main()
{
    PostBounds b = ComputePostBounds();
    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    float du = 1.0 / dispW;

    float scanline = floor(vUv.y * dispH);
    float phaseBase = kTwoPi * ((vUv.x * dispW + scanline) * (1.0 / 3.0));
    float c0 = cos(phaseBase);
    float s0 = sin(phaseBase);
    // Exact period-3 phase table: cos(±2π/3) = -0.5, sin(±2π/3) = ±√3/2.
    vec2 phases[3] = vec2[3](
        vec2(c0, s0),
        vec2(-0.5 * c0 - kSin2Pi3 * s0, -0.5 * s0 + kSin2Pi3 * c0),
        vec2(-0.5 * c0 + kSin2Pi3 * s0, -0.5 * s0 - kSin2Pi3 * c0));

    float yAcc = 0.0;
    float iAcc = 0.0;
    float qAcc = 0.0;

    for (int k = -4; k <= 4; ++k)
    {
        int ak = abs(k);
        vec3 yiq = RgbToYiq(SampleClampedUv(b, vUv + vec2(float(k) * du, 0.0)));

        vec2 ph = phases[(k + 6) % 3];
        float cs = ph.x;
        float sn = ph.y;
        float composite = yiq.x + yiq.y * cs + yiq.z * sn;
        float chromaCarrier = 2.0 * (composite - yiq.x * 0.85);

        float wy = kWy[ak];
        float wc = kWc[ak];

        yAcc += mix(yiq.x, composite, 0.22) * wy;
        iAcc += mix(yiq.y, chromaCarrier * cs, 0.35) * wc;
        qAcc += mix(yiq.z, chromaCarrier * sn, 0.35) * wc;
    }

    vec3 color = YiqToRgb(vec3(yAcc * kInvYW, iAcc * kInvCW, qAcc * kInvCW));
    float scanPhase = fract(vUv.y * dispH) - 0.5;
    float scanFactor = mix(0.86, 1.04, exp2(-(scanPhase * scanPhase) * (kLog2E / 0.14)));
    FragColor = vec4(clamp(color * scanFactor, 0.0, 1.0), 1.0);
}
