#pragma once

#include "ui/toolkit/draw_backend.h"

#include <array>
#include <cstdint>

namespace engine::ui
{

inline constexpr int kGamePixelGlyphWidth = 8;
inline constexpr int kGamePixelGlyphHeight = 12;
inline constexpr int kGameTextPaletteCount = 8;

/// An 8x12 monochrome bitmap glyph styled after Breath of Fire III's PS1 UI font.
/// Bits are stored MSB-first (bit 7 = x 0, bit 0 = x 7), rows run top to bottom.
struct GamePixelGlyph
{
    std::array<std::uint8_t, kGamePixelGlyphHeight> rows{};
    int width = kGamePixelGlyphWidth;
    int bearing_x = 0;
    int advance = 6;
};

/// Returns the built-in BOF3-style 8x12 pixel glyph for ASCII, Latin-1 Supplement,
/// Latin Extended-A, Greek, Cyrillic, and common CJK/typographic punctuation,
/// or nullptr when the caller should fall back to a .hex bitmap font or TTF.
[[nodiscard]] const GamePixelGlyph* LookupGamePixelGlyph(char32_t cp) noexcept;

/// Returns true when LookupGamePixelGlyph provides a built-in glyph for cp.
[[nodiscard]] inline bool HasGamePixelGlyph(char32_t cp) noexcept
{
    return LookupGamePixelGlyph(cp) != nullptr;
}

/// Maps a BOF3 PS1 UI_TEXT_* palette index (low 3 bits) to its RGBA foreground color.
[[nodiscard]] Color4 GameTextPaletteColor(int palette_index) noexcept;

/// Returns the crisp dark drop-shadow color paired with BOF3 pixel and disc text.
[[nodiscard]] Color4 GameTextShadowColor() noexcept;

} // namespace engine::ui
