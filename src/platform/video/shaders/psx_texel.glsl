layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 rawUV;
layout(location = 2) flat in uint tpage;
layout(location = 3) flat in uint clut;
layout(location = 4) flat in uint textureMode;
layout(location = 5) flat in uint subPixelMask;
layout(location = 6) flat in uint texelShift;
layout(location = 7) flat in uint indexShift;
layout(location = 8) flat in uint indexMask;
layout(location = 9) flat in uint dither;
layout(location = 10) flat in ivec2 pageBase;
layout(location = 11) flat in uvec4 texWindow;
layout(location = 12) flat in ivec4 uvBounds;
layout(location = 13) in float vViewDepth;

layout(set = 2, binding = 0) uniform sampler2D texVram;
layout(set = 3, binding = 0) uniform FragUbo
{
    uvec4 fragCtrl;
    ivec4 texScaleRect;
    ivec4 brightmapKeys;
};

layout(location = 0) out vec4 FragColor;

uint rgb5551ToU16(vec4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

// Bit-exact equivalent of rgb5551ToU16(c) != 0u for all RGB5551 texels.
bool isTexelOpaque(vec4 c)
{
    return c.a >= 0.5 || max(c.r, max(c.g, c.b)) >= (0.5 / 31.0);
}

ivec2 wrapVram(ivec2 pos)
{
    return pos & ivec2(1023, 511);
}

uvec2 resolveTexelAt(ivec2 coord)
{
    ivec2 snapped = clamp(coord, uvBounds.xy, uvBounds.zw);
    uvec2 wrapped = uvec2(snapped) & 255u;
    return (wrapped & texWindow.xy) | texWindow.zw;
}

ivec2 clampTapToPage(ivec2 tap, ivec2 refCoord)
{
    ivec2 clamped = clamp(tap, uvBounds.xy, uvBounds.zw);
    ivec2 pageOrigin = refCoord & ~255;
    return clamp(clamped, pageOrigin, pageOrigin + ivec2(255));
}

vec4 fetchResolvedTexel(ivec2 texel)
{
    if (textureMode == 1u)
    {
        return texelFetch(texVram, wrapVram(pageBase + texel), 0);
    }
    uint subPixel = uint(texel.x) & subPixelMask;
    ivec2 texelPos = ivec2(texel.x >> texelShift, texel.y);
    uint word16 = rgb5551ToU16(texelFetch(texVram, wrapVram(pageBase + texelPos), 0));
    uint colorIdx = (word16 >> (subPixel * indexShift)) & indexMask;
    ivec2 clutBase = ivec2(int(clut & 63u) * 16, int((clut >> 6u) & 511u));
    return texelFetch(texVram, wrapVram(clutBase + ivec2(int(colorIdx), 0)), 0);
}

// Replacement alpha reserves bit 7 for PS1 STP. The low seven bits are native mask intensity.
float maskIntensity(float alpha)
{
    return float(uint(alpha * 255.0 + 0.5) & 127u) / 127.0;
}

vec2 resolveAuxStableUV()
{
    if ((tpage & 0x20000u) != 0u)
    {
        bool flippedU = (tpage & 0x0800u) != 0u;
        return rawUV + vec2(flippedU ? (1.0 - 1.0 / 4096.0) : (1.0 / 4096.0), 1.0 / 4096.0);
    }
    if ((tpage & 0x40000u) != 0u)
    {
        return rawUV + vec2(0.5 + 1.0 / 4096.0);
    }
    float bias = (tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
    return rawUV + vec2(bias);
}
