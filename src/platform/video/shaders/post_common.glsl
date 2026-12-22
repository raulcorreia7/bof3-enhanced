layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

struct PostBounds
{
    vec2 invTexSize;
    vec2 minTexel;
    vec2 maxTexel;
    vec2 pos;
};

PostBounds ComputePostBounds()
{
    PostBounds b;
    b.invTexSize = 1.0 / texSize.xy;
    b.minTexel = srcRect.xy + 0.5;
    b.maxTexel = srcRect.xy + srcRect.zw - 0.5;
    b.pos = srcRect.xy + vUv * srcRect.zw;
    return b;
}

vec3 SampleClamped(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return textureLod(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize, 0.0).rgb;
}

vec3 SampleClamped(PostBounds b, vec2 offset)
{
    return SampleClamped(b.pos + offset, b.minTexel, b.maxTexel, b.invTexSize);
}

vec3 SampleClampedPos(PostBounds b, vec2 pos)
{
    return SampleClamped(pos, b.minTexel, b.maxTexel, b.invTexSize);
}

vec3 SampleClampedUv(PostBounds b, vec2 uv)
{
    return SampleClamped(srcRect.xy + uv * srcRect.zw, b.minTexel, b.maxTexel, b.invTexSize);
}
