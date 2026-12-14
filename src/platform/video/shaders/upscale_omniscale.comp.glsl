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

bool omniDiff(uint c1, uint c2)
{
    if (c1 == c2)
    {
        return false;
    }
    if ((c1 == 0u) != (c2 == 0u) || (c1 >> 24u) != (c2 >> 24u))
    {
        return true;
    }
    int dr = int(c1 & 255u) - int(c2 & 255u);
    int dg = int((c1 >> 8u) & 255u) - int((c2 >> 8u) & 255u);
    int db = int((c1 >> 16u) & 255u) - int((c2 >> 16u) & 255u);
    int dy = (77 * dr + 150 * dg + 29 * db) >> 8;
    int du = (-43 * dr - 85 * dg + 128 * db) >> 8;
    int dv = (128 * dr - 107 * dg - 21 * db) >> 8;
    return abs(dy) > 48 || abs(du) > 7 || abs(dv) > 6;
}

uint blendPsx8(uint dst, uint src, int num)
{
    if (dst == src || num <= 0)
    {
        return dst;
    }
    if (num >= 8)
    {
        return src;
    }
    if (dst == 0u || src == 0u)
    {
        return (num >= 4) ? src : dst;
    }
    int inv = 8 - num;
    uint r = uint(((int(dst & 255u) * inv) + (int(src & 255u) * num) + 4) >> 3);
    uint g = uint(((int((dst >> 8u) & 255u) * inv) + (int((src >> 8u) & 255u) * num) + 4) >> 3);
    uint b = uint(((int((dst >> 16u) & 255u) * inv) + (int((src >> 16u) & 255u) * num) + 4) >> 3);
    uint a = (num >= 4) ? (src & 0xFF000000u) : (dst & 0xFF000000u);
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

uint evalOmniLine(uint w4, uint edge, float lineVal, float halfScale)
{
    if (w4 == 0u || edge == 0u)
    {
        return (lineVal < 1.0) ? edge : w4;
    }
    float dist = (lineVal - 1.0) * halfScale;
    if (dist <= -0.5)
    {
        return edge;
    }
    if (dist >= 0.5)
    {
        return w4;
    }
    int w = int(round((dist + 0.5) * 8.0));
    return blendPsx8(edge, w4, clamp(w, 0, 8));
}

void main()
{
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int dstW = srcW * scale;
    int dstH = srcH * scale;
    if (ox >= dstW || oy >= dstH)
    {
        return;
    }

    int sx = ox / scale;
    int sy = oy / scale;
    int subX = ox - sx * scale;
    int subY = oy - sy * scale;
    float px = (float(subX) + 0.5) / float(scale);
    float py = (float(subY) + 0.5) / float(scale);
    int dx = 1;
    int dy = 1;
    if (px > 0.5)
    {
        px = 1.0 - px;
        dx = -1;
    }
    if (py > 0.5)
    {
        py = 1.0 - py;
        dy = -1;
    }
    px *= 2.0;
    py *= 2.0;

    uint w4 = sampleSrc(sx, sy);
    uint w1 = sampleSrc(sx, sy - dy);
    uint w3 = sampleSrc(sx - dx, sy);
    uint w0 = sampleSrc(sx - dx, sy - dy);

    uint outPx = w4;
    if (!omniDiff(w1, w3) && omniDiff(w4, w1))
    {
        uint w2 = sampleSrc(sx + dx, sy - dy);
        uint w5 = sampleSrc(sx + dx, sy);
        uint w6 = sampleSrc(sx - dx, sy + dy);
        uint w7 = sampleSrc(sx, sy + dy);

        bool m0 = !omniDiff(w0, w4);
        bool m5 = !omniDiff(w5, w4);
        bool m7 = !omniDiff(w7, w4);
        bool keepCenterDiag = m0 && (!omniDiff(w5, w1) && !omniDiff(w7, w3));
        bool flatBox = m0 && m5 && m7;
        if (!keepCenterDiag && !flatBox)
        {
            uint edge = blendPsx8(w1, w3, 4);
            float halfScale = float(scale) * 0.5;
            bool shallow = !omniDiff(w1, w2) && omniDiff(w4, w2) &&
                           (omniDiff(w3, w6) || m7);
            bool steep = !omniDiff(w3, w6) && omniDiff(w4, w6) &&
                         (omniDiff(w1, w2) || m5);
            if (shallow && !steep)
            {
                outPx = evalOmniLine(w4, edge, px + 2.0 * py, halfScale);
            }
            else if (steep && !shallow)
            {
                outPx = evalOmniLine(w4, edge, 2.0 * px + py, halfScale);
            }
            else
            {
                outPx = evalOmniLine(w4, edge, px + py, halfScale);
            }
        }
    }

    imageStore(dstTex, ivec2(ox, oy), unpackPx(outPx));
}
