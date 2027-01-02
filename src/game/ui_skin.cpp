#include "game/ui_skin.h"

#include "game/emi.h"
#include "game/text_presentation.h"

#include "engine/core/math/bits.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/memory.h"
#include "psx/cdrom/disc.h"
#include "psx/spu/audio.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace
{
constexpr std::uint16_t kEmiTypeRam = 0U;
constexpr std::uint16_t kEmiTypeVRAM = 3U;
constexpr std::uint16_t kEmiTypeVabHeader = 6U;
constexpr std::uint16_t kEmiTypeVabBody = 7U;
constexpr std::uint16_t kEmiTypeSeTable = 8U;
constexpr std::uint32_t kSndBankCommonLoadArg = 1U;
constexpr std::string_view kFirstEmiPath = "BIN/ETC/FIRST.EMI";
constexpr std::string_view kStartEmiPath = "BIN/ETC/START.EMI";

constexpr std::uint32_t kFontTpageLoadArg = 0x1E000200U;
constexpr std::uint32_t kFrameTpageLoadArg = 0x1C080200U;
constexpr std::uint32_t kWindowTpageLoadArg = 0x1A080200U;
constexpr std::uint32_t kClutRow480LoadArg = 0x80033800U;
constexpr std::uint32_t kClutRow481LoadArg = 0x80033A00U;
constexpr std::uint32_t kClutRowBytes = 512U;
constexpr std::size_t kClutColorsPerRow = 256U;
constexpr std::size_t kClutPaletteStride = 16U;
constexpr int kFramePalette = 11;
constexpr std::size_t kVRAMTileDim = 32U;
constexpr std::size_t kRgbaBytes = 4U;
constexpr int kSkinAtlasW = 512;
constexpr int kSkinAtlasH = 256;

struct VRAMPage4bpp
{
    int width_px = 0;
    int height_px = 0;
    std::vector<std::uint8_t> bytes;
};

struct RgbaColor
{
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0U;
};

RgbaColor DecodePs1Color(std::uint16_t c) noexcept
{
    if (c == 0U)
    {
        return {};
    }
    constexpr std::uint16_t kMask5 = 0x1FU;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftUp = 3U;
    constexpr unsigned kShiftDown = 2U;
    constexpr std::uint8_t kOpaque = 255U;
    const auto expand = [](std::uint16_t v) noexcept -> std::uint8_t
    { return static_cast<std::uint8_t>((v << kShiftUp) | (v >> kShiftDown)); };
    return {
        expand(c & kMask5),
        expand((c >> kShiftG) & kMask5),
        expand((c >> kShiftB) & kMask5),
        kOpaque,
    };
}

std::uint32_t PackRgba(RgbaColor c) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    return static_cast<std::uint32_t>(c.r) | (static_cast<std::uint32_t>(c.g) << kShiftG) |
           (static_cast<std::uint32_t>(c.b) << kShiftB) |
           (static_cast<std::uint32_t>(c.a) << kShiftA);
}

bool UnpackVRAMEntry(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                     VRAMPage4bpp& out)
{
    constexpr unsigned kColsShift = 8U;
    constexpr std::uint32_t kColsMask = 0x3FU;
    const auto cols = static_cast<std::size_t>((entry.load_arg >> kColsShift) & kColsMask);
    const std::size_t sectors = core::math::CeilDiv(entry.size, psx::kSectorSize);
    if (cols == 0U || sectors == 0U || (sectors % cols) != 0U)
    {
        return false;
    }
    const std::size_t rows = sectors / cols;
    const std::size_t row_bytes = cols * kVRAMTileDim * 2U;
    out.width_px = static_cast<int>(row_bytes * 2U);
    out.height_px = static_cast<int>(rows * kVRAMTileDim);
    out.bytes.assign(row_bytes * static_cast<std::size_t>(out.height_px), 0U);
    constexpr std::size_t kTileRowBytes = kVRAMTileDim * 2U;
    for (std::size_t s = 0U; s < sectors; ++s)
    {
        const std::size_t src_off =
            static_cast<std::size_t>(entry.data_offset) + (s * psx::kSectorSize);
        if (src_off + psx::kSectorSize > archive.size())
        {
            return false;
        }
        const std::size_t tile_col = s % cols;
        const std::size_t tile_row = s / cols;
        for (std::size_t y = 0U; y < kVRAMTileDim; ++y)
        {
            const std::size_t dst_off =
                (((tile_row * kVRAMTileDim) + y) * row_bytes) + (tile_col * kTileRowBytes);
            core::memory::MemoryCopy(out.bytes.data() + dst_off,
                                     archive.data() + src_off + (y * kTileRowBytes), kTileRowBytes);
        }
    }
    return true;
}

bool ReadClutRow(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                 std::array<std::uint16_t, kClutColorsPerRow>& out)
{
    if (entry.size < kClutRowBytes ||
        static_cast<std::size_t>(entry.data_offset) + kClutRowBytes > archive.size())
    {
        return false;
    }
    const std::uint8_t* p = archive.data() + entry.data_offset;
    for (std::size_t i = 0U; i < kClutColorsPerRow; ++i)
    {
        out[i] = core::endian::ReadLe16(p + (i * 2U));
    }
    return true;
}

std::uint16_t Sample4bpp(const VRAMPage4bpp& page,
                         const std::array<std::uint16_t, kClutColorsPerRow>& clut, int palette,
                         int x, int y)
{
    constexpr unsigned kNibbleBits = 4U;
    constexpr unsigned kNibbleMask = 0x0FU;
    const auto offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(page.width_px) +
                        static_cast<std::size_t>(x);
    const auto idx = (page.bytes[offset / 2U] >> ((offset & 1U) * kNibbleBits)) & kNibbleMask;
    return clut[static_cast<std::size_t>(palette) * kClutPaletteStride + idx];
}

