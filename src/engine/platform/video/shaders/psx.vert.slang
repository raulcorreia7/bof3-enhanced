import psx_texel;

struct PsxVertIn
{
    [[vk::location(0)]] int2 pos : POSITION0;
    [[vk::location(1)]] int4 uv : TEXCOORD0;
    [[vk::location(2)]] uint2 tc : TEXCOORD1;
    [[vk::location(3)]] float4 color : COLOR0;
    [[vk::location(4)]] uint4 twin : TEXCOORD2;
    [[vk::location(5)]] int4 bounds : TEXCOORD3;
    [[vk::location(6)]] float4 projected : TEXCOORD4;
    [[vk::location(7)]] uint4 hidden : TEXCOORD5;
    [[vk::location(8)]] uint4 shadow : TEXCOORD6;
};

struct VertexUboData
{
    float2 drawOffset;
    float2 halfPixel;
    float2 targetSize;
    float2 polyShift;
    uint canonical;
    uint projectionFlags;
    float motionLag;
    float maskPixelsPerUnit;
};

[[vk::binding(0, 1)]] ConstantBuffer<VertexUboData> vertexUbo;

struct PsxVertStageOut
{
    float4 position : SV_Position;
    PsxVertOut v;
};

static const uint kSpriteCells = 1u;
static const uint kPerspective = 2u;
static const uint kPoseTextures = 4u;
static const uint kFlagPoly = 0x2000u;
static const uint kFlagWallSeam = 0x0200u;
static const uint kFlagSpriteQuad = 0x0400u;
static const uint kFlagFlipU = 0x0800u;
static const uint kFlagExtraCell = kFlagFlipU;
static const uint kFlagDither1 = 0x4000u;
static const uint kFlagDither2 = 0x1000u;
static const uint kFlagUntextured = 0x8000u;
static const uint kTpageMask = 0x2DFFu;
static const uint kTpagePerspective = 0x10000u;
static const uint kTpageScaledSpriteQuad = 0x20000u;
static const uint kTpageClippedSpriteQuad = 0x40000u;
static const uint kTexDepthMask = 0x180u;
static const uint kTexDepth15 = 0x100u;
static const uint kTexDepth8 = 0x80u;

