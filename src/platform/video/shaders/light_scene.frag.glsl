#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 3, binding = 0) uniform LightUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(location = 0) out vec4 light;

// See the reserved LightMask coverage codes in psx.frag.glsl.
bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= 184 && code <= 206) || code == 241 ||
           code == 253 || code == 254;
}

vec3 srgbToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

void main()
{
    vec4 material = texelFetch(mask, ivec2(maskRect.xy + gl_FragCoord.xy), 0);
    // UI/overlay/empty pixels strictly block radiance and never emit light.
    if (material.a < 0.1)
    {
        light = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 base = texelFetch(scene, ivec2(srcRect.xy + vUv * srcRect.zw), 0).rgb;
    float luma = dot(base, vec3(0.2126, 0.7152, 0.0722));
    float peak = max(material.r, max(material.g, material.b));
    bool battle = (int(params.w) & 16) != 0;
    // Only automatic light sources use the luminance threshold.
    float emission = battle ? smoothstep(0.72, 0.96, peak) : smoothstep(0.62, 0.92, peak);
    if (weightedEmission(material.a))
        emission = peak > 0.0 ? 1.0 : 0.0;
    float opacity = 1.0 - smoothstep(0.012, params.x == 2.0 ? 0.095 : 0.16, luma);
    if (material.a < 0.9)
        opacity = max(opacity, 0.24);
    else if (material.a < 0.98)
        opacity = max(opacity, 0.34);
    // Convert emission strictly into linear light space and attenuate battle spell radiance.
    float battleAtten = battle ? 0.25 : 1.0;
    vec3 emitLinear = srgbToLinear(material.rgb) * emission * battleAtten;
    // A fading spark must transmit the light behind it, even while it still emits.
    bool translucent = int(material.a * 255.0 + 0.5) == 253;
    light = vec4(emitLinear, max(opacity, translucent ? peak : emission));
}
