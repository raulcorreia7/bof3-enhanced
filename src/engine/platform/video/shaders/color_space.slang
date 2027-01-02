module color_space;

public static const float kPi = 3.14159265358979323846;
public static const float kTwoPi = 6.28318530717958647692;
public static const float kLog2E = 1.4426950408889634;

// GLSL-compatible modulo (always matches the sign of y, unlike HLSL/Slang fmod).
public float glslMod(float x, float y)
{
    return x - y * floor(x / y);
}

public float2 glslMod(float2 x, float y)
{
    return x - y * floor(x / y);
}

public float2 glslMod(float2 x, float2 y)
{
    return x - y * floor(x / y);
}

public float3 glslMod(float3 x, float y)
{
    return x - y * floor(x / y);
}

public int2 texSize2D(Sampler2D tex)
{
    uint w, h;
    tex.GetDimensions(w, h);
    return int2(int(w), int(h));
}

public float4 unpackUnorm4x8Bits(uint p)
{
    return float4(
        float(p & 255u),
        float((p >> 8u) & 255u),
        float((p >> 16u) & 255u),
        float((p >> 24u) & 255u)) / 255.0;
}

public float3 saturate3(float3 c)
{
    return clamp(c, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
}

public float luma709(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

public float luma601(float3 c)
{
    return dot(c, float3(0.299, 0.587, 0.114));
}

public float max3(float3 c)
{
    return max(c.r, max(c.g, c.b));
}

// Ignore empty depth and reject a single foreground post crossing a ground anchor.
public float groundDepth(float left, float center, float right)
{
    if (center <= 0.0)
        return max(left, right);
    if (left <= 0.0 || right <= 0.0)
        return center;
    return clamp(center, min(left, right), max(left, right));
}

// Exact IEC 61966-2-1 piecewise sRGB EOTF / OETF, smoothly extended above 1.0 for HDR scene values.
public float3 sceneLinear(float3 rgb)
{
    float3 s = max(rgb, float3(0.0, 0.0, 0.0));
    float3 lo = s / 12.92;
    float3 hi = pow((s + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return float3(
        s.r <= 0.04045 ? lo.r : hi.r,
        s.g <= 0.04045 ? lo.g : hi.g,
        s.b <= 0.04045 ? lo.b : hi.b);
}

public float3 sceneRgb(float3 linear)
{
    float3 v = max(linear, float3(0.0, 0.0, 0.0));
    float3 lo = v * 12.92;
    float3 hi = 1.055 * pow(max(v, float3(0.0031308, 0.0031308, 0.0031308)), float3(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - 0.055;
    return float3(
        v.r <= 0.0031308 ? lo.r : hi.r,
        v.g <= 0.0031308 ? lo.g : hi.g,
        v.b <= 0.0031308 ? lo.b : hi.b);
}

// Exact IEC 61966-2-1 piecewise sRGB EOTF / OETF (preserves dark pixel-art tones accurately).
public float3 srgbToLinear(float3 c)
{
    float3 s = clamp(c, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    float3 lo = s / 12.92;
    float3 hi = pow((s + 0.055) / 1.055, float3(2.4, 2.4, 2.4));
    return float3(
        s.r <= 0.04045 ? lo.r : hi.r,
        s.g <= 0.04045 ? lo.g : hi.g,
        s.b <= 0.04045 ? lo.b : hi.b);
}

public float3 linearToSrgb(float3 c)
{
    float3 v = clamp(c, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    float3 lo = v * 12.92;
    float3 hi = 1.055 * pow(max(v, float3(0.0031308, 0.0031308, 0.0031308)), float3(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - 0.055;
    return float3(
        v.r <= 0.0031308 ? lo.r : hi.r,
        v.g <= 0.0031308 ? lo.g : hi.g,
        v.b <= 0.0031308 ? lo.b : hi.b);
}

// Brian Karis firefly suppression weight (SIGGRAPH 2014).
public float karisWeight(float3 c)
{
    return 1.0 / (1.0 + luma709(max(c, float3(0.0, 0.0, 0.0))));
}

public float fresnelSchlick(float cosTheta, float f0)
{
    float m = 1.0 - saturate(cosTheta);
    float m2 = m * m;
    return f0 + (1.0 - f0) * (m2 * m2 * m);
}

public float3 safeNormalize(float3 v, float3 fallback)
{
    float len2 = dot(v, v);
    return len2 > 1e-8 ? (v * rsqrt(len2)) : fallback;
}

public float3 linearToOklab(float3 c)
{
    // Row-major OKLab matrices (equivalent to GLSL column-major mat3 * c).
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    float3 lms_ = pow(max(float3(l, m, s), float3(0.0, 0.0, 0.0)), float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0));
    return float3(
        0.2104542553 * lms_.x + 0.7936177850 * lms_.y - 0.0040720468 * lms_.z,
        1.9779984951 * lms_.x - 2.4285922050 * lms_.y + 0.4505937099 * lms_.z,
        0.0259040371 * lms_.x + 0.7827717662 * lms_.y - 0.8086757660 * lms_.z);
}

public float3 oklabToLinear(float3 lab)
{
    float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return float3(
        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}

// Smooth Kelvin blackbody approximation (Tanner Helland curve normalized at 6500K).
public float3 kelvinBalance(float kelvin)
{
    float t = clamp(kelvin, 2200.0, 12000.0) * 0.01;
    float3 rgb;
    if (t <= 66.0)
    {
        rgb.r = 1.0;
        rgb.g = clamp(0.3900815787 * log(max(t, 1.0)) - 0.6318414437, 0.0, 1.0);
        rgb.b = t <= 19.0 ? 0.0 : clamp(0.5432067891 * log(t - 10.0) - 1.1962540891, 0.0, 1.0);
    }
    else
    {
        float x = t - 60.0;
        rgb.r = clamp(1.2929361861 * pow(x, -0.1332047592), 0.0, 1.0);
        rgb.g = clamp(1.1298908609 * pow(x, -0.0755148492), 0.0, 1.0);
        rgb.b = 1.0;
    }
    float3 lin = srgbToLinear(rgb);
    float norm = max(luma709(lin), 1e-4);
    return lin / norm;
}

// Unified energy-conserving soft-knee additive ceiling preserving darkened shading (litLin < baseLin).
public float3 applySoftKneeAdditiveLimit(float3 baseLin, float3 litLin, float baseCap,
                                         float hdrHeadroom, bool hdrActive)
{
    float3 shadedBase = min(litLin, baseLin);
    float3 added = max(litLin - baseLin, float3(0.0, 0.0, 0.0));
    float peak = max3(added);
    if (peak <= 1e-5)
        return shadedBase;
    float highlight = max3(baseLin) / hdrHeadroom;
    float gain = 1.0 - smoothstep(0.45, 0.95, highlight);
    float cap = max((baseCap * (hdrActive ? hdrHeadroom : 1.0)) * gain, 0.0);
    float limited = (peak * cap) / max(peak + cap, 1e-5);
    return shadedBase + added * (limited / peak);
}

// Retro-faithful highlight rolloff: strictly identity on [0, headroom] (0.000 CIEDE2000 across
// all 32,768 PS1 RGB555 colors and exact HDR headroom pass-through) with continuous hue-preserving
// chromatic rolloff when lighting/bloom exceeds display headroom.
public float3 tonemapRetroHighlightRolloff(float3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float3 color = max(rgb, float3(0.0, 0.0, 0.0));
    float peak = max3(color);
    if (peak <= h)
        return color;
    float scale = h / max(peak, 1e-6);
    float g = 1.0 - 1.0 / (0.15 * (peak - h) + 1.0);
    return lerp(color * scale, float3(h, h, h), g);
}

// The shoulder's white mix can rotate OKLCH hue even when RGB ratios were
// preserved up to that point. Work in units of display headroom, before UI.
float3 restoreHighlightHue(float3 source, float3 mapped)
{
    float2 hue = linearToOklab(source).yz;
    float3 lab = linearToOklab(mapped);
    float sourceC2 = dot(hue, hue);
    float mappedC2 = dot(lab.yz, lab.yz);
    static const float kNeutralChromaSquared = 1e-8;
    if (min(sourceC2, mappedC2) <= kNeutralChromaSquared)
        return mapped;

    // Rotate the mapped chroma directly in the a,b plane without polar angles.
    float2 ab = hue * sqrt(mappedC2 / sourceC2);
    float3 rgb = oklabToLinear(float3(lab.x, ab));
    // A tiny red undershoot near saturated blue can send a chroma search
    // to a distant root, making the blue jump darker at the shoulder.
    float peak = max3(rgb);
    if (peak <= 1.0)
        return max(rgb, 0.0);

    // Estimate the chroma limit from the neutral endpoint at the same lightness.
    float gray = lab.x * lab.x * lab.x;
    float chromaScale = (1.0 - gray) / max(peak - gray, 1e-6);
    return saturate(oklabToLinear(float3(lab.x, ab * chromaScale)));
}

// Shoulder-only neutral highlight rolloff: strictly identity on linear [0, 0.76 * headroom] with
// zero Fresnel toe subtraction (preserves dark pixel-art tones) and smooth compression above 0.76.
public float3 tonemapShoulderNeutral(float3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float3 color = max(rgb, float3(0.0, 0.0, 0.0)) / h;
    static const float startCompression = 0.76;
    static const float desaturation = 0.15;
    float peak = max3(color);
    if (peak <= startCompression)
        return color * h;
    static const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / max(peak, 1e-6);
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    float3 mapped = saturate(lerp(color, float3(newPeak, newPeak, newPeak), g));
    return restoreHighlightHue(color, mapped) * h;
}

// Khronos PBR Neutral tonemapper (preserves base albedo hues and rolls highlights cleanly).
public float3 tonemapKhronosPbrNeutral(float3 rgb, float headroom)
{
    return tonemapShoulderNeutral(rgb, headroom);
}

float3 TonemapReinhard(float3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float wp = h * 2.0;
    float wp2 = wp * wp;
    float3 v = max(rgb, float3(0.0, 0.0, 0.0));
    return min((v * (1.0 + v / wp2)) / (1.0 + v), float3(h, h, h));
}

float3 TonemapAces(float3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float3 v = max(rgb, float3(0.0, 0.0, 0.0)) / h;
    float3 num = v * (2.51 * v + 0.03);
    float3 den = v * (2.43 * v + 0.59) + 0.14;
    return clamp(num / max(den, float3(1e-6, 1e-6, 1e-6)), 0.0, 1.0) * h;
}

float3 AgxContrastApprox(float3 x)
{
    float3 v = clamp(x, 0.0, 1.0);
    float3 x2 = v * v;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * v + 31.96 * x4 - 6.868 * x2 * v + 0.4298 * x2 +
           0.1191 * v - 0.00232;
}

float3 TonemapAgx(float3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    float3 scaled = max(rgb, float3(0.0, 0.0, 0.0)) / h;
    float3 inset = float3(
        dot(scaled, float3(0.842479, 0.0784336, 0.0792237)),
        dot(scaled, float3(0.0423282, 0.8784686, 0.0791661)),
        dot(scaled, float3(0.0423756, 0.0784336, 0.8791430)));
    float3 ev = clamp(log2(max(inset, float3(1e-6, 1e-6, 1e-6))), -12.47393, 4.026069);
    float3 curved = max(AgxContrastApprox((ev - (-12.47393)) / (4.026069 - (-12.47393))), float3(0.0, 0.0, 0.0));
    float3 outset = float3(
        dot(curved, float3(1.1968790, -0.0980208, -0.0990297)),
        dot(curved, float3(-0.0528968, 1.1519031, -0.0989611)),
        dot(curved, float3(-0.0529716, -0.0980434, 1.1510736)));
    return clamp(pow(max(outset, float3(0.0, 0.0, 0.0)), float3(2.2, 2.2, 2.2)), 0.0, 1.0) * h;
}

// Scene curves operate on linear light. UI is composed at paper white after this transform.
public float3 sceneTone(float3 lin, int toneMode, float headroom, bool /*sdr*/)
{
    if (toneMode == 1)
    {
        return TonemapReinhard(lin, headroom);
    }
    if (toneMode == 2)
    {
        return TonemapAces(lin, headroom);
    }
    if (toneMode == 3)
    {
        return TonemapAgx(lin, headroom);
    }
    if (toneMode == 4)
    {
        return tonemapShoulderNeutral(lin, headroom);
    }
    return tonemapRetroHighlightRolloff(lin, headroom);
}
