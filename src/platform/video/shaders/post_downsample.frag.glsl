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

vec3 SampleClamped(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return texture(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize).rgb;
}

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 center = srcRect.xy + vUv * srcRect.zw;
    // Sample the centres of the four quadrants of this output pixel.
    vec2 halfStep = 0.25 * (srcRect.zw / max(texSize.zw, vec2(1.0)));

    vec3 c00 = SampleClamped(center + vec2(-halfStep.x, -halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c10 = SampleClamped(center + vec2( halfStep.x, -halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c01 = SampleClamped(center + vec2(-halfStep.x,  halfStep.y), minTexel, maxTexel, invTexSize);
    vec3 c11 = SampleClamped(center + vec2( halfStep.x,  halfStep.y), minTexel, maxTexel, invTexSize);

    FragColor = vec4(0.25 * (c00 + c10 + c01 + c11), 1.0);
}
