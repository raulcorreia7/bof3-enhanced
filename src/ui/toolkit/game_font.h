#pragma once

#include "ui/toolkit/draw_backend.h"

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

/// An 8x12 monochrome bitmap glyph styled after Breath of Fire III's PS1 UI font.
/// Bits are stored MSB-first (bit 7 = x 0, bit 0 = x 7), rows run top to bottom.
struct GamePixelGlyph
{
    std::array<std::uint8_t, kGamePixelGlyphHeight> rows{};
    int width = kGamePixelGlyphWidth;
    int bearing_x = 0;
    int advance = 6;
};

/// Fixed-capacity 2x edge-smoothed monochrome glyph mask (MSB-first: bit 31 = x 0).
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

/// Returns the built-in BOF3-style 8x12 pixel glyph for ASCII, Latin-1 Supplement,
/// Latin Extended-A/B (including Vietnamese), Greek, Cyrillic (including Ukrainian and Serbian),
/// smart quotes, currency, RPG symbols, and common CJK punctuation,
/// or nullptr when the caller should fall back to a .hex bitmap font or TTF.
[[nodiscard]] const GamePixelGlyph* LookupGamePixelGlyph(char32_t cp) noexcept;

/// Applies Scale2x/EPX edge-preserving diagonal smoothing to a built-in BOF3 glyph.
[[nodiscard]] UpscaledGlyphMask UpscaleGameGlyph2x(const GamePixelGlyph& glyph) noexcept;

/// Applies Scale2x/EPX edge-preserving diagonal smoothing to an MSB-first bitmap glyph.
[[nodiscard]] UpscaledGlyphMask UpscaleBitmapGlyph2x(std::span<const std::uint16_t> rows, int width,
                                                     int bearing_x = 0, int advance = 0) noexcept;

/// Returns true when LookupGamePixelGlyph provides a built-in glyph for cp.
[[nodiscard]] inline bool HasGamePixelGlyph(char32_t cp) noexcept
{
    return LookupGamePixelGlyph(cp) != nullptr;
}

/// Maps a BOF3 PS1 UI_TEXT_* palette index (low 3 bits) to its RGBA foreground color.
[[nodiscard]] Color4 GameTextPaletteColor(int palette_index) noexcept;

/// Returns the crisp dark drop-shadow color paired with BOF3 pixel and disc text.
[[nodiscard]] Color4 GameTextShadowColor() noexcept;

} // namespace ui
