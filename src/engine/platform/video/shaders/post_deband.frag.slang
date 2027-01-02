import post_common;
import color_space;
import scene_surface;
import material_crystal_lava;

// Interleaved Gradient Noise (Jorge Jimenez, 2014) mapped to a triangular PDF [-1, 1].
float ignHash(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float ignDitherTriangular(float2 fragCoord)
{
    float u0 = ignHash(fragCoord);
    float u1 = ignHash(fragCoord + float2(17.0, 59.0));
    return (u0 + u1) - 1.0;
}

// The distance from either end of the alpha range identifies the visible owner.
// Unknowns (including effects) must not donate any color.
bool paintOwner(float alpha, float expected)
{
    return abs(min(alpha, 1.0 - alpha) - expected) <= kAlphaTolerance;
}

// Opposing crossings mark isolated dots, fine stems and narrow gaps. The
// order is left, right, up, down for both the near and the wider footprint.
int2 contourDirection(float4 alpha, float other)
{
    bool4 edge = abs(min(alpha, 1.0 - alpha) - other) <= kAlphaTolerance;
    if ((edge.x && edge.y) || (edge.z && edge.w))
        return int2(0, 0);
    return int2(int(edge.y) - int(edge.x), int(edge.w) - int(edge.z));
}

// Only the first sample on either side of a stair can change. Keeping the
// underlying owner also keeps bloom, glow and subsequent AA off the ink.
float3 contourPaint(PostBounds b, float2 pixel, float3 rgb, bool linearIn)
{
    // At non-integral scales a triangle's interpolated UV can round a tie to
    // either side. Use the same pixel-center convention across both triangles.
    float2 pos = srcRect.xy + (pixel * srcRect.zw) / texSize.zw;
    int2 p = int2(pos);
    int radius = params.x >= 3.0 ? 2 : 1;
    if (any(p - radius < int2(b.minTexel)) || any(p + radius > int2(b.maxTexel)))
        return rgb;

    // Two neighboring 2x2 footprints cover the center and the four
    // cardinal neighbors. Flat areas need no additional texture reads.
    float4 nw = gatherChannel(texSrc, float2(p) * b.invTexSize, 3);
    float4 se = gatherChannel(texSrc, float2(p + 1) * b.invTexSize, 3);
    float center = nw.y;
    bool actor = paintOwner(center, kActorSample);
    if (!actor && !paintOwner(center, kScenerySample))
        return rgb;

    float own = actor ? kActorSample : kScenerySample;
    float other = actor ? kScenerySample : kActorSample;
    int2 n = contourDirection(float4(nw.x, se.z, nw.z, se.x), other);
    if (all(n == 0))
        return rgb;
    // Debanding can already interpolate across the nearest silhouette edge.
    // Fade the extra coverage from full at the texel center to zero at the
    // halfway point, where both sides already contribute equally.
    float2 towardEdge = (pos - float2(p) - 0.5) * float2(n);
    float remaining = 1.0 - saturate(2.0 * max(towardEdge.x, towardEdge.y));

    if (radius > 1)
    {
        int2 dx = int2(radius, 0);
        int2 dy = dx.yx;
        float4 alpha = float4(texSrc.Load(int3(p - dx, 0)).a, texSrc.Load(int3(p + dx, 0)).a,
                              texSrc.Load(int3(p - dy, 0)).a, texSrc.Load(int3(p + dy, 0)).a);
        n = contourDirection(alpha, other);
        if (all(n == 0))
            return rgb;
    }

    int2 off = n * radius;
    float3 donor;
    float area;
    if (n.x != 0 && n.y != 0)
    {
        if (!paintOwner(texSrc.Load(int3(p + off, 0)).a, other))
            return rgb;

        float4 x = texSrc.Load(int3(p + int2(n.x, 0), 0));
        float4 y = texSrc.Load(int3(p + int2(0, n.y), 0));
        bool hx = paintOwner(x.a, other);
        bool hy = paintOwner(y.a, other);
        if (!hx && !hy)
            return rgb;

        // At higher scales a corner spans more of the outer sample.
        float reach = saturate((params.x - 2.0) * 0.5);
        if (hx && hy)
        {
            donor = (x.rgb + y.rgb) * 0.5;
            // A native one-texel diagonal has two supporting tangent taps.
            // Keep it narrower than a magnified step to avoid inverting the edge.
            int2 t = int2(n.x, -n.y);
            int steps = int(paintOwner(texSrc.Load(int3(p + t, 0)).a, other))
                      + int(paintOwner(texSrc.Load(int3(p - t, 0)).a, other));
            area = lerp(0.16, lerp(0.45, 0.64, reach), steps * 0.5);
        }
        else
        {
            donor = hx ? x.rgb : y.rgb;
            area = lerp(0.08, 0.27, reach);
        }
    }
    else
    {
        // A single actor neighbor is a straight outside edge. Borrowing its
        // color would leave a bright fringe beside the end of a coat or boot.
        if (!actor)
            return rgb;
        int2 t = off.yx;
        bool positive = paintOwner(texSrc.Load(int3(p + off + t, 0)).a, own);
        bool negative = paintOwner(texSrc.Load(int3(p + off - t, 0)).a, own);
        if (positive == negative)
            return rgb;
        float4 tap = texSrc.Load(int3(p + n, 0));
        if (!paintOwner(tap.a, other))
            return rgb;
        donor = tap.rgb;
        area = 0.12;
    }

    // The local outline provides the ink hue. Work in painted color so a
    // bright linear highlight cannot spread an HDR fringe onto a dark edge.
    if (linearIn)
    {
        rgb = sceneRgb(rgb);
        donor = sceneRgb(donor);
    }
    float3 mixed = lerp(rgb, min(donor, 1.0), area * remaining);
    return linearIn ? sceneLinear(mixed) : mixed;
}

[shader("fragment")]
float4 main([[vk::location(0)]] float2 vUv : TEXCOORD0, float4 fragCoord : SV_Position) : SV_Target0
{
    PostBounds b = ComputePostBounds(vUv);
    int flags = int(params.w);
    bool linearIn = (flags & 1) != 0;
    bool facets = (flags & 2) != 0;

    // Outline-only filtering stays at source resolution and never dithers.
    if (params.y <= 0.5)
    {
        float4 color = texSrc.Load(int3(int2(b.pos), 0));
        if (params.x > 1.0)
            color.rgb = contourPaint(b, fragCoord.xy, color.rgb, linearIn);
        return color;
    }

    float2 stepPx = float2(max(params.x, 1.0), max(params.x, 1.0));
    // Compare the original five-bit steps in game RGB, including on linear targets.
    float4 paint = SamplePaint(b);
    bool matchPaint = paint.a < 0.0 || (facets && !linearIn);
    float3 center = paint.rgb;
    if (linearIn)
        center = sceneRgb(center);
    if (paint.a < 0.0)
        center = paintedRgb(center);

    // A one-code change from a shadow must not toggle a whole neighbor.
    static const float kThreshold = 11.0 / 255.0;
    static const float kTransition = 2.0 / 255.0;
    // 4-tap cardinal cross smooths 5-bit banding with nearly half the texture bandwidth of 3x3.
    static const float2 offsets[4] = {
        float2(-1.0,  0.0), float2( 1.0,  0.0), float2( 0.0, -1.0), float2( 0.0,  1.0)
    };

    float3 acc = center * 2.0;
    float wSum = 2.0;

    for (int i = 0; i < 4; ++i)
    {
        float3 s = SampleClamped(b, offsets[i] * stepPx);
        if (linearIn)
            s = sceneRgb(s);
        if (paint.a < 0.0)
            s = paintedRgb(s);
        float delta = max3(abs(s - center));
        float w = matchPaint ? saturate(0.5 + (kThreshold - delta) / kTransition)
                             : float(delta <= kThreshold);
        acc += s * w;
        wSum += w;
    }

    // Keep the five-bit average and the triangular dither as separate
    // rounding steps even if the driver inlines the optional outline filter.
    precise float3 outColor = acc / wSum;
    float d = ignDitherTriangular(fragCoord.xy) / 255.0;
    outColor += float3(d, d, d);

    if (matchPaint)
        outColor = paintedRgb(outColor);
    float3 result = linearIn ? sceneLinear(outColor) : max(outColor, 0.0);
    if (params.z > 0.5 && params.x > 1.0)
        result = contourPaint(b, fragCoord.xy, result, linearIn);
    return float4(result, paint.a);
}
