#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;
layout(set = 2, binding = 1) uniform sampler2D texWeights;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

vec3 SampleSrc(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return texture(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize).rgb;
}

vec4 SampleWeight(vec2 pos, vec2 minW, vec2 maxW, vec2 invSrcSize)
{
    return texture(texWeights, clamp(pos, minW, maxW) * invSrcSize);
}

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 invSrcSize = 1.0 / max(srcRect.zw, vec2(1.0));
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec2 wPos = vUv * srcRect.zw;
    vec2 minW = vec2(0.5);
    vec2 maxW = max(srcRect.zw - 0.5, vec2(0.5));

    vec4 wCenter = SampleWeight(wPos, minW, maxW, invSrcSize);
    float wRight = SampleWeight(wPos + vec2(1.0, 0.0), minW, maxW, invSrcSize).b;
    float wBottom = SampleWeight(wPos + vec2(0.0, 1.0), minW, maxW, invSrcSize).r;

    vec4 a = vec4(wRight, wBottom, wCenter.g, wCenter.a);
    if (dot(a, vec4(1.0)) < 1e-4)
    {
        FragColor = vec4(SampleSrc(pos, minTexel, maxTexel, invTexSize), 1.0);
        return;
    }

    bool horiz = max(a.x, a.z) > max(a.y, a.w);
    vec2 blendingWeight = horiz ? vec2(a.x, a.z) : vec2(a.y, a.w);
    blendingWeight /= max(blendingWeight.x + blendingWeight.y, 1e-4);

    vec2 offset1 = horiz ? vec2( a.x, 0.0) : vec2(0.0,  a.y);
    vec2 offset2 = horiz ? vec2(-a.z, 0.0) : vec2(0.0, -a.w);

    vec3 c1 = SampleSrc(pos + offset1, minTexel, maxTexel, invTexSize);
    vec3 c2 = SampleSrc(pos + offset2, minTexel, maxTexel, invTexSize);
    FragColor = vec4(clamp(blendingWeight.x * c1 + blendingWeight.y * c2, 0.0, 1.0), 1.0);
}
