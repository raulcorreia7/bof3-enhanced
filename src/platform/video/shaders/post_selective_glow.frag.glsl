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

// Compare displayed RGB against authored palette keys. Anti-aliased edges fade
// smoothly out of the selected range. No extra texture, pass or readback.
float colorMask(vec3 c)
{
    float nearest = 3.0;
    for (int i = 0; i < 4 && params[i] >= 0.0; ++i)
    {
        vec3 key = unpackUnorm4x8(uint(params[i])).bgr;
        vec3 delta = c - key;
        nearest = min(nearest, dot(delta, delta));
    }
    return 1.0 - smoothstep(0.0064, 0.0625, nearest);
}
vec3 highlight(vec2 pos)
{
    vec2 p = clamp(pos, srcRect.xy + 0.5, srcRect.xy + srcRect.zw - 0.5);
    vec3 c = texture(texSrc, p / texSize.xy).rgb;
    if (params.x >= 0.0)
    {
        return c * colorMask(c);
    }
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return c * smoothstep(0.55, 0.94, luma);
}

void main()
{
    vec2 p = srcRect.xy + vUv * srcRect.zw;
    vec3 base = texture(texSrc, p / texSize.xy).rgb;
    float radius = max(1.0, srcRect.w / 240.0);
    vec3 halo = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 axis = vec2(i < 2 ? -1.0 : 1.0, i % 2 == 0 ? -1.0 : 1.0);
        halo += highlight(p + axis * radius);
        halo += 0.5 * highlight(p + axis * radius * 2.5);
    }
    // Screen blend cannot darken the original or clip a saturated channel.
    vec3 glow = halo * vec3(0.022, 0.020, 0.018);
    FragColor = vec4(base + (1.0 - base) * glow, 1.0);
}
