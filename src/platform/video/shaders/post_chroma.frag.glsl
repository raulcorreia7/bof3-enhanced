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

vec3 RgbToYCbCr(vec3 c)
{
    float y = dot(c, vec3(0.299, 0.587, 0.114));
    return vec3(y, (c.b - y) * 0.564334, (c.r - y) * 0.713267);
}

vec3 YCbCrToRgb(vec3 ycc)
{
    return clamp(vec3(
        ycc.x + 1.402 * ycc.z,
        ycc.x - 0.344136 * ycc.y - 0.714136 * ycc.z,
        ycc.x + 1.772 * ycc.y), 0.0, 1.0);
}

vec3 SampleYcc(vec2 pos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return RgbToYCbCr(texture(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize).rgb);
}

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec3 cM = SampleYcc(pos, minTexel, maxTexel, invTexSize);
    vec2 chromaSum = cM.yz * 4.0;
    float weightSum = 4.0;

    const vec2 offsets[8] = vec2[8](
        vec2(-1.0,  0.0), vec2( 1.0,  0.0),
        vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2(-2.0,  0.0), vec2( 2.0,  0.0),
        vec2(-1.0, -1.0), vec2( 1.0,  1.0));
    const float baseWeights[8] = float[8](2.5, 2.5, 1.5, 1.5, 1.0, 1.0, 0.75, 0.75);

    for (int i = 0; i < 8; ++i)
    {
        vec3 s = SampleYcc(pos + offsets[i], minTexel, maxTexel, invTexSize);
        float dl = abs(s.x - cM.x);
        float dc = length(s.yz - cM.yz);
        float w = baseWeights[i] * exp(-(dl * 10.0 + dc * 6.0));
        chromaSum += s.yz * w;
        weightSum += w;
    }

    FragColor = vec4(YCbCrToRgb(vec3(cM.x, chromaSum / weightSum)), 1.0);
}
