import scene_surface;

// Two-pass separable compute search offloading soleContact()'s 80-gather / 40-VGPR loop.
// Pass 0 (horizontal, [-10, +10]): scans mask + texDepth -> RGBA16F (supportX, supportY, actorDepth, packedHeightAndBelowAnchor).
// Pass 1 (vertical,   [-6,  +6]): scans Pass 0 output    -> RGBA16F best 2D sole contact candidate.

[[vk::binding(0, 0)]] Sampler2D texPrimary;
[[vk::binding(1, 0)]] Sampler2D texDepth;
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dstContact;

[[vk::binding(0, 2)]]
cbuffer SoleContactUbo
{
    float4 maskRect; // xy = mask origin, zw = logical viewport size
    float4 params;   // x = passAxis (0 = H, 1 = V), y = extentX (10.0), z = extentY (4.0 or 6.0), w = unused
};

static const float kAboveBoot = (float(kLegacyFootCode) + 4.5) / 255.0;

float packHeightAndBelow(float h, float belowAnchor)
{
    return (clamp(floor(h), 0.0, 4.0) + 1.0) + floor(clamp(belowAnchor, 0.0, 100.0)) * 8.0;
}

float unpackHeight(float packed)
{
    return fmod(packed, 8.0) - 1.0;
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    int2 dims = int2(maskRect.zw);
    int2 px = int2(tid.xy);
    if (px.x >= dims.x || px.y >= dims.y)
        return;

    float2 p = float2(px) + 0.5;
    float2 extent = float2(max(params.y, 1.0), max(params.z, 1.0));
    float4 bestOut = float4(0.0, 0.0, 0.0, 0.0);
    float bestWeight = 0.0;

    if (params.x < 0.5)
    {
        // Pass 0: Horizontal [-10, +10] scan over mask + depth.
        int2 maskSize = int2(0, 0);
        uint mw = 0u, mh = 0u;
        texPrimary.GetDimensions(mw, mh);
        maskSize = int2(int(mw), int(mh));
        int2 depthSize = int2(0, 0);
        uint dw = 0u, dh = 0u;
        texDepth.GetDimensions(dw, dh);
        depthSize = int2(int(dw), int(dh));
        int2 origin = int2(floor(maskRect.xy + 0.5));
        for (int dx = -10; dx <= 10; ++dx)
        {
            int sx = px.x + dx;
            if (sx < 0 || sx >= dims.x)
                continue;
            int2 mc = clamp(origin + int2(sx, px.y), int2(0, 0), maskSize - int2(1, 1));
            float tag = texPrimary.Load(int3(mc, 0)).a;
            if (tag < 0.1 || tag >= kAboveBoot)
                continue;
            float h = floor(decodeLegacyPositiveActorHeight(tag));
            if (h > 4.0)
                continue;
            float2 q = float2(float(sx) + 0.5, p.y);
            float2 foot = float2(floor(q.x) + 0.5, floor(q.y) + h + 1.5);
            float nx = (p.x - foot.x) / extent.x;
            float a = saturate(1.0 - nx * nx);
            float w = a * a * a * (1.0 - smoothstep(1.0, 5.0, h));
            if (w > bestWeight)
            {
                int2 dc = clamp(origin + int2(sx, px.y), int2(0, 0), depthSize - int2(1, 1));
                float actorZ = max(0.0, -texDepth.Load(int3(dc, 0)).r);
                float below = decodeLegacyStanceOffset(tag);
                bestWeight = w;
                bestOut = float4(foot.x, foot.y, actorZ, packHeightAndBelow(h, below));
            }
        }
    }
    else
    {
        // Pass 1: Vertical [-6, +6] scan over Pass 0 horizontal output.
        for (int dy = -6; dy <= 6; ++dy)
        {
            int sy = px.y + dy;
            if (sy < 0 || sy >= dims.y)
                continue;
            float4 cand = texPrimary.Load(int3(px.x, sy, 0));
            if (cand.w <= 0.5)
                continue;
            float h = unpackHeight(cand.w);
            float2 d = (p - cand.xy) / extent;
            float a = saturate(1.0 - dot(d, d));
            float w = a * a * a * (1.0 - smoothstep(1.0, 5.0, h));
            if (w > bestWeight)
            {
                bestWeight = w;
                bestOut = cand;
            }
        }
    }

    dstContact[tid.xy] = bestOut;
}
