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

const float kTwoPi = 6.28318530718;

// Step-length-invariant Beer-Lambert raymarch so cascade transitions never ring or double-count.
vec3 march(vec2 start, vec2 end, vec3 incident, vec2 invFieldSize, float decayRate)
{
    vec2 delta = end - start;
    float dist = length(delta);
    if (dist < 1e-3)
        return incident;

    int steps = max(1, int(ceil(dist)));
    float invSteps = 1.0 / float(steps);
    float dt = dist * invSteps;
    vec2 stepUV = (delta * invSteps) * invFieldSize;
    vec2 uv = start * invFieldSize + stepUV * 0.5;
    float attenStep = exp(-decayRate * dt);
    float transmission = 1.0;
    vec3 sum = vec3(0.0);

    for (int i = 0; i < steps; ++i, uv += stepUV)
    {
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
            return sum;
        vec4 s = textureLod(field, uv, 0.0);
        if (s.a >= 0.995)
            return sum + transmission * s.rgb;
        if (s.a > 1e-4)
        {
            float transSample = pow(1.0 - s.a, dt);
            float alpha = 1.0 - transSample;
            sum += transmission * s.rgb * (alpha / s.a);
            transmission *= transSample * attenStep;
        }
        else
        {
            transmission *= attenStep;
        }
        if (transmission < 0.004)
            return sum;
    }
    return sum + transmission * incident;
}

vec3 sampleFarBilinear(vec2 size, vec2 next, int direction, int totalDirs, bool smoothC0,
                       vec2 invFarSize)
{
    int dir = ((direction % totalDirs) + totalDirs) % totalDirs;
    float tileX = size.x * float(dir);
    vec2 farUv = vec2(clamp(tileX + next.x + 0.5, tileX + 0.5, tileX + size.x - 0.5),
                      next.y + 0.5) * invFarSize;
    vec3 center = textureLod(farther, farUv, 0.0).rgb;
    if (!smoothC0)
        return center;
    int prevDir = (dir + totalDirs - 1) % totalDirs;
    int nextDir = (dir + 1) % totalDirs;
    float prevX = size.x * float(prevDir);
    float nextX = size.x * float(nextDir);
    vec3 prevC = textureLod(farther,
                            vec2(clamp(prevX + next.x + 0.5, prevX + 0.5, prevX + size.x - 0.5),
                                 next.y + 0.5) * invFarSize,
                            0.0).rgb;
    vec3 nextC = textureLod(farther,
                            vec2(clamp(nextX + next.x + 0.5, nextX + 0.5, nextX + size.x - 0.5),
                                 next.y + 0.5) * invFarSize,
                            0.0).rgb;
    return center * 0.64 + (prevC + nextC) * 0.18;
}

vec3 sampleFarCorner(vec2 size, vec2 q, int direction, int totalDirs, bool smoothC0)
{
    int dir = ((direction % totalDirs) + totalDirs) % totalDirs;
    vec3 center = texelFetch(farther, ivec2(size.x * float(dir) + q.x, q.y), 0).rgb;
    if (!smoothC0)
        return center;
    int prevDir = (dir + totalDirs - 1) % totalDirs;
    int nextDir = (dir + 1) % totalDirs;
    vec3 prevC = texelFetch(farther, ivec2(size.x * float(prevDir) + q.x, q.y), 0).rgb;
    vec3 nextC = texelFetch(farther, ivec2(size.x * float(nextDir) + q.x, q.y), 0).rgb;
    return center * 0.64 + (prevC + nextC) * 0.18;
}

vec3 mergeRay(vec2 probe, int direction, float angleJitter, int totalDirs, float invCount,
              vec2 invFieldSize, vec2 invFarSize, float decayRate, bool isC0)
{
    float angle = (float(direction) + 0.5 + angleJitter) * invCount;
    vec2 axis = vec2(cos(angle), sin(angle));
    vec2 start = probe + axis * params.x;
    vec2 offset = axis * params.y;
    if (params.z == 0.0)
        return march(start, probe + offset, vec3(0.0), invFieldSize, decayRate);

    vec2 size = ceil(grid.xy * 0.5);
    float farStride = grid.z * 2.0;
    vec2 next = clamp(probe / farStride - 0.5, vec2(0.0), size - 1.0);

    if (params.w == 0.0 && !isC0)
    {
        // Align march endpoint with the bilinearly interpolated far probe and clamp inside tile.
        vec2 farPos = (next + 0.5) * farStride;
        vec2 endPos = farPos + offset;
        vec3 farLight = sampleFarBilinear(size, next, direction, totalDirs, false, invFarSize);
        if (dot(endPos - start, axis) <= 0.0)
            return farLight;
        return march(start, endPos, farLight, invFieldSize, decayRate);
    }

    // Bilinear fix: march from near interval start to each of the 4 far-probe interval starts.
    // Also applied at C0 in low quality for smooth, ringing-free reconstruction.
    vec2 baseQ = floor(next);
    vec2 fracQ = next - baseQ;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; ++i)
    {
        vec2 corner = vec2(float(i & 1), float(i >> 1));
        vec2 weight = mix(1.0 - fracQ, fracQ, corner);
        float w = weight.x * weight.y;
        if (w <= 0.0)
            continue;
        vec2 q = min(baseQ + corner, size - 1.0);
        vec3 farLight = sampleFarCorner(size, q, direction, totalDirs, isC0);
        vec2 endPos = (q + 0.5) * farStride + offset;
        if (dot(endPos - start, axis) <= 0.0)
            sum += w * farLight;
        else
            sum += w * march(start, endPos, farLight, invFieldSize, decayRate);
    }
    return sum;
}

void main()
{
    int tile = int(gl_FragCoord.x / grid.x);
    vec2 probe = (floor(vec2(mod(gl_FragCoord.x, grid.x), gl_FragCoord.y)) + 0.5) * grid.z;
    bool isC0 = grid.w == 1.0;
    int rays = isC0 ? 8 : 2;
    int totalDirs = int(grid.w) * rays;
    float invCount = kTwoPi / float(totalDirs);
    vec2 invFieldSize = 1.0 / vec2(textureSize(field, 0));
    vec2 invFarSize = 1.0 / vec2(textureSize(farther, 0));
    float decayRate = params.w > 0.0 ? 0.011 : 0.020;

    vec3 sum = vec3(0.0);
    if (isC0)
    {
        // Two angular sub-samples per C1 cone remove discrete 8-ray penumbra striping at C0.
        for (int i = 0; i < rays; ++i)
        {
            sum += mergeRay(probe, i, -0.25, totalDirs, invCount, invFieldSize, invFarSize,
                            decayRate, true);
            sum += mergeRay(probe, i, 0.25, totalDirs, invCount, invFieldSize, invFarSize,
                            decayRate, true);
        }
        result = vec4(sum / float(rays * 2), 1.0);
        return;
    }
    for (int i = 0; i < rays; ++i)
    {
        sum += mergeRay(probe, tile * rays + i, 0.0, totalDirs, invCount, invFieldSize, invFarSize,
                        decayRate, false);
    }
    result = vec4(sum / float(rays), 1.0);
}
