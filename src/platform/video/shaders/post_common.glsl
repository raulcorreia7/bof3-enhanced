layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

vec3 SampleClamped(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return texture(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize).rgb;
}
