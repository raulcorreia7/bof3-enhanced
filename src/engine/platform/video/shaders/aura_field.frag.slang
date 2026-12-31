// Fullscreen triangle over mask-local tiles. Render horizontal then vertical.
// source0 is the visible seed plane. rowPass is the horizontal output on pass 2.
#ifdef AURA_WEBGPU
[[vk::binding(0, 2)]] Texture2D<float4> source0;
[[vk::binding(1, 2)]] Texture2D<float4> rowPass;
#else
[[vk::binding(0, 2)]] Sampler2D source0;
[[vk::binding(1, 2)]] Sampler2D rowPass;
#endif
[[vk::binding(0, 3)]]
cbuffer Propagation
{
    int2 sizePx;
    int vertical;
    int reserved;
};

// Source RGBA16F: path admission, bounce weight, signed height, row+1.
// Body pixels have R=G=0. Only active visible body pixels have A>0.
[shader("fragment")]
float4 main(float4 sv : SV_Position) : SV_Target0
{
    int2 p = int2(sv.xy);
    float4 nil = float4(0.0);
    float best = 144.0;
    float4 hit = nil;
    [loop] for (int j = -11; j <= 11; ++j)
    {
        int2 q = p + (vertical != 0 ? int2(0, j) : int2(j, 0));
        if (any(q < int2(0)) || any(q >= sizePx))
            continue;
        float4 t;
        if (vertical == 0)
            t = source0.Load(int3(q, 0));
        else
            t = rowPass.Load(int3(q, 0));
        if (t.w < 0.5)
            continue;
        float2 delta = vertical == 0 ? float2(-j, 0) : float2(t.x, -j);
        float cost = dot(delta, delta);
        if (cost < best || (cost == best && t.w < hit.w))
        {
            best = cost;
            hit = float4(delta, t.zw);
        }
    }
    if (vertical == 0 || hit.w < 0.5)
        return hit;
    float4 dst = source0.Load(int3(p, 0));
    if (dst.x <= 0.0 || best < 0.25)
        return nil;
    // A conservative supercover test closes diagonal cracks at a foreground contour.
    int2 v = int2(hit.xy);
    int2 extent = abs(v);
    int2 stepDir = int2(v.x < 0 ? -1 : 1, v.y < 0 ? -1 : 1);
    int2 done = int2(0);
    int2 q = p;
    [loop] for (int n = 0; n < 22; ++n)
    {
        int a = (2 * done.x + 1) * extent.y;
        int b = (2 * done.y + 1) * extent.x;
        if (a == b)
        {
            if (source0.Load(int3(q - int2(stepDir.x, 0), 0)).x <= 0.0 ||
                source0.Load(int3(q - int2(0, stepDir.y), 0)).x <= 0.0)
                return nil;
        }
        if (a <= b)
        {
            q.x -= stepDir.x;
            done.x++;
        }
        if (a >= b)
        {
            q.y -= stepDir.y;
            done.y++;
        }
        if (all(done == extent))
            break;
        if (source0.Load(int3(q, 0)).x <= 0.0)
            return nil;
    }
    // Fractional payloads keep owner indices exact and interpolants out of the pass.
    hit.w += 0.25 * saturate(dst.y);
    return hit;
}
