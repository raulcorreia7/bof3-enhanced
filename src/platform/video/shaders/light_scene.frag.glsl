#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 3, binding = 0) uniform LightUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
};
layout(set = 3, binding = 1) uniform LightSceneModUbo
{
    vec4 header;
    vec4 posRadius[16];
    vec4 colorPad[16];
};
layout(location = 0) out vec4 light;

#include "light_coverage.glsl"
#include "color_space.glsl"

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
    float luma = luma709(base);
    float peak = max3(material.rgb);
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
    vec3 emitLinear = srgbToLinear(material.rgb) * emission * battleAtten * max(header.y, 0.0);
    float outOpacity = max(opacity, (int(material.a * 255.0 + 0.5) == 253) ? peak : emission);
    if (header.x > 0.5)
    {
        vec2 maskPos = maskRect.xy + gl_FragCoord.xy;
        int count = min(int(header.x + 0.5), 16);
        for (int i = 0; i < count; ++i)
        {
            vec4 pr = posRadius[i];
            float d = length(maskPos - pr.xy);
            if (d < pr.z)
            {
                float f = 1.0 - d / max(pr.z, 1.0);
                float falloff = f * f;
                emitLinear += colorPad[i].rgb * (pr.w * falloff * battleAtten);
                outOpacity = min(outOpacity, 1.0 - 0.5 * falloff);
            }
        }
    }
    light = vec4(emitLinear, outOpacity);
}
