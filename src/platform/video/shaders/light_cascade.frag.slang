import color_space;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D field;
[[vk::binding(1, 2)]] Sampler2D farther;

[[vk::binding(0, 3)]]
cbuffer CascadeUbo
{
    float4 grid;
    float4 extent;
    float4 params;
};

static const int kBaseRays = 8;

// A blocker, image edge or negligible throughput terminates this ray.
bool endsRay(float2 uv, float4 s, float dt, float attenStep,
             inout float3 sum, inout float transmission)
{
    if (any(uv < float2(0.0, 0.0)) || any(uv >= float2(1.0, 1.0)))
        return true;
    if (s.a >= 0.995)
    {
        sum += transmission * s.rgb;
        return true;
    }
    if (s.a > 1e-4)
    {
        // A long step covers up to 4/3 texels. Conservatively integrate
        // partial coverage to keep thin opaque walls from transmitting.
        float transSample = dt > 1.0 ? max(1.0 - s.a * dt, 0.0)
                                     : (dt >= 0.999 ? 1.0 - s.a : pow(1.0 - s.a, dt));
        float alpha = 1.0 - transSample;
        sum += transmission * s.rgb * (alpha / s.a);
        transmission *= transSample * attenStep;
    }
    else
    {
        // Transparent space carries distributed source radiance.
        sum += transmission * s.rgb * dt;
        transmission *= attenStep;
    }
    return transmission < 0.004;
}

// Beer-Lambert attenuation follows the length of the interval, independent of fetch grouping.
float3 march(float2 start, float2 end, float3 incident, float2 invFieldSize, float decayRate)
{
    float2 delta = end - start;
    float dist = length(delta);
    if (dist < 1e-3)
        return incident;

    // At level L the atlas has 4 * 2^L directional tiles and probe pitch
    // spacing * 2^L. Only the four-pixel tiers thin out long intervals. The
    // nearest two intervals still resolve one logical pixel per step.
    bool coarseFar = grid.z >= 16.0 && grid.z >= grid.w && params.w < 1.0;
    int steps = max(1, int(ceil(dist * (coarseFar ? 0.75 : 1.0))));
    float invSteps = 1.0 / float(steps);
    float dt = dist * invSteps;
    float2 stepUV = (delta * invSteps) * invFieldSize;
    float2 uv = start * invFieldSize + stepUV * 0.5;
    float attenStep = exp2(-decayRate * kLog2E * dt);
    float transmission = 1.0;
    float3 sum = float3(0.0, 0.0, 0.0);

    // A ray starting in a wall should cost a single sample.
    if (endsRay(uv, field.SampleLevel(uv, 0.0), dt, attenStep, sum, transmission))
        return sum;
    uv += stepUV;

    // Independent clamped fetches can overlap. Accumulate in ray order so a
    // short final group or early blocker excludes every unused sample.
    for (int i = 1; i < steps; i += 4)
    {
        float2 second = uv + stepUV;
        float2 third = second + stepUV;
        float2 fourth = third + stepUV;
        float4 s0 = field.SampleLevel(uv, 0.0);
        float4 s1 = field.SampleLevel(second, 0.0);
        float4 s2 = field.SampleLevel(third, 0.0);
        float4 s3 = field.SampleLevel(fourth, 0.0);

        if (endsRay(uv, s0, dt, attenStep, sum, transmission))
            return sum;
        if (i + 1 >= steps)
            break;
        if (endsRay(second, s1, dt, attenStep, sum, transmission))
            return sum;
        if (i + 2 >= steps)
            break;
        if (endsRay(third, s2, dt, attenStep, sum, transmission))
            return sum;
        if (i + 3 >= steps)
            break;
        if (endsRay(fourth, s3, dt, attenStep, sum, transmission))
            return sum;
        uv = fourth + stepUV;
    }
    return sum + transmission * incident;
}

float3 sampleFarBilinear(float2 size, float2 next, int direction, float2 invFarSize)
{
    float tileX = size.x * float(direction);
    float2 farUv = float2(clamp(tileX + next.x + 0.5, tileX + 0.5, tileX + size.x - 0.5),
                          next.y + 0.5) *
                   invFarSize;
    return farther.SampleLevel(farUv, 0.0).rgb;
}

// C0 uses eight directions. Other levels index their own tile directly.
float3 sampleFarCorner(float2 size, float2 q, int dir, bool smoothC0)
{
    float3 center = farther.Load(int3(int(size.x * float(dir) + q.x), int(q.y), 0)).rgb;
    if (!smoothC0)
        return center;
    int prevDir = (dir + kBaseRays - 1) & (kBaseRays - 1);
    int nextDir = (dir + 1) & (kBaseRays - 1);
    float3 prevC = farther.Load(int3(int(size.x * float(prevDir) + q.x), int(q.y), 0)).rgb;
    float3 nextC = farther.Load(int3(int(size.x * float(nextDir) + q.x), int(q.y), 0)).rgb;
    return center * 0.64 + (prevC + nextC) * 0.18;
}

