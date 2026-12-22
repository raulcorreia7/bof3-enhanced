#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PresentUbo
{
    vec4 srcRect;
    vec4 texSize;
};

layout(location = 0) out vec4 FragColor;

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 texelPos = floor(srcRect.xy + vUv * srcRect.zw) + 0.5;
    vec3 color = texture(texSrc, clamp(texelPos, minTexel, maxTexel) / texSize.xy).rgb;
    FragColor = vec4(color, 1.0);
}
