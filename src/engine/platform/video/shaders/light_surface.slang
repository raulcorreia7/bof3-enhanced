float4 surface(float2 p)
{
    float mx = maskRect.x + p.x;
    if (p.y < 0.0 || p.y >= maskRect.w || mx < 0.0 || mx >= float(texSize2D(mask).x))
        return float4(0.0, 0.0, 0.0, 0.0);
    return mask.Load(int3(int(mx), int(maskRect.y + p.y), 0));
}

float4 surfaceClamped(float2 p)
{
    float2 c = clamp(p, float2(0.0, 0.0), maskRect.zw - float2(1.0, 1.0));
    return mask.Load(int3(int2(maskRect.xy + c), 0));
}

// A projected edge or a filtered cutout can split a logical mask cell. Resolve
// the closest matching receiver without transferring a lamp's emission to a new pixel.
float4 visibleSurface(inout float2 p, inout float alpha)
{
    float4 m = surface(p);
    // Native VRAM has only the STP bit. Its mask is already pixel-aligned,
    // so the first world post pass can supply ownership for later bloom.
    if (all(srcRect.zw == maskRect.zw))
    {
        if (actorCoverage(m.a))
            alpha = alpha >= 0.5 ? 1.0 - kActorSample : kActorSample;
        return m;
    }
    if (m.a < kFirstReceiver || matchesSceneSample(alpha, actorCoverage(m.a)))
        return m;

    float2 center = floor(p) + 0.5;
    float2 nearest = center;
    static const float kSearchDiameter = 3.0;
    float best = kSearchDiameter * kSearchDiameter;
    float4 result = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float2 q = center + float2(x, y);
            if (any(q < 0.0) || any(q >= maskRect.zw))
                continue;
            float4 candidate = surface(q);
            float d = dot(q - p, q - p);
            if (d >= best || candidate.a < kFirstReceiver ||
                !matchesSceneSample(alpha, actorCoverage(candidate.a)) ||
                int(round(candidate.a * 255.0)) == kSpellCoverage)
                continue;
            best = d;
            nearest = q;
            result.a = candidate.a;
        }
    }
    p = nearest;
    return result;
}

float3 colorAt(float2 p, float2 maskToSrc)
{
    return scene.Load(int3(int2(srcRect.xy + p * maskToSrc), 0)).rgb;
}

float evalWaterMask(float3 c)
{
    float cyanExcess = min(c.g, c.b) - c.r;
    float chroma = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    float luma = luma709(c);
    return smoothstep(0.055, 0.135, cyanExcess) * smoothstep(0.18, 0.30, c.b) *
           smoothstep(0.07, 0.16, chroma) * smoothstep(0.06, 0.14, luma);
}
