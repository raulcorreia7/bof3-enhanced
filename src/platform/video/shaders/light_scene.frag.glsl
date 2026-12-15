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

void main()
{
    vec4 material = texelFetch(mask, ivec2(maskRect.xy + gl_FragCoord.xy), 0);
    vec3 base = texelFetch(scene, ivec2(srcRect.xy + vUv * srcRect.zw), 0).rgb;
    float luma = dot(base, vec3(0.2126, 0.7152, 0.0722));
    float peak = max(material.r, max(material.g, material.b));
    float emission = smoothstep(0.06, 0.50, peak);
    float opacity = 1.0 - smoothstep(0.012, params.x == 2.0 ? 0.095 : 0.16, luma);
    if (material.a < 0.1)
        opacity = 1.0;
    else if (material.a < 0.9)
        opacity = max(opacity, 0.24);
    else if (material.a < 0.98)
        opacity = max(opacity, 0.34);
    light = vec4(material.rgb * emission, max(opacity, emission));
}
