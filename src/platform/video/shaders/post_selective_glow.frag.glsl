#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

// Compare displayed RGB against authored palette keys. Anti-aliased edges fade
// smoothly out of the selected range. No extra texture, pass or readback.
float colorMask(vec3 c)
{
    float nearest = 3.0;
    for (int i = 0; i < 4 && params[i] >= 0.0; ++i)
    {
        vec3 key = unpackUnorm4x8(uint(params[i])).bgr;
        vec3 delta = c - key;
        nearest = min(nearest, dot(delta, delta));
    }
    return 1.0 - smoothstep(0.0064, 0.0625, nearest);
}

// High-threshold (>= 0.80) energy-conserving quadratic soft-knee highlight extraction in linear space.
vec3 softKneeExtract(vec3 cSrgb)
{
    float luma = dot(cSrgb, vec3(0.2126, 0.7152, 0.0722));
    const float threshold = 0.80;
    const float knee = 0.16;
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(luma - threshold, soft) / max(luma, 1e-5);
    return srgbToLinear(cSrgb) * clamp(contrib, 0.0, 1.0);
}

vec3 highlight(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize, bool keyed)
{
    vec2 p = clamp(pos, minTexel, maxTexel);
    vec3 c = texture(texSrc, p * invTexSize).rgb;
    return keyed ? (srgbToLinear(c) * colorMask(c)) : softKneeExtract(c);
}

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 p = clamp(srcRect.xy + vUv * srcRect.zw, minTexel, maxTexel);
    vec3 baseSrgb = texture(texSrc, p * invTexSize).rgb;
    vec3 baseLin = srgbToLinear(baseSrgb);

    float radius = max(1.0, srcRect.w / 240.0);
    bool keyed = params.x >= 0.0;

    // Isotropic 8-tap Gaussian ring in linear light space (no diagonal starburst artifacts).
    const vec2 cardinal[4] = vec2[4](vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
    const vec2 diagonal[4] = vec2[4](vec2(0.7071, 0.7071), vec2(-0.7071, 0.7071),
                                     vec2(0.7071, -0.7071), vec2(-0.7071, -0.7071));

    vec3 haloLin = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        haloLin += 0.16 * highlight(p + cardinal[i] * radius, minTexel, maxTexel, invTexSize, keyed);
        haloLin += 0.09 * highlight(p + diagonal[i] * (radius * 2.1), minTexel, maxTexel, invTexSize, keyed);
    }

    // Gentle, hue-preserving linear soft-knee bloom (tighter on pure black to prevent hazy halos).
    vec3 rawGlow = haloLin * vec3(0.055, 0.052, 0.048);
    float peak = max(rawGlow.r, max(rawGlow.g, rawGlow.b));
    if (peak <= 1e-5)
    {
        FragColor = vec4(baseSrgb, 1.0);
        return;
    }
    float baseLuma = dot(baseSrgb, vec3(0.2126, 0.7152, 0.0722));
    float ceiling = mix(0.0105, 0.055, baseLuma);
    float softPeak = (peak * ceiling) / (peak + ceiling);
    vec3 glowLin = rawGlow * (softPeak / peak);
    // Clamp strictly >= baseSrgb so rounding in linear->sRGB never darkens any channel.
    vec3 outSrgb = max(baseSrgb, linearToSrgb(baseLin + (1.0 - baseLin) * glowLin));
    FragColor = vec4(outSrgb, 1.0);
}
