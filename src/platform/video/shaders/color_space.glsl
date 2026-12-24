const float kPi = 3.14159265358979323846;
const float kTwoPi = 6.28318530717958647692;
const float kLog2E = 1.4426950408889634;

float saturate(float x)
{
    return clamp(x, 0.0, 1.0);
}

vec3 saturate3(vec3 c)
{
    return clamp(c, vec3(0.0), vec3(1.0));
}

float luma709(vec3 c)
{
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float luma601(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

float max3(vec3 c)
{
    return max(c.r, max(c.g, c.b));
}

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

// Brian Karis firefly suppression weight (SIGGRAPH 2014).
float karisWeight(vec3 c)
{
    return 1.0 / (1.0 + luma709(max(c, vec3(0.0))));
}

float fresnelSchlick(float cosTheta, float f0)
{
    float m = 1.0 - saturate(cosTheta);
    float m2 = m * m;
    return f0 + (1.0 - f0) * (m2 * m2 * m);
}

vec3 safeNormalize(vec3 v, vec3 fallback)
{
    float len2 = dot(v, v);
    return len2 > 1e-8 ? (v * inversesqrt(len2)) : fallback;
}

vec3 linearToOklab(vec3 c)
{
    const mat3 toLms = mat3(
        0.4122214708, 0.2119034982, 0.0883024619,
        0.5363325363, 0.6806995451, 0.2817188376,
        0.0514459929, 0.1073969566, 0.6299787005);
    const mat3 toLab = mat3(
        0.2104542553,  1.9779984951,  0.0259040371,
        0.7936177850, -2.4285922050,  0.7827717662,
       -0.0040720468,  0.4505937099, -0.8086757660);
    vec3 lms_ = pow(max(toLms * c, vec3(0.0)), vec3(1.0 / 3.0));
    return toLab * lms_;
}

vec3 oklabToLinear(vec3 lab)
{
    const mat3 toLms = mat3(
        1.0,           1.0,           1.0,
        0.3963377774, -0.1055613458, -0.0894841775,
        0.2158037573, -0.0638541728, -1.2914855480);
    const mat3 toRgb = mat3(
        +4.0767416621, -1.2684380046, -0.0041960863,
        -3.3077115913,  2.6097574011, -0.7034186147,
         0.2309699292, -0.3413193965,  1.7076147010);
    vec3 lms_ = toLms * lab;
    return toRgb * (lms_ * lms_ * lms_);
}

// Smooth Kelvin blackbody approximation (Tanner Helland curve normalized at 6500K).
vec3 kelvinBalance(float kelvin)
{
    float t = clamp(kelvin, 2200.0, 12000.0) * 0.01;
    vec3 rgb;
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
    vec3 lin = srgbToLinear(rgb);
    float norm = max(luma709(lin), 1e-4);
    return lin / norm;
}

// Unified energy-conserving soft-knee additive ceiling preserving darkened shading (litLin < baseLin).
vec3 applySoftKneeAdditiveLimit(vec3 baseLin, vec3 litLin, float baseCap, float hdrHeadroom,
                                 bool hdrActive)
{
    vec3 shadedBase = min(litLin, baseLin);
    vec3 added = max(litLin - baseLin, vec3(0.0));
    float peak = max3(added);
    if (peak <= 1e-5)
        return shadedBase;
    float highlight = max3(baseLin) / hdrHeadroom;
    float gain = 1.0 - smoothstep(0.45, 0.95, highlight);
    float cap = max((baseCap * (hdrActive ? hdrHeadroom : 1.0)) * gain, 0.0);
    float limited = (peak * cap) / max(peak + cap, 1e-5);
    return shadedBase + added * (limited / peak);
}

// Khronos PBR Neutral tonemapper (preserves base albedo hues and rolls highlights cleanly).
vec3 tonemapKhronosPbrNeutral(vec3 rgb, float headroom)
{
    float h = max(headroom, 1.0);
    vec3 color = max(rgb, vec3(0.0)) / h;
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? (x - 6.25 * x * x) : 0.04;
    color -= offset;
    float peak = max3(color);
    if (peak < startCompression)
        return clamp(color, 0.0, 1.0) * h;
    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / max(peak, 1e-6);
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return clamp(mix(color, vec3(newPeak), g), 0.0, 1.0) * h;
}
