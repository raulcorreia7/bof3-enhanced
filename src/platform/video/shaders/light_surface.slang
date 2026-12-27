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
