import post_common;

float2 SampleEdge(PostBounds b, float2 pos)
{
    return SampleClampedPos(b, pos).rg;
}

// Official SMAA 2-texel bilinear stepping using the bound linear sampler on binary 0/1 edges.
// Sampling at (2*i - 0.25) weights (near, far) as (0.25, 0.75), separating all four pairs:
// (0,0)=0.00, (1,0)=0.25, (0,1)=0.75, (1,1)=1.00.
float SearchEdgeRun(PostBounds b, float2 dir, int channel)
{
    float dist = 0.0;
    for (int i = 1; i <= 8; ++i)
    {
        float step2 = float(2 * i);
        float2 e = SampleEdge(b, b.pos + dir * (step2 - 0.25));
        float val = (channel == 0) ? e.r : e.g;
        if (val > 0.875)
        {
            dist = step2;
            continue;
        }
        if (val > 0.125 && val < 0.5)
        {
            dist = step2 - 1.0;
        }
        break;
    }
    return dist;
}

float2 ComputeCrossingArea(float d1, float d2, float cross1, float cross2)
{
    float total = d1 + d2 + 1.0;
    bool c1 = cross1 > 0.5;
    bool c2 = cross2 > 0.5;
    if (!c1 && !c2)
        return float2(0.0, 0.0);
    if (c1 && c2)
    {
        float pos = (d1 + 0.5) / total;
        return pos < 0.5 ? float2(0.5 - pos, 0.0) : float2(0.0, pos - 0.5);
    }
    float dist = c1 ? d1 : d2;
    float area = max(0.0, 0.5 - (dist + 0.5) / (2.0 * total));
    return c1 ? float2(area, 0.0) : float2(0.0, area);
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);

    float2 e = SampleEdge(b, b.pos);
    if (e.r <= 0.5 && e.g <= 0.5)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float4 weights = float4(0.0, 0.0, 0.0, 0.0);
    if (e.g > 0.5)
    {
        float dLeft = SearchEdgeRun(b, float2(-1.0, 0.0), 1);
        float dRight = SearchEdgeRun(b, float2(1.0, 0.0), 1);
        float cLeftUp = SampleEdge(b, b.pos + float2(-dLeft, -1.0)).r;
        float cLeftDn = SampleEdge(b, b.pos + float2(-dLeft,  0.0)).r;
        float cRightUp = SampleEdge(b, b.pos + float2(dRight + 1.0, -1.0)).r;
        float cRightDn = SampleEdge(b, b.pos + float2(dRight + 1.0,  0.0)).r;
        float2 wUp = ComputeCrossingArea(dLeft, dRight, cLeftUp, cRightUp);
        float2 wDn = ComputeCrossingArea(dLeft, dRight, cLeftDn, cRightDn);
        weights.r = clamp(wUp.x + wDn.y, 0.0, 0.5);
        weights.g = clamp(wDn.x + wUp.y, 0.0, 0.5);
    }

    if (e.r > 0.5)
    {
        float dUp = SearchEdgeRun(b, float2(0.0, -1.0), 0);
        float dDn = SearchEdgeRun(b, float2(0.0,  1.0), 0);
        float cUpL = SampleEdge(b, b.pos + float2(-1.0, -dUp)).g;
        float cUpR = SampleEdge(b, b.pos + float2( 0.0, -dUp)).g;
        float cDnL = SampleEdge(b, b.pos + float2(-1.0, dDn + 1.0)).g;
        float cDnR = SampleEdge(b, b.pos + float2( 0.0, dDn + 1.0)).g;
        float2 wL = ComputeCrossingArea(dUp, dDn, cUpL, cDnL);
        float2 wR = ComputeCrossingArea(dUp, dDn, cUpR, cDnR);
        weights.b = clamp(wL.x + wR.y, 0.0, 0.5);
        weights.a = clamp(wR.x + wL.y, 0.0, 0.5);
    }

    return weights;
}