[shader("vertex")]
PsxVertStageOut main(PsxVertIn input)
{
    PsxVertStageOut o;
    uint texWord = input.tc.y;
    bool isPoly = (texWord & kFlagPoly) != 0u;
    bool isSpriteQuad = (texWord & kFlagSpriteQuad) != 0u;
    bool isClippedSprite = isSpriteQuad && ((texWord & kFlagWallSeam) != 0u);
    bool isScaledTarget = vertexUbo.halfPixel.y < 0.5;
    // A projected cell ends at an exclusive atlas edge even on a 1x target.
    bool spriteCells = (vertexUbo.projectionFlags & kSpriteCells) != 0u;
    bool isScaledSpriteQuad = isSpriteQuad && (isScaledTarget || spriteCells);
    float2 shift = (isPoly && !isScaledSpriteQuad) ? vertexUbo.polyShift : float2(0.0, 0.0);
    bool hasSubpixel = isScaledTarget && input.projected.z != 0.0;
    // Lighting needs depth even when the player chooses affine texture mapping.
    bool usePerspective = isScaledTarget && input.projected.z > 0.0 &&
                          (vertexUbo.projectionFlags & kPerspective) != 0u;
    float2 p = hasSubpixel ? input.projected.xy : float2(input.pos);
    // The logical lighting mask and 1x scene share the precise pose of the scaled scene.
    // The integer source packet remains authoritative for the emulated framebuffer.
    // A pose can mix SPRT rectangles, FT4 cells and authored extensions.
    bool spriteCell = spriteCells && (texWord & kFlagUntextured) == 0u &&
                      (isSpriteQuad || !isPoly);
    bool projectedCell = spriteCell && input.projected.z < 0.0;
    if (!isScaledTarget && vertexUbo.canonical == 0u && (input.projected.z > 0.0 || projectedCell))
        p = floor(input.projected.xy + 0.5);
    float2 ndc = ((p + vertexUbo.drawOffset + shift) / vertexUbo.targetSize) * 2.0 - 1.0;
    o.position = float4(ndc.x, -ndc.y, 0.0, 1.0) * (usePerspective ? input.projected.z : 1.0);
    // A fully hidden cell still belongs to the guest framebuffer and its readbacks.
    bool hiddenCell = input.hidden.x == 1u && input.hidden.y == 255u;
    if ((!isPoly && (texWord & kFlagExtraCell) != 0u && vertexUbo.canonical != 0u) ||
        (hiddenCell && vertexUbo.canonical == 0u))
        o.position = float4(0.0, 0.0, -1.0, 1.0);
    // Reciprocal Z is affine on screen, even for the logical mask with affine PS1 UVs.
    // Flat actors use negative depths below the subpixel sentinel (-1).
    bool measured = input.projected.z > 0.0 || input.projected.z < -1.0;
    o.v.vInvViewDepth = measured ? 1.0 / input.projected.z : 0.0;

    o.v.vertexColor = input.color;
    // The logical mask owns one foot row per pose. Interpolating a height
    // gradient across a tall limb can round adjacent triangles to different rows.
    float maskY = (p.y + vertexUbo.drawOffset.y) * vertexUbo.maskPixelsPerUnit;
    o.v.actorFootY = input.projected.w + floor(maskY + 0.5);
    bool pose = (vertexUbo.projectionFlags & kPoseTextures) != 0u && input.uv.z >= 0;
    int2 sampledUV = pose ? input.uv.zw : input.uv.xy;
    float vShift = 0.0;
    o.v.uvBounds = input.bounds;
    if ((texWord & kFlagWallSeam) != 0u && !isSpriteQuad)
    {
        int2 extra = (input.uv.xy >> 8) & 255;
        sampledUV = input.uv.xy & 255;
        if ((texWord & kFlagFlipU) != 0u)
        {
            // The copied terrain face shares the camera's interpolation time.
            // Adding back the unelapsed drift also covers a whole-cell wrap.
            texWord &= ~kFlagFlipU;
            if (vertexUbo.canonical == 0u)
            {
                vShift = (vertexUbo.motionLag * float(extra.y) - float(extra.x)) / 256.0;
                o.v.uvBounds.y = max(0, input.bounds.y + int(floor(vShift)));
                o.v.uvBounds.w = min(255, input.bounds.w + int(ceil(vShift)));
            }
        }
        else if (isScaledTarget)
            sampledUV = extra;
    }
    o.v.rawUV = (isPoly || isScaledTarget || pose) ? float2(sampledUV) : (float2(sampledUV) - vertexUbo.halfPixel);
    o.v.rawUV.y += vShift;
    o.v.clut = input.tc.x;
    // The emulated framebuffer always keeps the original art.
    o.v.hidden = vertexUbo.canonical != 0u ? uint4(0u, 0u, 0u, 0u) : input.hidden;
    if (vertexUbo.maskPixelsPerUnit > 0.0 && !hiddenCell && any(input.shadow != 0u))
        o.v.hidden = input.shadow;
    uint spriteFlags = isScaledSpriteQuad
        ? (isClippedSprite ? kTpageClippedSpriteQuad : kTpageScaledSpriteQuad)
        : 0u;
    if (spriteCell) spriteFlags |= kTpageSpriteCell;
    o.v.tpage = (texWord & kTpageMask) | (usePerspective ? kTpagePerspective : 0u) | spriteFlags;
    o.v.dither = ((texWord & kFlagDither1) != 0u ? 1u : 0u) | ((texWord & kFlagDither2) != 0u ? 2u : 0u);
    o.v.subPixelMask = 0u;
    o.v.texelShift = 0u;
    o.v.indexShift = 0u;
    o.v.indexMask = 0u;

    if ((texWord & kFlagUntextured) != 0u)
    {
        o.v.textureMode = 0u;
    }
    else if ((o.v.tpage & kTexDepthMask) >= kTexDepth15)
    {
        o.v.textureMode = 1u;
    }
    else
    {
        o.v.textureMode = 2u;
        if ((o.v.tpage & kTexDepth8) != 0u)
        {
            o.v.subPixelMask = 1u;
            o.v.texelShift = 1u;
            o.v.indexShift = 8u;
            o.v.indexMask = 0xFFu;
        }
        else
        {
            o.v.subPixelMask = 3u;
            o.v.texelShift = 2u;
            o.v.indexShift = 4u;
            o.v.indexMask = 0xFu;
        }
    }

    o.v.pageBase = int2(int(o.v.tpage & 0xFu) * 64, int((o.v.tpage >> 4u) & 1u) * 256);
    o.v.texWindow = input.twin;
    if (isScaledSpriteQuad && !isClippedSprite)
    {
        bool flippedU = (texWord & kFlagFlipU) != 0u;
        o.v.uvBounds.x += flippedU ? 1 : 0;
        o.v.uvBounds.z -= flippedU ? 0 : 1;
        o.v.uvBounds.w -= 1;
    }
    return o;
}
