struct UpscaleUboData
{
    int srcW;
    int srcH;
    int scale;
    int twinActive;
    int twinMaskX;
    int twinMaskY;
    int twinOffX;
    int twinOffY;
    int twinOriginU;
    int twinOriginV;
    int pad0;
    int pad1;
};

[[vk::binding(0, 0)]] Sampler2D srcTex;
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> dstTex;
[[vk::binding(0, 2)]] ConstantBuffer<UpscaleUboData> upscaleUbo;

uint packRgba8(float4 c)
{
    uint4 q = uint4(clamp(c, 0.0, 1.0) * 255.0 + 0.5);
    return q.r | (q.g << 8u) | (q.b << 16u) | (q.a << 24u);
}

float4 unpackPx(uint p)
{
    return float4(
        float(p & 255u),
        float((p >> 8u) & 255u),
        float((p >> 16u) & 255u),
        float((p >> 24u) & 255u)) / 255.0;
}

uint sampleSrc(int x, int y)
{
    int sx = x;
    int sy = y;
    if (upscaleUbo.twinActive != 0)
    {
        int gu = (upscaleUbo.twinOriginU + x) & 255;
        int gv = (upscaleUbo.twinOriginV + y) & 255;
        sx = ((gu & upscaleUbo.twinMaskX) | upscaleUbo.twinOffX) - upscaleUbo.twinOriginU;
        sy = ((gv & upscaleUbo.twinMaskY) | upscaleUbo.twinOffY) - upscaleUbo.twinOriginV;
    }
    sx = clamp(sx, 0, upscaleUbo.srcW - 1);
    sy = clamp(sy, 0, upscaleUbo.srcH - 1);
    return packRgba8(srcTex.Load(int3(sx, sy, 0)));
}

uint mmpxLuma(uint c)
{
    if (c == 0u)
    {
        return 0u;
    }
    return (c & 255u) + ((c >> 8u) & 255u) + ((c >> 16u) & 255u) + 1u;
}

bool anyEq3(uint v, uint a, uint b, uint c)
{
    return v == a || v == b || v == c;
}

bool noneEq4(uint v, uint a, uint b, uint c, uint d)
{
    return v != a && v != b && v != c && v != d;
}

uint evalCorner(uint e, uint s1, uint s2, uint o1, uint o2, uint d0, uint d1, uint d2, uint p1,
                uint p2)
{
    if (s1 != s2 || s1 == o1 || s1 == o2)
    {
        return e;
    }
    uint le = mmpxLuma(e);
    uint ls = mmpxLuma(s1);
    bool lumaOk = (le >= ls) || (e == d0);
    bool diagOk = anyEq3(e, d0, d1, d2);
    bool sharpOk = (le < ls) || (d0 != s1) || (e != p1) || (e != p2);
    return (lumaOk && diagOk && sharpOk) ? s1 : e;
}

groupshared uint sTile[12][12];

[shader("compute")]
[numthreads(8, 8, 1)]
void main(
    uint3 groupId : SV_GroupID,
    uint3 localId : SV_GroupThreadID,
    uint3 globalId : SV_DispatchThreadID,
    uint localIndex : SV_GroupIndex)
{
    int tileX = int(groupId.x) * 8;
    int tileY = int(groupId.y) * 8;
    uint tid = localIndex;
    for (uint idx = tid; idx < 144u; idx += 64u)
    {
        int ly = int(idx / 12u);
        int lx = int(idx - uint(ly) * 12u);
        sTile[ly][lx] = sampleSrc(tileX + lx - 2, tileY + ly - 2);
    }
    GroupMemoryBarrierWithGroupSync();

    int x = int(globalId.x);
    int y = int(globalId.y);
    if (x >= upscaleUbo.srcW || y >= upscaleUbo.srcH)
    {
        return;
    }

    int tx = int(localId.x) + 2;
    int ty = int(localId.y) + 2;
    uint e = sTile[ty][tx];
    uint a = sTile[ty - 1][tx - 1];
    uint b = sTile[ty - 1][tx];
    uint c = sTile[ty - 1][tx + 1];
    uint d = sTile[ty][tx - 1];
    uint f = sTile[ty][tx + 1];
    uint g = sTile[ty + 1][tx - 1];
    uint h = sTile[ty + 1][tx];
    uint i = sTile[ty + 1][tx + 1];

    uint o0 = e;
    uint o1 = e;
    uint o2 = e;
    uint o3 = e;

    if (!(e == b && e == d && e == f && e == h && e == a && e == c && e == g && e == i))
    {
        uint b1 = sTile[ty - 2][tx];
        uint d0 = sTile[ty][tx - 2];
        uint f4 = sTile[ty][tx + 2];
        uint h5 = sTile[ty + 2][tx];

        o0 = evalCorner(e, d, b, h, f, a, c, g, b1, d0);
        o1 = evalCorner(e, b, f, d, h, c, a, i, b1, f4);
        o2 = evalCorner(e, h, d, f, b, g, i, a, d0, h5);
        o3 = evalCorner(e, f, h, b, d, i, g, c, f4, h5);

        if (b != h && d != f && (e == b || e == h || e == d || e == f))
        {
            if (d == b && noneEq4(e, d, b, a, c) && d == g)
            {
                o0 = d;
            }
            if (b == f && noneEq4(e, b, f, c, a) && f == i)
            {
                o1 = f;
            }
            if (d == h && noneEq4(e, d, h, g, i) && d == a)
            {
                o2 = d;
            }
            if (h == f && noneEq4(e, h, f, i, g) && f == c)
            {
                o3 = f;
            }
        }

        if (e != f && e == c && e == i && e == d && e == d0 && f == b && f == h && f != f4)
        {
            o1 = f;
            o3 = f;
        }
        if (e != d && e == a && e == g && e == f && e == f4 && d == b && d == h && d != d0)
        {
            o0 = d;
            o2 = d;
        }
        if (e != h && e == g && e == i && e == b && e == b1 && h == d && h == f && h != h5)
        {
            o2 = h;
            o3 = h;
        }
        if (e != b && e == a && e == c && e == h && e == h5 && b == d && b == f && b != b1)
        {
            o0 = b;
            o1 = b;
        }
    }

    int2 base = int2(x * 2, y * 2);
    dstTex[base + int2(0, 0)] = unpackPx(o0);
    dstTex[base + int2(1, 0)] = unpackPx(o1);
    dstTex[base + int2(0, 1)] = unpackPx(o2);
    dstTex[base + int2(1, 1)] = unpackPx(o3);
}
