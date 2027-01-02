module psx_texel;

import scene_surface;

// Still a raised additive cell for emission, with a gentler visible core.
public static const int kLightFlameAlpha = 132;
public static const int kLightGlassAlpha = 133;
public static const int kLightUnanchoredActor = 191;
public static const uint kTpageSpriteCell = 0x80000u;

public struct PsxVertOut
{
    [[vk::location(0)]] public float4 vertexColor : COLOR0;
    // At a fractional cell edge, one pixel covers samples from two different
    // atlas rectangles. A center UV can discard the covered half of a join.
    [[vk::location(1)]] public sample float2 rawUV : TEXCOORD0;
    [[vk::location(2)]] public nointerpolation uint tpage : TEXCOORD1;
    [[vk::location(3)]] public nointerpolation uint clut : TEXCOORD2;
    [[vk::location(4)]] public nointerpolation uint textureMode : TEXCOORD3;
    [[vk::location(5)]] public nointerpolation uint subPixelMask : TEXCOORD4;
    [[vk::location(6)]] public nointerpolation uint texelShift : TEXCOORD5;
    [[vk::location(7)]] public nointerpolation uint indexShift : TEXCOORD6;
    [[vk::location(8)]] public nointerpolation uint indexMask : TEXCOORD7;
    [[vk::location(9)]] public nointerpolation uint dither : TEXCOORD8;
    [[vk::location(10)]] public nointerpolation int2 pageBase : TEXCOORD9;
    [[vk::location(11)]] public nointerpolation uint4 texWindow : TEXCOORD10;
    [[vk::location(12)]] public nointerpolation int4 uvBounds : TEXCOORD11;
    [[vk::location(13)]] public noperspective float vInvViewDepth : TEXCOORD12;
    [[vk::location(14)]] public nointerpolation uint4 hidden : TEXCOORD13;
    [[vk::location(15)]] public nointerpolation float actorFootY : TEXCOORD14;
};

public struct FragUboData
{
    public uint4 fragCtrl;
    public int4 texScaleRect;
    public int4 brightmapKeys;
    public SpriteFloorData floors;
};

[[vk::binding(0, 2)]] public Sampler2D texVram;
[[vk::binding(0, 3)]] public ConstantBuffer<FragUboData> fragUbo;

// Composition masks share child coverage and the parent material's normalized coordinates.
public bool spriteArt()
{
    return (fragUbo.fragCtrl.z & (1u << 26u)) != 0u;
}

public int2 spriteSample(PsxVertOut v, int2 resolved, int2 extent)
{
    float2 uv = (float2(resolved) + 0.5) / float2(v.uvBounds.zw + 1);
    return clamp(int2(uv * float2(extent)), int2(0, 0), extent - 1);
}

public float4 spriteTexel(PsxVertOut v, int2 resolved)
{
    uint width, height;
    texVram.GetDimensions(width, height);
    return texVram.Load(int3(spriteSample(v, resolved, int2(width, height)), 0));
}

public uint rgb5551ToU16(float4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

// Bit-exact equivalent of rgb5551ToU16(c) != 0u for all RGB5551 texels.
public bool isTexelOpaque(float4 c)
{
    return c.a >= 0.5 || max(c.r, max(c.g, c.b)) >= (0.5 / 31.0);
}

public int2 wrapVram(int2 pos)
{
    return pos & int2(1023, 511);
}

public uint2 resolveTexelAt(PsxVertOut v, int2 coord)
{
    int2 snapped = clamp(coord, v.uvBounds.xy, v.uvBounds.zw);
    if (spriteArt()) return uint2(snapped);
    uint2 wrapped = uint2(snapped) & 255u;
    return (wrapped & v.texWindow.xy) | v.texWindow.zw;
}

public int2 clampTapToPage(PsxVertOut v, int2 tap, int2 refCoord)
{
    int2 clamped = clamp(tap, v.uvBounds.xy, v.uvBounds.zw);
    int2 pageOrigin = refCoord & ~255;
    return clamp(clamped, pageOrigin, pageOrigin + int2(255, 255));
}

// Two inclusive ranges of palette entries. Zero marks an unused range.
bool isHiddenSlot(PsxVertOut v, uint slot)
{
    return (v.hidden.x != 0u && slot >= v.hidden.x && slot <= v.hidden.y) ||
           (v.hidden.z != 0u && slot >= v.hidden.z && slot <= v.hidden.w);
}

public float4 fetchResolvedTexel(PsxVertOut v, int2 texel)
{
    if (v.textureMode == 1u)
    {
        return texVram.Load(int3(wrapVram(v.pageBase + texel), 0));
    }
    uint subPixel = uint(texel.x) & v.subPixelMask;
    int2 texelPos = int2(texel.x >> v.texelShift, texel.y);
    uint word16 = rgb5551ToU16(texVram.Load(int3(wrapVram(v.pageBase + texelPos), 0)));
    uint colorIdx = (word16 >> (subPixel * v.indexShift)) & v.indexMask;
    if (isHiddenSlot(v, colorIdx))
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    int2 clutBase = int2(int(v.clut & 63u) * 16, int((v.clut >> 6u) & 511u));
    return texVram.Load(int3(wrapVram(clutBase + int2(int(colorIdx), 0)), 0));
}

// Replacement alpha reserves bit 7 for PS1 STP. The low seven bits are native mask intensity.
public float maskIntensity(float alpha)
{
    return float(uint(alpha * 255.0 + 0.5) & 127u) / 127.0;
}

public float2 resolveAuxStableUV(PsxVertOut v, bool details = false)
{
    if ((v.tpage & 0x20000u) != 0u)
    {
        bool flippedU = (v.tpage & 0x0800u) != 0u;
        static const float kCellBias = 1.0 / 4096.0;
        float mirror = (details || (v.tpage & kTpageSpriteCell) != 0u) ? 1.0 + kCellBias : 1.0 - kCellBias;
        return v.rawUV + float2(flippedU ? mirror : kCellBias, kCellBias);
    }
    if ((v.tpage & 0x40000u) != 0u)
    {
        return v.rawUV + float2(0.5 + 1.0 / 4096.0, 0.5 + 1.0 / 4096.0);
    }
    float bias = (v.tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
    return v.rawUV + float2(bias, bias);
}
