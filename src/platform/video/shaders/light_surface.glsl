vec4 surface(vec2 p)
{
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, maskRect.zw)))
        return vec4(0.0);
    return texelFetch(mask, ivec2(maskRect.xy + p), 0);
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
