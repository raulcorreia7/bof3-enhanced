module post_common;

import scene_surface;

[[vk::binding(0, 2)]]
public Sampler2D texSrc;

[[vk::binding(0, 3)]]
public cbuffer PostUbo
{
    public float4 srcRect;
    public float4 texSize;
    public float4 params;
};

public struct PostBounds
{
    public float2 invTexSize;
    public float2 minTexel;
    public float2 maxTexel;
    public float2 pos;
};

public PostBounds ComputePostBounds(float2 vUv)
{
    PostBounds b;
    b.invTexSize = 1.0 / texSize.xy;
    b.minTexel = srcRect.xy + 0.5;
    b.maxTexel = srcRect.xy + srcRect.zw - 0.5;
    b.pos = srcRect.xy + vUv * srcRect.zw;
    return b;
}

// Alpha carries world ownership until the last light-producing filter.
// Background and STP bits are not opacity in this intermediate surface.
public float4 SamplePaint(PostBounds b, float2 offset = float2(0.0))
{
    return texSrc.SampleLevel(clamp(b.pos + offset, b.minTexel, b.maxTexel) * b.invTexSize, 0.0);
}

public bool ContainsActor(float4 alpha)
{
    return any(abs(min(alpha, 1.0 - alpha) - kActorSample) <= kAlphaTolerance);
}

// Test the full bilinear footprint before treating a bright tap as a lamp.
public bool ActorFootprint(PostBounds b, float2 offset)
{
    float2 uv = clamp(b.pos + offset, b.minTexel, b.maxTexel) * b.invTexSize;
    return ContainsActor(gatherChannel(texSrc, uv, 3));
}

public float3 SampleClamped(float2 pos, float2 minTexel, float2 maxTexel, float2 invTexSize)
{
    return texSrc.SampleLevel(clamp(pos, minTexel, maxTexel) * invTexSize, 0.0).rgb;
}

public float3 SampleClamped(PostBounds b, float2 offset)
{
    return SamplePaint(b, offset).rgb;
}

public float3 SampleClampedPos(PostBounds b, float2 pos)
{
    return SampleClamped(pos, b.minTexel, b.maxTexel, b.invTexSize);
}

public float3 SampleClampedUv(PostBounds b, float2 uv)
{
    return SampleClamped(srcRect.xy + uv * srcRect.zw, b.minTexel, b.maxTexel, b.invTexSize);
}

// Physical output pixels per original console dot, independent of internal resolution.
public float2 rasterDensity()
{
    return texSize.zw / max(params.zy, 1.0);
}

public float rasterVisibility(float density, float low, float high)
{
    return params.w > 0.5 ? smoothstep(low, high, density) : 1.0;
}

public float3 displayRgb(float3 rgb)
{
    return params.w > 0.5 ? max(rgb, 0.0) : saturate(rgb);
}

// The blend pass carries its logical mask rectangle in params. Protect the texels on
// both sides of a sprite outline. Edge classification may run at a different resolution.
public bool terrainFootprint(Sampler2D coverage, float2 uv)
{
    if (params.w <= 0.0)
        return true;
    int2 lo = int2(params.xy);
    int2 hi = lo + int2(params.zw) - 1;
    int2 p = clamp(int2(params.xy + uv * params.zw), lo, hi);
    // 255 is ground and 254 is ground with authored emission.
    static const float kGround = 253.5 / 255.0;
    if (coverage.Load(int3(p, 0)).a < kGround)
        return false;
    int2 l = max(p - 1, lo);
    int2 h = min(p + 1, hi);
    float crossMin = min(min(coverage.Load(int3(l.x, p.y, 0)).a, coverage.Load(int3(h.x, p.y, 0)).a),
                         min(coverage.Load(int3(p.x, l.y, 0)).a, coverage.Load(int3(p.x, h.y, 0)).a));
    if (crossMin < kGround)
        return false;
    return min(min(coverage.Load(int3(l, 0)).a, coverage.Load(int3(h, 0)).a),
               min(coverage.Load(int3(l.x, h.y, 0)).a, coverage.Load(int3(h.x, l.y, 0)).a)) >= kGround;
}
