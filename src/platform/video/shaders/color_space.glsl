const float kPi = 3.14159265358979323846;
const float kTwoPi = 6.28318530717958647692;
const float kLog2E = 1.4426950408889634;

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