void Blit4bppRegion(const VRAMPage4bpp& page, int src_x, int src_y, int w, int h,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut_row, int palette_idx,
                    std::vector<std::uint8_t>& atlas, int dst_x, int dst_y)
{
    constexpr std::size_t kAlphaOff = 3U;
    for (int y = 0; y < h; ++y)
    {
        const int py = src_y + y;
        if (py < 0 || py >= page.height_px)
        {
            continue;
        }
        for (int x = 0; x < w; ++x)
        {
            const int px = src_x + x;
            if (px < 0 || px >= page.width_px)
            {
                continue;
            }
            const RgbaColor col = DecodePs1Color(Sample4bpp(page, clut_row, palette_idx, px, py));
            const std::size_t off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaBytes;
            atlas[off + 0U] = col.r;
            atlas[off + 1U] = col.g;
            atlas[off + 2U] = col.b;
            atlas[off + kAlphaOff] = col.a;
        }
    }
}

void CopyAtlasPixel(std::vector<std::uint8_t>& atlas, int sx, int sy, int dx, int dy)
{
    const std::size_t src =
        ((static_cast<std::size_t>(sy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(sx)) *
        kRgbaBytes;
    const std::size_t dst =
        ((static_cast<std::size_t>(dy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(dx)) *
        kRgbaBytes;
    core::memory::MemoryCopy(atlas.data() + dst, atlas.data() + src, kRgbaBytes);
}

void ExtrudeBorder1px(std::vector<std::uint8_t>& atlas, int x, int y, int w, int h)
{
    for (int i = 0; i < w; ++i)
    {
        CopyAtlasPixel(atlas, x + i, y, x + i, y - 1);
        CopyAtlasPixel(atlas, x + i, y + h - 1, x + i, y + h);
    }
    for (int j = -1; j <= h; ++j)
    {
        CopyAtlasPixel(atlas, x, y + j, x - 1, y + j);
        CopyAtlasPixel(atlas, x + w - 1, y + j, x + w, y + j);
    }
}

runtime::SkinUvRect MakeUvRect(int x, int y, int w, int h) noexcept
{
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    return {
        .u0 = static_cast<float>(x) * inv_w,
        .v0 = static_cast<float>(y) * inv_h,
        .u1 = static_cast<float>(x + w) * inv_w,
        .v1 = static_cast<float>(y + h) * inv_h,
        .width = w,
        .height = h,
    };
}

void BakeOrnateNineSlice(const VRAMPage4bpp& frame_page,
                         const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                         runtime::BakedUISkin& out)
{
    constexpr int kSrcX = 0;
    constexpr int kSrcY = 192;
    constexpr int kFrameW = 24;
    constexpr int kFrameH = 21;
    constexpr int kCorner = 6;
    constexpr int kDstX = 3;
    constexpr int kDstY = 3;
    Blit4bppRegion(frame_page, kSrcX, kSrcY, kFrameW, kFrameH, clut481, kFramePalette, out.rgba,
                   kDstX, kDstY);
    ExtrudeBorder1px(out.rgba, kDstX, kDstY, kFrameW, kFrameH);
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    out.frame = runtime::SkinNineSlice{
        .u0 = static_cast<float>(kDstX) * inv_w,
        .v0 = static_cast<float>(kDstY) * inv_h,
        .u1 = static_cast<float>(kDstX + kFrameW) * inv_w,
        .v1 = static_cast<float>(kDstY + kFrameH) * inv_h,
        .inner_u0 = static_cast<float>(kDstX + kCorner) * inv_w,
        .inner_v0 = static_cast<float>(kDstY + kCorner) * inv_h,
        .inner_u1 = static_cast<float>(kDstX + kFrameW - kCorner) * inv_w,
        .inner_v1 = static_cast<float>(kDstY + kFrameH - kCorner) * inv_h,
        .border_l = static_cast<float>(kCorner),
        .border_t = static_cast<float>(kCorner),
        .border_r = static_cast<float>(kCorner),
        .border_b = static_cast<float>(kCorner),
    };
}

void BakeWindowFramePieces(const VRAMPage4bpp& win_page,
                           const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                           runtime::BakedUISkin& out)
{
    constexpr int kFramePal = 11;
    constexpr int kCornerDim = 16;
    constexpr int kEdgeDim = 8;
    constexpr int kDstY = 30;

    struct PieceSpec
    {
        int sx;
        int sy;
        int w;
        int h;
        int dx;
        runtime::SkinUvRect* target;
    };

    const std::array<PieceSpec, 10> pieces = {{
        {96, 152, kCornerDim, kCornerDim, 4, &out.window_frame.tl},
        {120, 152, kCornerDim, kCornerDim, 24, &out.window_frame.tr},
        {136, 152, kCornerDim, kCornerDim, 44, &out.window_frame.bl},
        {160, 152, kCornerDim, kCornerDim, 64, &out.window_frame.br},
        {112, 152, kEdgeDim, kEdgeDim, 86, &out.window_frame.t},
        {152, 160, kEdgeDim, kEdgeDim, 98, &out.window_frame.b},
        {176, 152, kEdgeDim, kEdgeDim, 110, &out.window_frame.l},
        {176, 160, kEdgeDim, kEdgeDim, 122, &out.window_frame.r},
        {112, 160, kEdgeDim, kEdgeDim, 134, &out.window_frame.fill},
        {88, 152, kEdgeDim, kEdgeDim, 146, &out.scrollbar_thumb},
    }};
    for (const PieceSpec& p : pieces)
    {
        Blit4bppRegion(win_page, p.sx, p.sy, p.w, p.h, clut481, kFramePal, out.rgba, p.dx, kDstY);
        ExtrudeBorder1px(out.rgba, p.dx, kDstY, p.w, p.h);
        *p.target = MakeUvRect(p.dx, kDstY, p.w, p.h);
    }
}

int MapAsciiToGame8x12Code(char ch) noexcept
{
    if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))
    {
        return static_cast<unsigned char>(ch);
    }

    struct PunctMap
    {
        char ch;
        int code;
    };

    static constexpr std::array<PunctMap, 18> kPunct = {{
        {'(', 0x3A},
        {')', 0x3B},
        {',', 0x3C},
        {'-', 0x3D},
        {'.', 0x3E},
        {'/', 0x3F},
        {'=', 0x40},
        {'<', 0x7D},
        {'>', 0x85},
        {'?', 0x5C},
        {'!', 0x5D},
        {'+', 0x8B},
        {'&', 0x8D},
        {'\'', 0x8E},
        {':', 0x8F},
        {'"', 0x90},
        {';', 0x91},
        {'%', 0x93},
    }};
    for (const PunctMap& p : kPunct)
    {
        if (p.ch == ch)
        {
            return p.code;
        }
    }
    return -1;
}

// The same logical rectangles drive the disc baker and the GPU's page bindings.
constexpr int kFontPage = 15;
constexpr int kFramePage = 30;
constexpr int kLetterWidth = 8;
constexpr int kLetterHeight = 12;

runtime::SkinRegion MessageRegion(int code) noexcept
{
    constexpr int columns = 31;
    const int cell = code - '0';
    return {kFontPage, (cell % columns) * kLetterWidth, 72 + (cell / columns) * kLetterHeight,
            kLetterWidth, kLetterHeight};
}

constexpr runtime::SkinRegion kCursorSource{kFontPage, 204, 156, 24, 12};

runtime::SkinRegion SkinSource(runtime::SkinPart part, std::size_t index) noexcept
{
    using enum runtime::SkinPart;
    constexpr std::array symbols{0x7B, 0x7C, 0x7D, 0x7E, 0x84, 0x85, 0x5E, 0x5F};
    const int slot = static_cast<int>(index);
    switch (part)
    {
    case FontPage:
        return {kFontPage, 0, 0, 256, 256};
    case Cursor:
        return kCursorSource;
    case Panel:
        return {kFontPage, 0, 240, 16, 16};
    case Icon8:
        if (index < runtime::kSkinIcon8Count)
        {
            return {kFontPage, 56 + slot * 8, 248, 8, 8};
        }
        break;
    case Icon16:
        if (index < 12U)
        {
            return {kFontPage, 56 + slot * 16, 232, 16, 16};
        }
        if (index < 20U)
        {
            return {kFramePage, 120 + (slot - 12) * 16, 208, 16, 16};
        }
        if (index == 20U)
        {
            return {kFramePage, 168, 240, 16, 16};
        }
        break;
    case Button:
        if (index < runtime::kSkinPsButtonCount)
        {
            return MessageRegion(0x80 + slot);
        }
        break;
    case Symbol:
        if (index < symbols.size())
        {
            return MessageRegion(symbols[index]);
        }
        break;
    case Letter:
        if (index < runtime::kSkinAsciiCount)
        {
            const int code =
                MapAsciiToGame8x12Code(static_cast<char>(runtime::kSkinAsciiStart + index));
            if (code >= 0)
            {
                return MessageRegion(code);
            }
        }
        break;
    }
    return {};
}

bool FindGlyphInkBounds(const std::vector<std::uint8_t>& atlas, int dx, int dy, int w, int h,
                        int& min_x, int& max_x) noexcept
{
    constexpr std::size_t kAlphaOff = 3U;
    min_x = w;
    max_x = -1;
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t off =
                ((static_cast<std::size_t>(dy + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dx + x)) *
                kRgbaBytes;
            if (atlas[off + kAlphaOff] != 0U)
            {
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
            }
        }
    }
    return max_x >= min_x;
}

runtime::SkinGlyph MeasureBakedGlyph(const std::vector<std::uint8_t>& atlas, int dx, int dy, int w,
                                     int h, char ch) noexcept
{
    constexpr std::uint8_t kSpaceAdv = 4U;
    constexpr std::uint8_t kDigitAdv = 7U;
    constexpr std::uint8_t kMinAdv = 3U;
    constexpr std::uint8_t kPunctMinAdv = 4U;
    constexpr std::uint8_t kMaxAdv = 8U;
    runtime::SkinGlyph g{};
    int min_x = 0;
    int max_x = -1;
    if (ch == ' ' || !FindGlyphInkBounds(atlas, dx, dy, w, h, min_x, max_x))
    {
        g.advance = kSpaceAdv;
        return g;
    }
    const int ink_w = max_x - min_x + 1;
    g.ink_w = static_cast<std::uint8_t>(ink_w);
    if (ch >= '0' && ch <= '9')
    {
        const int adv =
            core::math::Clamp(ink_w + 1, static_cast<int>(kDigitAdv), static_cast<int>(kMaxAdv));
        const int left_pad = std::max(0, (adv - ink_w) / 2);
        g.bearing_x = static_cast<std::int8_t>(min_x - left_pad);
        g.advance = static_cast<std::uint8_t>(adv);
        return g;
    }
    const bool narrow = ch == ':' || ch == '.' || ch == ',' || ch == ';' || ch == '!';
    g.bearing_x = static_cast<std::int8_t>(narrow ? std::max(0, min_x - 1) : min_x);
    const int min_adv = static_cast<int>(narrow ? kPunctMinAdv : kMinAdv);
    const int pad = narrow ? 2 : 1;
    g.advance = static_cast<std::uint8_t>(
        core::math::Clamp(ink_w + pad, min_adv, static_cast<int>(kMaxAdv)));
    return g;
}

void BakePsButtonsAndSymbols(const VRAMPage4bpp& font_page,
                             const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                             runtime::BakedUISkin& out)
{
    constexpr std::array<int, runtime::kSkinPsButtonCount> palettes = {2, 1, 6, 5};
    const auto bake = [&](runtime::SkinPart part, std::size_t i, int start, int pal)
    {
        const auto src = SkinSource(part, i);
        const int dx = start + static_cast<int>(i) * 12;
        Blit4bppRegion(font_page, src.x, src.y, src.width, src.height, clut480, pal, out.rgba, dx,
                       4);
        return MakeUvRect(dx, 4, src.width, src.height);
    };
    for (std::size_t i = 0; i < out.ps_buttons.size(); ++i)
    {
        out.ps_buttons[i] = bake(runtime::SkinPart::Button, i, 192, palettes[i]);
    }
    for (std::size_t i = 0; i < out.font_symbols.size(); ++i)
    {
        out.font_symbols[i] = bake(runtime::SkinPart::Symbol, i, 248, 0);
    }
}

constexpr int kLetterScale = 2;

std::size_t GlyphPixelOffset(int x, int y)
{
    return static_cast<std::size_t>((y * kSkinAtlasW) + x) * kRgbaBytes;
}

void ScaleLetter(std::vector<std::uint8_t>& atlas, int dx, int dy)
{
    std::array<std::array<std::uint32_t, kLetterWidth>, kLetterHeight> source{};
    for (int y = 0; y < kLetterHeight; ++y)
    {
        for (int x = 0; x < kLetterWidth; ++x)
        {
            source[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] =
                core::endian::ReadLe32(atlas.data() + GlyphPixelOffset(dx + x, dy + y));
        }
    }
    const auto pixel = [&](int x, int y)
    {
        const auto row = std::clamp(y, 0, kLetterHeight - 1);
        const auto col = std::clamp(x, 0, kLetterWidth - 1);
        return source[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
    };
    for (int y = 0; y < kLetterHeight; ++y)
    {
        for (int x = 0; x < kLetterWidth; ++x)
        {
            const auto center = pixel(x, y);
            const auto above = pixel(x, y - 1);
            const auto below = pixel(x, y + 1);
            const auto left = pixel(x - 1, y);
            const auto right = pixel(x + 1, y);
            const bool edge = above != below && left != right;
            const auto corner = [edge, center](std::uint32_t vertical, std::uint32_t horizontal)
            { return edge && vertical == horizontal ? vertical : center; };
            auto* top =
                atlas.data() + GlyphPixelOffset(dx + (x * kLetterScale), dy + (y * kLetterScale));
            auto* bottom = top + (kSkinAtlasW * kRgbaBytes);
            core::endian::WriteLe32(top, corner(above, left));
            core::endian::WriteLe32(top + kRgbaBytes, corner(above, right));
            core::endian::WriteLe32(bottom, corner(below, left));
            core::endian::WriteLe32(bottom + kRgbaBytes, corner(below, right));
        }
    }
}

void BakeFontGlyphs(const VRAMPage4bpp& font_page,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                    runtime::BakedUISkin& out)
{
    BakePsButtonsAndSymbols(font_page, clut480, out);
    constexpr int kScaledWidth = kLetterWidth * kLetterScale;
    constexpr int kScaledHeight = kLetterHeight * kLetterScale;
    constexpr std::array kRows = {64, 90, 168, 194};
    constexpr std::size_t kColumns = 24;
    constexpr int kInset = 4;
    static_assert(kRows.size() * kColumns >= runtime::kSkinAsciiCount);
    static_assert(kInset + (kColumns * (kScaledWidth + 2)) <= kSkinAtlasW);
    static_assert(kRows.back() + kScaledHeight <= kSkinAtlasH);
    for (std::size_t slot = 0U; slot < runtime::kSkinAsciiCount; ++slot)
    {
        const char ch = static_cast<char>(runtime::kSkinAsciiStart + slot);
        const int dx = kInset + (static_cast<int>(slot % kColumns) * (kScaledWidth + 2));
        const int dy = kRows[slot / kColumns];
        const auto src = SkinSource(runtime::SkinPart::Letter, slot);
        if (src.width == 0 && ch != ' ')
        {
            out.font_ascii[slot] = {{}, 0, 0U, 0U};
            continue;
        }
        if (src.width > 0)
        {
            Blit4bppRegion(font_page, src.x, src.y, src.width, src.height, clut480, 0, out.rgba, dx,
                           dy);
        }
        auto glyph = MeasureBakedGlyph(out.rgba, dx, dy, kLetterWidth, kLetterHeight, ch);
        ScaleLetter(out.rgba, dx, dy);
        glyph.uv = MakeUvRect(dx, dy, kScaledWidth, kScaledHeight);
        out.font_ascii[slot] = glyph;
    }
}

void BakeIcons8(const VRAMPage4bpp& font_page,
                const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                runtime::BakedUISkin& out)
{
    constexpr int kIcon8Dim = 8;
    constexpr int kIcon8DstY = 128;
    constexpr int kIcon8StepX = 10;
    constexpr int kIcon8PalDefault = 12;
    constexpr int kIcon8PalAlt = 14;
    constexpr int kAltIconA = 1;
    constexpr int kAltIconB = 3;
    constexpr int kAltIconC = 15;
    for (std::size_t i = 0U; i < runtime::kSkinIcon8Count; ++i)
    {
        const auto id = static_cast<int>(i);
        const int pal = (id == kAltIconA || id == kAltIconB || id == kAltIconC) ? kIcon8PalAlt
                                                                                : kIcon8PalDefault;
        const int dx = 4 + (id * kIcon8StepX);
        const auto src = SkinSource(runtime::SkinPart::Icon8, i);
        Blit4bppRegion(font_page, src.x, src.y, kIcon8Dim, kIcon8Dim, clut480, pal, out.rgba, dx,
                       kIcon8DstY);
        out.icons8[i] = MakeUvRect(dx, kIcon8DstY, kIcon8Dim, kIcon8Dim);
    }
}

void BakeSingleIcon16(const VRAMPage4bpp& font_page, const VRAMPage4bpp& frame_page,
                      const std::array<std::uint16_t, kClutColorsPerRow>& clut480, int slot,
                      int pal, runtime::BakedUISkin& out)
{
    const auto index = static_cast<std::size_t>(slot);
    auto src = SkinSource(runtime::SkinPart::Icon16, index);
    if (index == 20U)
    {
        src.width = src.height = 15; // Last frame icon omits the trailing padding.
    }
    const int dx = 4 + slot * 18;
    constexpr int dy = 144;
    Blit4bppRegion(src.page == kFontPage ? font_page : frame_page, src.x, src.y, src.width,
                   src.height, clut480, pal, out.rgba, dx, dy);
    out.icons16[index] = MakeUvRect(dx, dy, src.width, src.height);
}

void BakeIcons(const VRAMPage4bpp& font_page, const VRAMPage4bpp& frame_page,
               const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
               runtime::BakedUISkin& out)
{
    BakeIcons8(font_page, clut480, out);
    constexpr std::array<int, runtime::kSkinIcon16Count> kIcon16Pals = {
        8, 9, 8, 9, 8, 8, 8, 8, 8, 9, 9, 9, 8, 8, 9, 9, 8, 9, 9, 9, 9};
    for (std::size_t i = 0U; i < runtime::kSkinIcon16Count; ++i)
    {
        BakeSingleIcon16(font_page, frame_page, clut480, static_cast<int>(i), kIcon16Pals[i], out);
    }
}

void BakeFontAndSprites(const VRAMPage4bpp& font_page, const VRAMPage4bpp& frame_page,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                        runtime::BakedUISkin& out)
{
    const auto tile = SkinSource(runtime::SkinPart::Panel, 0);
    constexpr int kTileDim = 16;
    constexpr int kTileDstX = 49;
    constexpr int kTileDstY = 3;
    constexpr int kTileStepX = 20;
    constexpr std::size_t kBorderOffsetBase = 4U;
    constexpr std::size_t kBorderStyleStride = 32U;
    constexpr std::size_t kBorderSemiOffset = 16U;
    for (std::size_t st = 0U; st < runtime::kSkinWindowStyleCount; ++st)
    {
        const int dx = kTileDstX + (static_cast<int>(st) * kTileStepX);
        Blit4bppRegion(font_page, tile.x, tile.y, kTileDim, kTileDim, clut481,
                       static_cast<int>(st * 2U), out.rgba, dx, kTileDstY);
        ExtrudeBorder1px(out.rgba, dx, kTileDstY, kTileDim, kTileDim);
        out.panel_tiles[st] = MakeUvRect(dx, kTileDstY, kTileDim, kTileDim);
        const std::size_t cidx = kBorderOffsetBase + (st * kBorderStyleStride) + kBorderSemiOffset;
        out.panel_border_rgba[st] = PackRgba(DecodePs1Color(clut481[cidx]));
    }
    out.panel_tile = out.panel_tiles[0];

    constexpr int kCursorSrcX = kCursorSource.x;
    constexpr int kCursorSrcY = kCursorSource.y;
    constexpr int kCursorW = 24;
    constexpr int kCursorH = 12;
    constexpr int kCursorDstX = 132;
    constexpr int kCursorDstY = 4;
    constexpr int kCursorPal = 2;
    Blit4bppRegion(font_page, kCursorSrcX, kCursorSrcY, kCursorW, kCursorH, clut480, kCursorPal,
                   out.rgba, kCursorDstX, kCursorDstY);
    out.cursor = MakeUvRect(kCursorDstX, kCursorDstY, kCursorW, kCursorH);
    out.cursor_alt = out.cursor;

    BakeFontGlyphs(font_page, clut480, out);
    BakeIcons(font_page, frame_page, clut480, out);
}

std::vector<std::int16_t> DecodeVagMono(std::span<const std::uint8_t> vag_bytes)
{
    constexpr std::uint8_t kFlagEnd = 0x01U;
    std::vector<std::int16_t> mono;
    const std::size_t block_count = vag_bytes.size() / psx::kAdpcmBlockBytes;
    mono.reserve(block_count * psx::kAdpcmBlockSamples);
    std::int16_t prev1 = 0;
    std::int16_t prev2 = 0;
    std::array<std::int16_t, psx::kAdpcmBlockSamples> decoded{};
    for (std::size_t b = 0U; b < block_count; ++b)
    {
        const std::uint8_t* blk = vag_bytes.data() + (b * psx::kAdpcmBlockBytes);
        psx::DecodeAdpcmBlock(blk, prev1, prev2, decoded);
        mono.insert(mono.end(), decoded.begin(), decoded.end());
        if ((blk[1] & kFlagEnd) != 0U)
        {
            break;
        }
    }
    return mono;
}

struct VabBankView
{
    std::span<const std::uint8_t> vh;
    std::span<const std::uint8_t> se;
    std::span<const std::uint8_t> vb;
    std::vector<std::size_t> vag_offsets;
    std::vector<std::size_t> vag_sizes;
};

void ResampleStereoIntoMix(std::span<const std::int16_t> mono, double step, float gain_l,
                           float gain_r, std::vector<float>& mix_stereo)
{
    constexpr std::size_t kMaxClipFrames = 44100U;
    if (mono.size() < 2U || step <= 0.0)
    {
        return;
    }
    const std::size_t out_frames = std::min(
        kMaxClipFrames, static_cast<std::size_t>(static_cast<double>(mono.size() - 1U) / step));
    if (out_frames == 0U)
    {
        return;
    }
    if (mix_stereo.size() < out_frames * 2U)
    {
        mix_stereo.resize(out_frames * 2U, 0.0F);
    }
    for (std::size_t f = 0U; f < out_frames; ++f)
    {
        const double pos = static_cast<double>(f) * step;
        const auto i0 = static_cast<std::size_t>(pos);
        const auto frac = static_cast<float>(pos - static_cast<double>(i0));
        const auto s0 = static_cast<float>(mono[i0]);
        const auto s1 = static_cast<float>(mono[i0 + 1U]);
        const float sample = s0 + ((s1 - s0) * frac);
        mix_stereo[(f * 2U) + 0U] += sample * gain_l;
        mix_stereo[(f * 2U) + 1U] += sample * gain_r;
    }
}

void MixVabToneLayer(const VabBankView& bank, std::size_t prog, std::size_t tone, int note,
                     int fine, std::vector<float>& mix_stereo)
{
    constexpr std::size_t kVabToneTableOff = 0x820U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabToneBytes = 0x20U;
    constexpr std::size_t kOffVol = 2U;
    constexpr std::size_t kOffPan = 3U;
    constexpr std::size_t kOffCenter = 4U;
    constexpr std::size_t kOffShift = 5U;
    constexpr std::size_t kOffVag = 22U;
    constexpr float kMaxMidi = 127.0F;
    constexpr float kPanScale = 128.0F;
    constexpr float kSemitoneDiv = 12.0F;
    constexpr float kFineDiv = 128.0F;
    constexpr float kMasterGain = 0.72F;
    const std::size_t toff = kVabToneTableOff + (prog * kVabProgStride) + (tone * kVabToneBytes);
    if (toff + kVabToneBytes > bank.vh.size())
    {
        return;
    }
    const std::size_t vag = core::endian::ReadLe16(bank.vh.data() + toff + kOffVag);
    if (vag >= bank.vag_offsets.size() || bank.vag_sizes[vag] < psx::kAdpcmBlockBytes ||
        bank.vag_offsets[vag] + bank.vag_sizes[vag] > bank.vb.size())
    {
        return;
    }
    const std::vector<std::int16_t> mono =
        DecodeVagMono(bank.vb.subspan(bank.vag_offsets[vag], bank.vag_sizes[vag]));
    const int center = static_cast<int>(bank.vh[toff + kOffCenter]);
    const int shift = static_cast<int>(bank.vh[toff + kOffShift]);
    const float semis =
        static_cast<float>(note - center) + (static_cast<float>(fine + shift) / kFineDiv);
    const double step = std::exp2(static_cast<double>(semis / kSemitoneDiv));
    const float gain = (static_cast<float>(bank.vh[toff + kOffVol]) / kMaxMidi) * kMasterGain;
    const std::uint8_t pan = bank.vh[toff + kOffPan];
    const float gain_l = gain * (static_cast<float>(128 - static_cast<int>(pan)) / kPanScale);
    const float gain_r = gain * (static_cast<float>(pan) / kPanScale);
    ResampleStereoIntoMix(mono, step, gain_l, gain_r, mix_stereo);
}

const bof3::EmiTocEntry* FindCommonBankEntry(std::span<const bof3::EmiTocEntry> entries,
                                             std::uint32_t type) noexcept
{
    for (const bof3::EmiTocEntry& e : entries)
    {
        if (e.load_arg == kSndBankCommonLoadArg && e.type == type)
        {
            return &e;
        }
    }
    return nullptr;
}

bool LoadCommonVabBank(std::span<const std::uint8_t> first_emi,
                       std::span<const bof3::EmiTocEntry> entries, VabBankView& bank)
{
    constexpr std::size_t kVabHeaderMin = 0x820U;
    constexpr std::size_t kVabOffProgs = 18U;
    constexpr std::size_t kVabOffVags = 22U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabVagTableEntries = 256U;
    constexpr std::size_t kVabVagSizeShift = 3U;
    const bof3::EmiTocEntry* vh_e = FindCommonBankEntry(entries, kEmiTypeVabHeader);
    const bof3::EmiTocEntry* se_e = FindCommonBankEntry(entries, kEmiTypeSeTable);
    const bof3::EmiTocEntry* vb_e = FindCommonBankEntry(entries, kEmiTypeVabBody);
    if (vh_e == nullptr || se_e == nullptr || vb_e == nullptr || vh_e->size < kVabHeaderMin)
    {
        return false;
    }
    bank.vh = first_emi.subspan(vh_e->data_offset, vh_e->size);
    bank.se = first_emi.subspan(se_e->data_offset, se_e->size);
    bank.vb = first_emi.subspan(vb_e->data_offset, vb_e->size);
    const std::size_t progs = core::endian::ReadLe16(bank.vh.data() + kVabOffProgs);
    const std::size_t vags = core::endian::ReadLe16(bank.vh.data() + kVabOffVags);
    const std::size_t vag_table_off = kVabHeaderMin + (progs * kVabProgStride);
    if (vag_table_off + (kVabVagTableEntries * 2U) > bank.vh.size())
    {
        return false;
    }
    bank.vag_sizes.assign(kVabVagTableEntries, 0U);
    bank.vag_offsets.assign(kVabVagTableEntries, 0U);
    std::size_t cur = 0U;
    for (std::size_t i = 0U; i < kVabVagTableEntries; ++i)
    {
        bank.vag_sizes[i] = static_cast<std::size_t>(
                                core::endian::ReadLe16(bank.vh.data() + vag_table_off + (i * 2U)))
                            << kVabVagSizeShift;
        if (i <= vags)
        {
            bank.vag_offsets[i] = cur;
            cur += bank.vag_sizes[i];
        }
    }
    return true;
}

void BakeSingleMenuSfx(const VabBankView& bank, std::size_t se_id, runtime::SkinSfxClip& clip)
{
    constexpr std::size_t kVabHeaderMin = 0x820U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabToneBytes = 0x20U;
    constexpr std::size_t kSeRecordBytes = 4U;
    constexpr std::uint8_t kProgMask = 0x7FU;
    constexpr unsigned kToneShift = 4U;
    constexpr unsigned kLayerShift = 5U;
    constexpr std::uint8_t kLayerMask = 0x03U;
    constexpr std::size_t kOffMinNote = 6U;
    constexpr std::size_t kOffShiftByte = 5U;
    const std::size_t rec_off = se_id * kSeRecordBytes;
    if (rec_off + kSeRecordBytes > bank.se.size())
    {
        return;
    }
    const std::size_t prog = bank.se[rec_off + 1U] & kProgMask;
    const auto base_tone = static_cast<std::size_t>(bank.se[rec_off + 2U] >> kToneShift);
    const auto layers =
        static_cast<std::size_t>((bank.se[rec_off + 3U] >> kLayerShift) & kLayerMask);
    const std::size_t base_toff =
        kVabHeaderMin + (prog * kVabProgStride) + (base_tone * kVabToneBytes);
    if (base_toff + kVabToneBytes > bank.vh.size())
    {
        return;
    }
    const int note = static_cast<int>(bank.vh[base_toff + kOffMinNote]);
    const int fine = static_cast<int>(bank.vh[base_toff + kOffShiftByte]);
    std::vector<float> mix;
    for (std::size_t l = 0U; l <= layers; ++l)
    {
        MixVabToneLayer(bank, prog, base_tone + l, note, fine, mix);
    }
    if (mix.empty())
    {
        return;
    }
    clip.sample_rate = runtime::kSkinSfxSampleRate;
    clip.pcm.resize(mix.size());
    for (std::size_t s = 0U; s < mix.size(); ++s)
    {
        clip.pcm[s] = core::math::Clamp16(static_cast<int>(std::lround(mix[s])));
    }
}

void BakeCommonMenuSfx(std::span<const std::uint8_t> first_emi,
                       std::span<const bof3::EmiTocEntry> entries, runtime::BakedUISkin& out)
{
    VabBankView bank;
    if (!LoadCommonVabBank(first_emi, entries, bank))
    {
        return;
    }
    constexpr std::array<std::size_t, runtime::kSkinSfxCount> kSeIds = {0U, 1U, 2U, 3U, 4U, 6U, 7U};
    for (std::size_t idx = 0U; idx < runtime::kSkinSfxCount; ++idx)
    {
        BakeSingleMenuSfx(bank, kSeIds[idx], out.sfx[idx]);
    }
}

std::uint64_t CombineSkinHashes(std::uint64_t first_hash,
                                std::span<const std::uint8_t> start_emi) noexcept
{
    if (start_emi.empty())
    {
        return first_hash;
    }
    return core::hash::HashCombine64(first_hash, core::hash::Fnv1a64(start_emi));
}

bool UISkinSourceHash(const void* /*ctx*/, runtime::AbiDiscReader disc,
                      std::uint64_t* out_hash) noexcept
{
    if (out_hash == nullptr)
    {
        return false;
    }
    std::vector<std::uint8_t> first;
    if (!disc.ReadFileInto(kFirstEmiPath, first) || first.empty())
    {
        return false;
    }
    std::vector<std::uint8_t> start;
    (void)disc.ReadFileInto(kStartEmiPath, start);
    *out_hash = CombineSkinHashes(core::hash::Fnv1a64(first), start);
    return true;
}

bool UISkinBake(const void* /*ctx*/, runtime::AbiDiscReader disc,
                runtime::AbiSkinSink out_skin) noexcept
{
    std::vector<std::uint8_t> first;
    if (!disc.ReadFileInto(kFirstEmiPath, first) || first.empty())
    {
        return false;
    }
    std::vector<std::uint8_t> start;
    (void)disc.ReadFileInto(kStartEmiPath, start);
    runtime::BakedUISkin baked;
    if (!bof3::BakeUISkin(first, start, baked))
    {
        return false;
    }
    return runtime::EmitBakedSkinToSink(baked, out_skin);
}

}

namespace bof3
{

const bof3::EmiTocEntry* FindTocEntry(std::span<const bof3::EmiTocEntry> entries,
                                      std::uint16_t type, std::uint32_t load_arg)
{
    for (const bof3::EmiTocEntry& e : entries)
    {
        if (e.type == type && e.load_arg == load_arg)
        {
            return &e;
        }
    }
    return nullptr;
}

namespace
{
bool ReadWindowPage(std::span<const std::uint8_t> archive, VRAMPage4bpp& page)
{
    std::vector<EmiTocEntry> toc;
    if (!ParseEmiToc(archive, toc))
    {
        return false;
    }
    const auto* entry = FindTocEntry(toc, kEmiTypeVRAM, kWindowTpageLoadArg);
    return entry && UnpackVRAMEntry(archive, *entry, page);
}

void DecodeFrameCoverage(const VRAMPage4bpp& frame,
                         const std::array<std::uint16_t, kClutColorsPerRow>& clut,
                         TextFramePage& out)
{
    // UI_SpriteDraw selects the frame palette at CLUT x=176 on both menu pages.
    constexpr auto kCell = TextFramePage::kCell;
    for (int y = 0; y < std::min(TextFramePage::kExtent, frame.height_px); ++y)
    {
        for (int x = 0; x < std::min(TextFramePage::kExtent, frame.width_px); ++x)
        {
            if (Sample4bpp(frame, clut, kFramePalette, x, y) != 0U)
            {
                const auto tile = (y / kCell) * TextFramePage::kColumns + x / kCell;
                auto& row =
                    out.tiles[static_cast<std::size_t>(tile)][static_cast<std::size_t>(y % kCell)];
                row |= static_cast<std::uint8_t>(1U << (x % kCell));
            }
        }
    }
}
} // namespace

void DecodeTextFrames(psx::IDiscSource& disc, TextWindowFrames& out)
{
    const auto first = disc.ReadFile(kFirstEmiPath);
    std::vector<EmiTocEntry> toc;
    if (!first || !ParseEmiToc(*first, toc))
    {
        return;
    }
    const auto* colors = FindTocEntry(toc, kEmiTypeRam, kClutRow481LoadArg);
    std::array<std::uint16_t, kClutColorsPerRow> clut{};
    if (!colors || !ReadClutRow(*first, *colors, clut))
    {
        return;
    }
    VRAMPage4bpp frame;
    const auto* page = FindTocEntry(toc, kEmiTypeVRAM, kFrameTpageLoadArg);
    if (page && UnpackVRAMEntry(*first, *page, frame))
    {
        DecodeFrameCoverage(frame, clut, out.panels);
    }
    if (const auto start = disc.ReadFile(kStartEmiPath); start && ReadWindowPage(*start, frame))
    {
        DecodeFrameCoverage(frame, clut, out.windows);
    }
}

bool BakeUISkin(std::span<const std::uint8_t> first_emi, std::span<const std::uint8_t> start_emi,
                runtime::BakedUISkin& out)
{
    std::vector<bof3::EmiTocEntry> entries;
    if (!bof3::ParseEmiToc(first_emi, entries))
    {
        return false;
    }
    const bof3::EmiTocEntry* font_e = FindTocEntry(entries, kEmiTypeVRAM, kFontTpageLoadArg);
    const bof3::EmiTocEntry* frame_e = FindTocEntry(entries, kEmiTypeVRAM, kFrameTpageLoadArg);
    const bof3::EmiTocEntry* clut480_e = FindTocEntry(entries, kEmiTypeRam, kClutRow480LoadArg);
    const bof3::EmiTocEntry* clut481_e = FindTocEntry(entries, kEmiTypeRam, kClutRow481LoadArg);
    VRAMPage4bpp font_page;
    VRAMPage4bpp frame_page;
    std::array<std::uint16_t, kClutColorsPerRow> clut480{};
    std::array<std::uint16_t, kClutColorsPerRow> clut481{};
    if (font_e == nullptr || frame_e == nullptr || clut480_e == nullptr || clut481_e == nullptr ||
        !UnpackVRAMEntry(first_emi, *font_e, font_page) ||
        !UnpackVRAMEntry(first_emi, *frame_e, frame_page) ||
        !ReadClutRow(first_emi, *clut480_e, clut480) ||
        !ReadClutRow(first_emi, *clut481_e, clut481))
    {
        return false;
    }
    out = {};
    out.width = kSkinAtlasW;
    out.height = kSkinAtlasH;
    out.source_hash = CombineSkinHashes(core::hash::Fnv1a64(first_emi), start_emi);
    out.rgba.assign(static_cast<std::size_t>(kSkinAtlasW) * static_cast<std::size_t>(kSkinAtlasH) *
                        kRgbaBytes,
                    0U);
    BakeOrnateNineSlice(frame_page, clut481, out);
    BakeFontAndSprites(font_page, frame_page, clut480, clut481, out);
    VRAMPage4bpp win_page;
    if (!start_emi.empty() && ReadWindowPage(start_emi, win_page))
    {
        BakeWindowFramePieces(win_page, clut481, out);
    }
    BakeCommonMenuSfx(first_emi, entries, out);
    return out.Valid();
}

bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi, runtime::BakedUISkin& out)
{
    return BakeUISkin(first_emi, {}, out);
}

constexpr runtime::UISkinProviderApi s_provider{
    .source_hash = &UISkinSourceHash,
    .bake = &UISkinBake,
    .region = &SkinSource,
};

const runtime::UISkinProviderApi& UISkinProvider() noexcept
{
    return s_provider;
}

}
