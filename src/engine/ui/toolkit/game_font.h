#pragma once

#include "engine/ui/toolkit/draw_backend.h"

#include <array>
#include <cstdint>
#include <span>

namespace ui
{

inline constexpr int kGamePixelGlyphWidth = 8;
inline constexpr int kGamePixelGlyphHeight = 12;
inline constexpr int kGameTextPaletteCount = 8;
inline constexpr int kGameHQScale = 2;
inline constexpr int kGameHQGlyphMaxWidth = 32;
inline constexpr int kGameHQGlyphMaxHeight = 32;

/// Bits are stored MSB-first (bit 7 = x 0, bit 0 = x 7), rows run top to bottom.
struct GamePixelGlyph
{
    std::array<std::uint8_t, kGamePixelGlyphHeight> rows{};
    int width = kGamePixelGlyphWidth;
    int bearing_x = 0;
    int advance = 6;
};

struct UpscaledGlyphMask
{
    std::array<std::uint32_t, kGameHQGlyphMaxHeight> rows{};
    int width = 0;
    int height = 0;
    int bearing_x = 0;
    int advance = 0;

    [[nodiscard]] bool Pixel(int x, int y) const noexcept
    {
        if (x < 0 || x >= width || y < 0 || y >= height)
        {
            return false;
        }
        constexpr std::uint32_t kMsb = 0x80000000U;
        return (rows[static_cast<std::size_t>(y)] & (kMsb >> static_cast<unsigned>(x))) != 0U;
    }
};

[[nodiscard]] const GamePixelGlyph* LookupGamePixelGlyph(char32_t cp) noexcept;

[[nodiscard]] UpscaledGlyphMask UpscaleGameGlyph2x(const GamePixelGlyph& glyph) noexcept;

[[nodiscard]] UpscaledGlyphMask UpscaleBitmapGlyph2x(std::span<const std::uint16_t> rows, int width,
                                                     int bearing_x = 0, int advance = 0) noexcept;

[[nodiscard]] inline bool HasGamePixelGlyph(char32_t cp) noexcept
{
    return LookupGamePixelGlyph(cp) != nullptr;
}

[[nodiscard]] Color4 GameTextPaletteColor(int palette_index) noexcept;

[[nodiscard]] Color4 GameTextShadowColor() noexcept;

} // namespace ui
