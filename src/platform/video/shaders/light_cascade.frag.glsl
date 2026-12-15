#version 450
layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D field;
layout(set = 2, binding = 1) uniform sampler2D farther;
layout(set = 3, binding = 0) uniform CascadeUbo
{
    vec4 grid;
    vec4 extent;
    vec4 params;
};
layout(location = 0) out vec4 result;

vec3 march(vec2 start, vec2 end, vec3 incident)
{
    vec2 delta = end - start;
    int steps = max(1, int(ceil(length(delta))));
    vec2 stepUV = delta / (float(steps) * vec2(textureSize(field, 0)));
    vec2 uv = start / vec2(textureSize(field, 0)) + stepUV * 0.5;
    float transmission = 1.0;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < steps; ++i, uv += stepUV)
    {
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
            return sum;
        vec4 sampleLight = textureLod(field, uv, 0.0);
        sum += transmission * sampleLight.rgb;
        transmission *= (1.0 - sampleLight.a) * (params.w > 0.0 ? 0.989 : 0.97);
        if (transmission < 0.004)
            return sum;
    }
    return sum + transmission * incident;
}

vec3 mergeRay(vec2 probe, int direction, int count)
{
    float angle = (float(direction) + 0.5) * 6.28318530718 / float(count);
    vec2 axis = vec2(cos(angle), sin(angle));
    vec2 start = probe + axis * params.x;
    vec2 offset = axis * params.y;
    if (params.z == 0.0)
        return march(start, probe + offset, vec3(0.0));

    vec2 size = ceil(grid.xy * 0.5);
    float stride = grid.z * 2.0;
    vec2 next = clamp(probe / stride - 0.5, vec2(0.0), size - 1.0);
    vec2 tile = vec2(size.x * float(direction), 0.0);
    if (params.w == 0.0)
    {
        vec2 uv = (tile + next + 0.5) / vec2(textureSize(farther, 0));
        return march(start, probe + offset, textureLod(farther, uv, 0.0).rgb);
    }

    // Each segment meets the corresponding far probe before interpolation.
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 corner = vec2(i & 1, i >> 1);
        vec2 weight = mix(1.0 - fract(next), fract(next), corner);
        vec2 q = min(floor(next) + corner, size - 1.0);
        vec3 farLight = texelFetch(farther, ivec2(tile + q), 0).rgb;
        sum += weight.x * weight.y * march(start, (q + 0.5) * stride + offset, farLight);
    }
    return sum;
}

void main()
{
    int tile = int(gl_FragCoord.x / grid.x);
    vec2 probe = (floor(vec2(mod(gl_FragCoord.x, grid.x), gl_FragCoord.y)) + 0.5) * grid.z;
    int rays = grid.w == 1.0 ? 8 : 2;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < rays; ++i)
        sum += mergeRay(probe, tile * rays + i, int(grid.w) * rays);
    result = vec4(sum / float(rays), 1.0);
}
