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

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec2 stepPx = vec2(max(params.x, 1.0));
    vec3 center = texture(texSrc, clamp(pos, minTexel, maxTexel) * invTexSize).rgb;

    const float threshold = 11.0 / 255.0;
    const vec2 offsets[8] = vec2[8](
        vec2(-1.0,  0.0), vec2( 1.0,  0.0), vec2( 0.0, -1.0), vec2( 0.0,  1.0),
        vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2(-1.0,  1.0), vec2( 1.0,  1.0));

    vec3 acc = center * 4.0;
    float wSum = 4.0;

    for (int i = 0; i < 8; ++i)
    {
        vec3 s = texture(texSrc, clamp(pos + offsets[i] * stepPx, minTexel, maxTexel) * invTexSize).rgb;
        vec3 diff = abs(s - center);
        if (max(diff.r, max(diff.g, diff.b)) <= threshold)
        {
            float w = i < 4 ? 2.0 : 1.0;
            acc += s * w;
            wSum += w;
        }
    }

    FragColor = vec4(clamp(acc / wSum, 0.0, 1.0), 1.0);
}
