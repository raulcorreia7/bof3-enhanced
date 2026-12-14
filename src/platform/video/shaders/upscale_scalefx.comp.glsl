#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D srcTex;
layout(set = 1, binding = 0, rgba8) writeonly uniform image2D dstTex;
layout(set = 2, binding = 0) uniform UpscaleUbo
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

uint sampleSrc(int x, int y)
{
    int sx = x;
    int sy = y;
    if (twinActive != 0)
    {
        int gu = (twinOriginU + x) & 255;
        int gv = (twinOriginV + y) & 255;
        sx = ((gu & twinMaskX) | twinOffX) - twinOriginU;
        sy = ((gv & twinMaskY) | twinOffY) - twinOriginV;
    }
    sx = clamp(sx, 0, srcW - 1);
    sy = clamp(sy, 0, srcH - 1);
    uvec4 c = uvec4(round(texelFetch(srcTex, ivec2(sx, sy), 0) * 255.0));
    return c.r | (c.g << 8u) | (c.b << 16u) | (c.a << 24u);
}

vec4 unpackPx(uint p)
{
    return vec4(float(p & 255u), float((p >> 8u) & 255u), float((p >> 16u) & 255u),
                float((p >> 24u) & 255u)) /
           255.0;
}

int colorDist(uint p1, uint p2)
{
    if (p1 == p2)
    {
        return 0;
    }
    if ((p1 == 0u) != (p2 == 0u))
    {
        return 100000;
    }
    int dr = int(p1 & 255u) - int(p2 & 255u);
    int dg = int((p1 >> 8u) & 255u) - int((p2 >> 8u) & 255u);
    int db = int((p1 >> 16u) & 255u) - int((p2 >> 16u) & 255u);
    int dy = (77 * dr + 150 * dg + 29 * db) >> 8;
    int du = (-43 * dr - 85 * dg + 128 * db) >> 8;
    int dv = (128 * dr - 107 * dg - 21 * db) >> 8;
    int dist = 2 * abs(dy) + 3 * abs(du) + 3 * abs(dv);
    if ((p1 >> 24u) != (p2 >> 24u))
    {
        dist += 400;
    }
    return dist;
}

uint blendPsx(uint dst, uint src, int num, int den)
{
    if (dst == src)
    {
        return dst;
    }
    if (dst == 0u || src == 0u)
    {
        return (num * 2 >= den) ? src : dst;
    }
    int inv = den - num;
    int halfDen = den / 2;
    uint shift = (den == 8) ? 3u : ((den == 4) ? 2u : ((den == 2) ? 1u : 0u));
    uint r = uint(((int(dst & 255u) * inv) + (int(src & 255u) * num) + halfDen) >> shift);
    uint g = uint(((int((dst >> 8u) & 255u) * inv) + (int((src >> 8u) & 255u) * num) + halfDen) >>
                  shift);
    uint b = uint(((int((dst >> 16u) & 255u) * inv) + (int((src >> 16u) & 255u) * num) + halfDen) >>
                  shift);
    uint a = (num * 2 >= den) ? (src & 0xFF000000u) : (dst & 0xFF000000u);
    if (a == 0u && r < 8u && g < 8u && b < 8u)
    {
        if (g >= r && g >= b)
        {
            g = 8u;
        }
        else if (b >= r)
        {
            b = 8u;
        }
        else
        {
            r = 8u;
        }
    }
    return r | (g << 8u) | (b << 16u) | a;
}

int scaleFxStrength(uint center, uint right, uint bottom, uint diag)
{
    if (center == right || center == bottom || (right == 0u) != (bottom == 0u))
    {
        return 0;
    }
    int dRb = colorDist(right, bottom);
    if (center == 0u && dRb >= 90)
    {
        return 0;
    }
    int dEr = colorDist(center, right);
    int dEb = colorDist(center, bottom);
    int dEd = colorDist(center, diag);
    int dRd = colorDist(right, diag);
    int dBd = colorDist(bottom, diag);
    int orthoSep = min(dEr, dEb) + min(dRd, dBd);
    int diagCost = 4 * dRb + dEr + dEb;
    int antiCost = 4 * dEd + dRd + dBd;
    if (orthoSep < 90 || diagCost >= antiCost)
    {
        return 0;
    }
    return antiCost - diagCost;
}

int rotIdx(int rot, int r, int c, int sz)
{
    int last = sz - 1;
    int rr = r;
    int cc = c;
    if (rot == 1)
    {
        rr = c;
        cc = last - r;
    }
    else if (rot == 2)
    {
        rr = last - r;
        cc = last - c;
    }
    else if (rot == 3)
    {
        rr = last - c;
        cc = r;
    }
    return rr * sz + cc;
}

