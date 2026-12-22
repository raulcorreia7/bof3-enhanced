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
