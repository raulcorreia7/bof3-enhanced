import color_space;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    float4 fragCoord : SV_Position;
};

[[vk::binding(0, 2)]] Sampler2D field;
[[vk::binding(1, 2)]] Sampler2D farther;
[[vk::binding(2, 2)]] Sampler2D occupancy;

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
    // The logical field encodes depth breaks as opaque cells. A filtered tap
    // straddling a break must not carry a far corner through its solid half.
    static const float kOpaque = 0.995;
    static const float kHalfCoverage = 0.5;
    if (s.a >= kHalfCoverage && s.a < kOpaque)
    {
        float4 cell = field.Load(int3(int2(uv * float2(texSize2D(field))), 0));
        if (cell.a >= kOpaque)
            s = cell;
    }
    if (s.a >= kOpaque)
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

// Distances stay relative to the probe. Subtracting screen-space endpoints can
// round an integral interval up by one tap as the camera scrolls.
float3 march(float2 probe, float2 startOffset, float2 delta, float3 incident,
             float2 invFieldSize, float decayRate)
{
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

    // A fixed subtexel grid keeps the bilinear footprint stable. Independent
    // offsets avoid accumulating roundoff over long, grazing rays.
    static const float kSubtexels = 256.0;
    float2 probeGrid = probe * kSubtexels;
    float2 invGrid = invFieldSize / kSubtexels;
    float2 stepGrid = delta * (invSteps * kSubtexels);
    float2 first = startOffset * kSubtexels + stepGrid * 0.5;
    float attenStep = exp2(-decayRate * kLog2E * dt);
    float transmission = 1.0;
    float3 sum = float3(0.0, 0.0, 0.0);

    // Overlap fetches in the same interval. Accumulate in ray order so a
    // short final group or early blocker excludes every unused sample.
    for (int i = 0; i < steps; i += 4)
    {
        float2 t0 = (probeGrid + round(first + stepGrid * float(i))) * invGrid;
        float2 t1 = (probeGrid + round(first + stepGrid * (float(i) + 1.0))) * invGrid;
        float2 t2 = (probeGrid + round(first + stepGrid * (float(i) + 2.0))) * invGrid;
        float2 t3 = (probeGrid + round(first + stepGrid * (float(i) + 3.0))) * invGrid;
        float4 s0 = field.SampleLevel(t0, 0.0);
        float4 s1 = field.SampleLevel(t1, 0.0);
        float4 s2 = field.SampleLevel(t2, 0.0);
        float4 s3 = field.SampleLevel(t3, 0.0);
        if (endsRay(t0, s0, dt, attenStep, sum, transmission))
            return sum;
        if (i + 1 >= steps)
            break;
        if (endsRay(t1, s1, dt, attenStep, sum, transmission))
            return sum;
        if (i + 2 >= steps)
            break;
        if (endsRay(t2, s2, dt, attenStep, sum, transmission))
            return sum;
        if (i + 3 >= steps)
            break;
        if (endsRay(t3, s3, dt, attenStep, sum, transmission))
            return sum;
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

// Each far tile already integrates both sub-rays of its cone. Mixing adjacent
// tiles before testing visibility would let light turn around thin blockers.
float3 sampleFarCorner(float2 size, float2 q, int dir)
{
    return farther.Load(int3(int(size.x * float(dir) + q.x), int(q.y), 0)).rgb;
}

// Each texel contains the union of occupied columns between two inclusive
// row indices. Normalized centers also map to white on the 1x1 fallback.
static const uint kTileCount = 32u;
static const float kFilterGuard = 2.0;

uint emitterTiles(float2 range)
{
    uint4 b = uint4(round(occupancy.SampleLevel((range + 0.5) * (1.0 / float(kTileCount)), 0.0) * 255.0));
    return b.x | (b.y << 8u) | (b.z << 16u) | (b.w << 24u);
}

bool containsLight(float2 lower, float2 upper, float2 invFieldSize, uint tiles)
{
    // Include bilinear support, subtexel snapping and fractional row edges.
    float2 scale = float(kTileCount) * invFieldSize;
    uint2 lo = uint2(clamp((lower - kFilterGuard) * scale, 0.0, float(kTileCount - 1u)));
    uint2 hi = uint2(clamp((upper + kFilterGuard) * scale, 0.0, float(kTileCount - 1u)));
    uint columns = (~0u << lo.x) & (~0u >> (kTileCount - 1u - hi.x));
    if ((columns & tiles) == 0u)
        return false;
    return (columns & emitterTiles(float2(lo.y, hi.y))) != 0u;
}

float3 mergeRay(float2 probe, int direction, float invCount,
                float2 invFieldSize, float2 invFarSize, float decayRate,
                float2 farSize, float farStride, bool hasSource, uint tiles)
{
    float angle = (float(direction) + 0.5) * invCount;
    float2 axis = float2(cos(angle), sin(angle));
    float2 start = axis * params.x;
    float2 offset = axis * (params.y - params.x);
    float2 begin = probe + start;
    float2 finish = begin + offset;
    if (params.z == 0.0)
    {
        if (!containsLight(min(begin, finish), max(begin, finish), invFieldSize, tiles))
            return 0.0;
        return march(probe, start, offset, 0.0, invFieldSize, decayRate);
    }

    float2 next = clamp(probe / farStride - 0.5, float2(0.0, 0.0), farSize - 1.0);

    if (params.w < 1.0)
    {
        // Only empty far intervals can share one visibility ray. A lit corner can sit behind
        // a wall even when the path to the interpolated endpoint is clear.
        float3 farLight = sampleFarBilinear(farSize, next, direction, invFarSize);
        if (max3(farLight) <= 0.0)
        {
            if (!hasSource)
                return 0.0;
            float2 delta = ((next + 0.5) * farStride - probe) + offset;
            float2 end = begin + delta;
            if (!containsLight(min(begin, end), max(begin, end), invFieldSize, tiles))
                return 0.0;
            return march(probe, start, delta, farLight, invFieldSize, decayRate);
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
        float3 farLight = sampleFarCorner(farSize, q, direction);
        float2 delta = ((q + 0.5) * farStride - probe) + offset;
        float2 end = begin + delta;
        if (max3(farLight) <= 0.0 &&
            !containsLight(min(begin, end), max(begin, end), invFieldSize, tiles))
            continue;
        sum += w * march(probe, start, delta, farLight, invFieldSize, decayRate);
    }
    return sum;
}

// Cache the 4 far-probe corners once per C0 direction and march both angular sub-rays against them.
float3 mergeC0Pair(float2 probe, int direction, float invCount, float2 invFieldSize,
                   float decayRate, float2 farSize, float farStride, bool hasSource)
{
    static const float kJitters[2] = { -0.25, 0.25 };
    if (params.z == 0.0)
    {
        if (!hasSource)
            return 0.0;
        // A standalone first cascade has no far atlas to sample.
        float3 pair = 0.0;
        for (int j = 0; j < 2; ++j)
        {
            float angle = (float(direction) + 0.5 + kJitters[j]) * invCount;
            float2 axis = float2(cos(angle), sin(angle));
            pair += march(probe, 0.0, axis * params.y, 0.0, invFieldSize, decayRate);
        }
        return pair;
    }
    float2 next = clamp(probe / farStride - 0.5, float2(0.0, 0.0), farSize - 1.0);
    float2 baseQ = floor(next);
    float2 fracQ = next - baseQ;
    float3 farLights[4];
    float2 cornerOffsets[4];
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
            cornerOffsets[i] = float2(0.0, 0.0);
            continue;
        }
        float2 q = min(baseQ + corner, farSize - 1.0);
        farLights[i] = sampleFarCorner(farSize, q, direction);
        farPeak = max(farPeak, max3(farLights[i]));
        cornerOffsets[i] = (q + 0.5) * farStride - probe;
    }
    if (!hasSource && farPeak == 0.0)
        return 0.0;
    // C0 can still contain a small emitter, so one near ray carries the pair.
    if (farPeak == 0.0 && params.w < 1.0)
    {
        float angle = (float(direction) + 0.5) * invCount;
        float2 axis = float2(cos(angle), sin(angle));
        float2 delta = ((next + 0.5) * farStride - probe) + axis * params.y;
        return 2.0 * march(probe, 0.0, delta, 0.0, invFieldSize, decayRate);
    }
    float3 total = float3(0.0, 0.0, 0.0);
    for (int s = 0; s < 2; ++s)
    {
        float angle = (float(direction) + 0.5 + kJitters[s]) * invCount;
        float2 axis = float2(cos(angle), sin(angle));
        float2 offset = axis * params.y;
        float3 sum = float3(0.0, 0.0, 0.0);
        for (int i = 0; i < 4; ++i)
        {
            if (weights[i] <= 0.0 || (!hasSource && max3(farLights[i]) <= 0.0))
                continue;
            float2 delta = cornerOffsets[i] + offset;
            sum += weights[i] * march(probe, 0.0, delta, farLights[i], invFieldSize, decayRate);
        }
        total += sum;
    }
    return total;
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    uint tiles = emitterTiles(float2(0.0, float(kTileCount - 1u)));
    if (tiles == 0u)
        return float4(0.0, 0.0, 0.0, 1.0);
    int tile = int(input.fragCoord.x / grid.x);
    float2 probe = (input.fragCoord.xy - float2(float(tile) * grid.x, 0.0)) * grid.z;
    bool isC0 = grid.w == 1.0;
    int rays = isC0 ? kBaseRays : 2;
    int totalDirs = int(grid.w) * rays;
    float invCount = kTwoPi / float(totalDirs);
    float2 invFieldSize = 1.0 / float2(texSize2D(field));
    float2 invFarSize = 1.0 / float2(texSize2D(farther));
    float2 farSize = ceil(grid.xy * 0.5);
    float farStride = grid.z * 2.0;
    // A corner of the next, twice-spaced, probe grid can extend the ray
    // by at most one and a half current probe intervals on either axis.
    float radius = params.y + 1.5 * grid.z;
    bool hasSource = containsLight(probe - radius, probe + radius, invFieldSize, tiles);
    // Quality changes probe spacing, never absorption per logical pixel.
    static const float decayRate = 0.013;

    float3 sum = float3(0.0, 0.0, 0.0);
    if (isC0)
    {
        // C0 starts on a texel corner. Every first tap lies within half a
        // texel, so four black opaque neighbors stop every direction.
        float4 center = field.SampleLevel(probe * invFieldSize, 0.0);
        if (center.a >= 1.0 && max3(center.rgb) <= 0.0)
            return float4(0.0, 0.0, 0.0, 1.0);
        // Two angular sub-samples per C1 cone remove discrete 8-ray penumbra striping at C0.
        for (int i = 0; i < rays; ++i)
        {
            sum += mergeC0Pair(probe, i, invCount, invFieldSize, decayRate, farSize, farStride, hasSource);
        }
        return float4(sum / float(rays * 2), 1.0);
    }
    for (int i = 0; i < rays; ++i)
    {
        sum += mergeRay(probe, tile * rays + i, invCount, invFieldSize, invFarSize,
                        decayRate, farSize, farStride, hasSource, tiles);
    }
    return float4(sum / float(rays), 1.0);
}