void main()
{
    int x = int(gl_GlobalInvocationID.x);
    int y = int(gl_GlobalInvocationID.y);
    if (x >= srcW || y >= srcH)
    {
        return;
    }

    uint e = sampleSrc(x, y);
    uint b = sampleSrc(x, y - 1);
    uint d = sampleSrc(x - 1, y);
    uint f = sampleSrc(x + 1, y);
    uint h = sampleSrc(x, y + 1);

    if (e == b && e == d && e == f && e == h)
    {
        vec4 pe = unpackPx(e);
        ivec2 base = ivec2(x * scale, y * scale);
        for (int ry = 0; ry < scale; ++ry)
        {
            for (int rx = 0; rx < scale; ++rx)
            {
                imageStore(dstTex, base + ivec2(rx, ry), pe);
            }
        }
        return;
    }

    uint a = sampleSrc(x - 1, y - 1);
    uint c = sampleSrc(x + 1, y - 1);
    uint g = sampleSrc(x - 1, y + 1);
    uint i = sampleSrc(x + 1, y + 1);

    uint cRight[4] = uint[4](f, h, d, b);
    uint cBottom[4] = uint[4](h, d, b, f);
    uint cDiag[4] = uint[4](i, g, a, c);
    uint cTopRight[4] = uint[4](c, i, g, a);
    uint cBotLeft[4] = uint[4](g, a, c, i);

    if (scale == 2)
    {
        uint blk[4] = uint[4](e, e, e, e);
        for (int rot = 0; rot < 4; ++rot)
        {
            uint rPx = cRight[rot];
            uint bPx = cBottom[rot];
            if (scaleFxStrength(e, rPx, bPx, cDiag[rot]) <= 0)
            {
                continue;
            }
            uint edge = blendPsx(rPx, bPx, 1, 2);
            bool shallow = colorDist(rPx, cBotLeft[rot]) * 2 < colorDist(bPx, cTopRight[rot]) &&
                           colorDist(e, cBotLeft[rot]) >= 90;
            bool steep = colorDist(bPx, cTopRight[rot]) * 2 < colorDist(rPx, cBotLeft[rot]) &&
                         colorDist(e, cTopRight[rot]) >= 90;
            int idx11 = rotIdx(rot, 1, 1, 2);
            blk[idx11] = blendPsx(blk[idx11], edge, 5, 8);
            if (shallow && !steep)
            {
                int idx10 = rotIdx(rot, 1, 0, 2);
                blk[idx10] = blendPsx(blk[idx10], edge, 1, 4);
            }
            else if (steep && !shallow)
            {
                int idx01 = rotIdx(rot, 0, 1, 2);
                blk[idx01] = blendPsx(blk[idx01], edge, 1, 4);
            }
        }
        ivec2 base = ivec2(x * 2, y * 2);
        for (int ry = 0; ry < 2; ++ry)
        {
            for (int rx = 0; rx < 2; ++rx)
            {
                imageStore(dstTex, base + ivec2(rx, ry), unpackPx(blk[ry * 2 + rx]));
            }
        }
        return;
    }

    uint blk[16];
    for (int k = 0; k < 16; ++k)
    {
        blk[k] = e;
    }
    for (int rot = 0; rot < 4; ++rot)
    {
        uint rPx = cRight[rot];
        uint bPx = cBottom[rot];
        if (scaleFxStrength(e, rPx, bPx, cDiag[rot]) <= 0)
        {
            continue;
        }
        uint edge = blendPsx(rPx, bPx, 1, 2);
        bool shallow = colorDist(rPx, cBotLeft[rot]) * 2 < colorDist(bPx, cTopRight[rot]) &&
                       colorDist(e, cBotLeft[rot]) >= 90;
        bool steep = colorDist(bPx, cTopRight[rot]) * 2 < colorDist(rPx, cBotLeft[rot]) &&
                     colorDist(e, cTopRight[rot]) >= 90;
        int i33 = rotIdx(rot, 3, 3, 4);
        int i32 = rotIdx(rot, 3, 2, 4);
        int i23 = rotIdx(rot, 2, 3, 4);
        int i22 = rotIdx(rot, 2, 2, 4);
        blk[i33] = blendPsx(blk[i33], edge, 1, 1);
        blk[i32] = blendPsx(blk[i32], edge, 3, 4);
        blk[i23] = blendPsx(blk[i23], edge, 3, 4);
        blk[i22] = blendPsx(blk[i22], edge, 1, 4);
        if (shallow && !steep)
        {
            int i31 = rotIdx(rot, 3, 1, 4);
            int i30 = rotIdx(rot, 3, 0, 4);
            blk[i31] = blendPsx(blk[i31], edge, 5, 8);
            blk[i30] = blendPsx(blk[i30], edge, 1, 4);
        }
        else if (steep && !shallow)
        {
            int i13 = rotIdx(rot, 1, 3, 4);
            int i03 = rotIdx(rot, 0, 3, 4);
            blk[i13] = blendPsx(blk[i13], edge, 5, 8);
            blk[i03] = blendPsx(blk[i03], edge, 1, 4);
        }
    }
    ivec2 base = ivec2(x * 4, y * 4);
    for (int ry = 0; ry < 4; ++ry)
    {
        for (int rx = 0; rx < 4; ++rx)
        {
            imageStore(dstTex, base + ivec2(rx, ry), unpackPx(blk[ry * 4 + rx]));
        }
    }
}
