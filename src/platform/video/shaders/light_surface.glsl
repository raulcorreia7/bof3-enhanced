vec4 surface(vec2 p)
{
    float mx = maskRect.x + p.x;
    if (p.y < 0.0 || p.y >= maskRect.w || mx < 0.0 || mx >= float(textureSize(mask, 0).x))
        return vec4(0.0);
    return texelFetch(mask, ivec2(mx, maskRect.y + p.y), 0);
}

vec4 surfaceClamped(vec2 p)
{
    vec2 c = clamp(p, vec2(0.0), maskRect.zw - vec2(1.0));
    return texelFetch(mask, ivec2(maskRect.xy + c), 0);
}

vec3 colorAt(vec2 p, vec2 maskToSrc)
{
    return texelFetch(scene, ivec2(srcRect.xy + p * maskToSrc), 0).rgb;
}
