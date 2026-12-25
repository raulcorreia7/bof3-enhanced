#version 450

layout(location = 0) in ivec2 pos;
layout(location = 1) in ivec2 uv;
layout(location = 2) in uvec2 tc;
layout(location = 3) in vec4 color;
layout(location = 4) in uvec4 twin;
layout(location = 5) in ivec4 bounds;

layout(location = 6) in vec3 projected;

layout(set = 1, binding = 0) uniform VertexUbo
{
    vec2 drawOffset;
    vec2 halfPixel;
    vec2 targetSize;
    vec2 polyShift;
};

layout(location = 0) out vec4 vertexColor;
layout(location = 1) out vec2 rawUV;
layout(location = 2) flat out uint tpage;
layout(location = 3) flat out uint clut;
layout(location = 4) flat out uint textureMode;
layout(location = 5) flat out uint subPixelMask;
layout(location = 6) flat out uint texelShift;
layout(location = 7) flat out uint indexShift;
layout(location = 8) flat out uint indexMask;
layout(location = 9) flat out uint dither;
layout(location = 10) flat out ivec2 pageBase;
layout(location = 11) flat out uvec4 texWindow;
layout(location = 12) flat out ivec4 uvBounds;
layout(location = 13) out float vViewDepth;

const uint kFlagPoly = 0x2000u;
const uint kFlagWallSeam = 0x0200u;
const uint kFlagSpriteQuad = 0x0400u;
const uint kFlagFlipU = 0x0800u;
const uint kFlagDither1 = 0x4000u;
const uint kFlagDither2 = 0x1000u;
const uint kFlagUntextured = 0x8000u;
const uint kTpageMask = 0x2DFFu;
const uint kTpagePerspective = 0x10000u;
const uint kTpageScaledSpriteQuad = 0x20000u;
const uint kTpageClippedSpriteQuad = 0x40000u;
const uint kTexDepthMask = 0x180u;
const uint kTexDepth15 = 0x100u;
const uint kTexDepth8 = 0x80u;

void main()
{
    uint texWord = tc.y;
    bool isPoly = (texWord & kFlagPoly) != 0u;
    bool isSpriteQuad = (texWord & kFlagSpriteQuad) != 0u;
    bool isClippedSprite = isSpriteQuad && ((texWord & kFlagWallSeam) != 0u);
    bool isScaledTarget = halfPixel.y < 0.5;
    bool isScaledSpriteQuad = isScaledTarget && isSpriteQuad;
    vec2 shift = (isPoly && !isScaledSpriteQuad) ? polyShift : vec2(0.0);
    bool hasSubpixel = isScaledTarget && projected.z != 0.0;
    bool usePerspective = isScaledTarget && projected.z > 0.0;
    vec2 p = hasSubpixel ? projected.xy : vec2(pos);
    vec2 ndc = ((p + drawOffset + shift) / targetSize) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0) * (usePerspective ? projected.z : 1.0);
    vViewDepth = usePerspective ? projected.z : 0.0;

    vertexColor = color;
    ivec2 sampledUV = uv;
    if ((texWord & kFlagWallSeam) != 0u && !isSpriteQuad)
    {
        // The high byte holds the wall seam UV for scaled targets.
        sampledUV = (isScaledTarget ? (uv >> 8) : uv) & 255;
    }
    rawUV = (isPoly || isScaledTarget) ? vec2(sampledUV) : (vec2(sampledUV) - halfPixel);
    clut = tc.x;
    uint spriteFlags = isScaledSpriteQuad
        ? (isClippedSprite ? kTpageClippedSpriteQuad : kTpageScaledSpriteQuad)
        : 0u;
    tpage = (texWord & kTpageMask) | (usePerspective ? kTpagePerspective : 0u) | spriteFlags;
    dither = ((texWord & kFlagDither1) != 0u ? 1u : 0u) | ((texWord & kFlagDither2) != 0u ? 2u : 0u);
    subPixelMask = 0u;
    texelShift = 0u;
    indexShift = 0u;
    indexMask = 0u;

    if ((texWord & kFlagUntextured) != 0u)
    {
        textureMode = 0u;
    }
    else if ((tpage & kTexDepthMask) >= kTexDepth15)
    {
        textureMode = 1u;
    }
    else
    {
        textureMode = 2u;
        if ((tpage & kTexDepth8) != 0u)
        {
            subPixelMask = 1u;
            texelShift = 1u;
            indexShift = 8u;
            indexMask = 0xFFu;
        }
        else
        {
            subPixelMask = 3u;
            texelShift = 2u;
            indexShift = 4u;
            indexMask = 0xFu;
        }
    }

    pageBase = ivec2(int(tpage & 0xFu) * 64, int((tpage >> 4u) & 1u) * 256);
    texWindow = twin;
    uvBounds = bounds;
    if (isScaledSpriteQuad && !isClippedSprite)
    {
        bool flippedU = (texWord & kFlagFlipU) != 0u;
        uvBounds.x += flippedU ? 1 : 0;
        uvBounds.z -= flippedU ? 0 : 1;
        uvBounds.w -= 1;
    }
}