float3 mergeRay(float2 probe, int direction, float invCount,
                float2 invFieldSize, float2 invFarSize, float decayRate,
                float2 farSize, float farStride)
{
    float angle = (float(direction) + 0.5) * invCount;
    float2 axis = float2(cos(angle), sin(angle));
    float2 start = probe + axis * params.x;
    float2 offset = axis * params.y;
    if (params.z == 0.0)
        return march(start, probe + offset, float3(0.0, 0.0, 0.0), invFieldSize, decayRate);

    float2 next = clamp(probe / farStride - 0.5, float2(0.0, 0.0), farSize - 1.0);

    if (params.w < 1.0)
    {
        // Only empty far intervals can share one visibility ray. A lit corner can sit behind
        // a wall even when the path to the interpolated endpoint is clear.
        float3 farLight = sampleFarBilinear(farSize, next, direction, invFarSize);
        if (max3(farLight) <= 0.0)
        {
            float2 endPos = (next + 0.5) * farStride + offset;
            return march(start, endPos, farLight, invFieldSize, decayRate);
        }
    }

    // Test the path to each lit far corner before interpolating its light.
    float2 baseQ = floor(next);
    float2 fracQ = next - baseQ;
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 4; ++i)
    {
        float2 corner = float2(float(i & 1), float(i >> 1));
        float2 weight = lerp(1.0 - fracQ, fracQ, corner);
        float w = weight.x * weight.y;
        if (w <= 0.0)
            continue;
        float2 q = min(baseQ + corner, farSize - 1.0);
        float3 farLight = sampleFarCorner(farSize, q, direction, false);
        float2 endPos = (q + 0.5) * farStride + offset;
        sum += w * march(start, endPos, farLight, invFieldSize, decayRate);
    }
    return sum;
}

// Cache the 4 far-probe corners once per C0 direction and march both angular sub-rays against them.
float3 mergeC0Pair(float2 probe, int direction, float invCount, float2 invFieldSize,
                   float decayRate, float2 farSize, float farStride)
{
    static const float kJitters[2] = { -0.25, 0.25 };
    if (params.z == 0.0)
    {
        // A standalone first cascade has no far atlas to sample.
        float3 pair = 0.0;
        for (int j = 0; j < 2; ++j)
        {
            float angle = (float(direction) + 0.5 + kJitters[j]) * invCount;
            float2 axis = float2(cos(angle), sin(angle));
            pair += march(probe + axis * params.x, probe + axis * params.y, 0.0,
                          invFieldSize, decayRate);
        }
        return pair;
    }
    float2 next = clamp(probe / farStride - 0.5, float2(0.0, 0.0), farSize - 1.0);
    float2 baseQ = floor(next);
    float2 fracQ = next - baseQ;
    float3 farLights[4];
    float2 endBases[4];
    float weights[4];
    float farPeak = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        float2 corner = float2(float(i & 1), float(i >> 1));
        float2 weight = lerp(1.0 - fracQ, fracQ, corner);
        weights[i] = weight.x * weight.y;
        if (weights[i] <= 0.0)
        {
            farLights[i] = float3(0.0, 0.0, 0.0);
            endBases[i] = float2(0.0, 0.0);
            continue;
        }
        float2 q = min(baseQ + corner, farSize - 1.0);
        farLights[i] = sampleFarCorner(farSize, q, direction, true);
        farPeak = max(farPeak, max3(farLights[i]));
        endBases[i] = (q + 0.5) * farStride;
    }
    // Include both adjacent angular tiles in the emptiness test. C0 can still contain
    // a small emitter, so one near ray carries the weight of the angular pair.
    if (farPeak == 0.0 && params.w < 1.0)
    {
        float angle = (float(direction) + 0.5) * invCount;
        float2 axis = float2(cos(angle), sin(angle));
        float2 endPos = (next + 0.5) * farStride + axis * params.y;
        return 2.0 * march(probe + axis * params.x, endPos, 0.0, invFieldSize, decayRate);
    }
    float3 total = float3(0.0, 0.0, 0.0);
    for (int s = 0; s < 2; ++s)
    {
        float angle = (float(direction) + 0.5 + kJitters[s]) * invCount;
        float2 axis = float2(cos(angle), sin(angle));
        float2 start = probe + axis * params.x;
        float2 offset = axis * params.y;
        float3 sum = float3(0.0, 0.0, 0.0);
        for (int i = 0; i < 4; ++i)
        {
            if (weights[i] <= 0.0)
                continue;
            float2 endPos = endBases[i] + offset;
            sum += weights[i] * march(start, endPos, farLights[i], invFieldSize, decayRate);
        }
        total += sum;
    }
    return total;
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    int tile = int(input.fragCoord.x / grid.x);
    float2 probe =
        (floor(float2(glslMod(input.fragCoord.x, grid.x), input.fragCoord.y)) + 0.5) * grid.z;
    bool isC0 = grid.w == 1.0;
    int rays = isC0 ? kBaseRays : 2;
    int totalDirs = int(grid.w) * rays;
    float invCount = kTwoPi / float(totalDirs);
    float2 invFieldSize = 1.0 / float2(texSize2D(field));
    float2 invFarSize = 1.0 / float2(texSize2D(farther));
    float2 farSize = ceil(grid.xy * 0.5);
    float farStride = grid.z * 2.0;
    // Quality changes probe spacing, never absorption per logical pixel.
    static const float decayRate = 0.020;

    float3 sum = float3(0.0, 0.0, 0.0);
    if (isC0)
    {
        // Two angular sub-samples per C1 cone remove discrete 8-ray penumbra striping at C0.
        for (int i = 0; i < rays; ++i)
        {
            sum += mergeC0Pair(probe, i, invCount, invFieldSize, decayRate, farSize, farStride);
        }
        return float4(sum / float(rays * 2), 1.0);
    }
    for (int i = 0; i < rays; ++i)
    {
        sum += mergeRay(probe, tile * rays + i, invCount, invFieldSize, invFarSize,
                        decayRate, farSize, farStride);
    }
    return float4(sum / float(rays), 1.0);
}
