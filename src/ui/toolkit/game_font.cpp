#include "ui/toolkit/game_font.h"

#include "base/math/math.h"
#include "ui/toolkit/draw_backend.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ui
{
namespace
{

using GlyphRows = std::array<std::uint8_t, kGamePixelGlyphHeight>;

constexpr int kAsciiStart = 0x20;
constexpr int kAsciiEnd = 0x7E;
constexpr int kSpaceAdvance = 4;
constexpr int kDigitAdvance = 7;
constexpr int kMinAdvance = 3;
constexpr int kNarrowPunctAdvance = 4;
constexpr int kMaxAdvance = 8;

enum class Diacritic : std::uint8_t
{
    None,
    Acute,
    Grave,
    Circumflex,
    Tilde,
    Diaeresis,
    Ring,
    Cedilla,
    Ogonek,
    Caron,
    Macron,
    Breve,
    DotAbove,
    DoubleAcute,
    CommaBelow,
    HookAbove,
    DotBelow,
    Horn,
    Stroke,
};

struct RawGlyphEntry
{
    char32_t cp;
    GlyphRows rows;
    int fixed_advance = 0;
};

struct CompositeEntry
{
    char32_t cp;
    char32_t base;
    Diacritic mark;
    bool uppercase;
    Diacritic mark2 = Diacritic::None;
};

constexpr std::uint8_t B(std::uint8_t v) noexcept
{
    return v;
}

constexpr std::uint8_t kHighBitMask = 0x80U;

bool MeasureInkBounds(const GlyphRows& rows, int& min_x, int& max_x) noexcept
{
    min_x = kGamePixelGlyphWidth;
    max_x = -1;
    for (const std::uint8_t row : rows)
    {
        for (int x = 0; x < kGamePixelGlyphWidth; ++x)
        {
            if ((row & (kHighBitMask >> static_cast<unsigned>(x))) != 0U)
            {
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
            }
        }
    }
    return max_x >= min_x;
}

bool IsNarrowPunctuation(char32_t cp) noexcept
{
    return cp == U':' || cp == U'.' || cp == U',' || cp == U';' || cp == U'!' || cp == U'\u00A1' ||
           cp == U'\u3001' || cp == U'\u3002' || cp == U'\u30FB';
}

int CenteredBearingX(int min_x, int ink_w, int adv) noexcept
{
    return min_x - std::max(0, (adv - ink_w) / 2);
}

// Helper to compute tight ink bounds and proportional advance matching BOF3's disc font.
GamePixelGlyph BuildMeasuredGlyph(char32_t cp, const GlyphRows& rows,
                                  int fixed_advance = 0) noexcept
{
    GamePixelGlyph g{};
    g.rows = rows;
    g.width = kGamePixelGlyphWidth;
    if (cp == U' ' || cp == U'\u00A0')
    {
        g.advance = kSpaceAdvance;
        return g;
    }
    if (cp == U'\u3000')
    {
        g.advance = kMaxAdvance;
        return g;
    }
    int min_x = kGamePixelGlyphWidth;
    int max_x = -1;
    if (!MeasureInkBounds(rows, min_x, max_x))
    {
        g.advance = fixed_advance > 0 ? fixed_advance : kSpaceAdvance;
        return g;
    }
    const int ink_w = max_x - min_x + 1;
    if (fixed_advance > 0)
    {
        g.bearing_x = CenteredBearingX(min_x, ink_w, fixed_advance);
        g.advance = fixed_advance;
        return g;
    }
    if (cp >= U'0' && cp <= U'9')
    {
        const int adv = std::min(kMaxAdvance, std::max(kDigitAdvance, ink_w + 1));
        g.bearing_x = CenteredBearingX(min_x, ink_w, adv);
        g.advance = adv;
        return g;
    }
    const bool narrow = IsNarrowPunctuation(cp);
    g.bearing_x = narrow ? std::max(0, min_x - 1) : min_x;
    g.advance = core::Clamp(ink_w + (narrow ? 2 : 1), narrow ? kNarrowPunctAdvance : kMinAdvance,
                            kMaxAdvance);
    return g;
}

// Clean-room 8x12 RPG pixel font inspired by late-90s PS1 JRPG serif-touched typefaces.
// Vertical grid: rows 0-1 headroom/uppercase diacritics, 2-9 cap height, 4-9 lowercase x-height,
// 10-11 descenders and below-base marks.
constexpr std::array<RawGlyphEntry, 95> kAsciiGlyphs{{
    {U' ', {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}, kSpaceAdvance},
    {U'!', {{0, 0, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0, 0}}},
    {U'"', {{0, 0, 0x66, 0x66, 0x24, 0, 0, 0, 0, 0, 0, 0}}},
    {U'#', {{0, 0, 0x24, 0x24, 0x7E, 0x24, 0x24, 0x7E, 0x24, 0x24, 0, 0}}},
    {U'$', {{0, 0x10, 0x3C, 0x54, 0x50, 0x38, 0x14, 0x54, 0x38, 0x10, 0, 0}}},
    {U'%', {{0, 0, 0x62, 0x64, 0x08, 0x10, 0x20, 0x4C, 0x8C, 0x00, 0, 0}}},
    {U'&', {{0, 0, 0x30, 0x48, 0x48, 0x30, 0x5A, 0x8C, 0x8C, 0x76, 0, 0}}},
    {U'\'', {{0, 0, 0x18, 0x18, 0x10, 0, 0, 0, 0, 0, 0, 0}}},
    {U'(', {{0, 0, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x30, 0x18, 0x0C, 0, 0}}},
    {U')', {{0, 0, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0, 0}}},
    {U'*', {{0, 0, 0x00, 0x10, 0x54, 0x38, 0x38, 0x54, 0x10, 0x00, 0, 0}}},
    {U'+', {{0, 0, 0x00, 0x10, 0x10, 0x7C, 0x10, 0x10, 0x00, 0x00, 0, 0}}},
    {U',', {{0, 0, 0, 0, 0, 0, 0, 0x00, 0x18, 0x18, 0x10, 0}}},
    {U'-', {{0, 0, 0, 0, 0, 0x7E, 0, 0, 0, 0, 0, 0}}},
    {U'.', {{0, 0, 0, 0, 0, 0, 0, 0x00, 0x18, 0x18, 0, 0}}},
    {U'/', {{0, 0, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x00, 0, 0}}},
    {U'0', {{0, 0, 0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'1', {{0, 0, 0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'2', {{0, 0, 0x3C, 0x66, 0x06, 0x0C, 0x18, 0x30, 0x66, 0x7E, 0, 0}}},
    {U'3', {{0, 0, 0x3C, 0x66, 0x06, 0x1C, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'4', {{0, 0, 0x0C, 0x1C, 0x2C, 0x4C, 0x7E, 0x0C, 0x0C, 0x1E, 0, 0}}},
    {U'5', {{0, 0, 0x7E, 0x60, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'6', {{0, 0, 0x38, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'7', {{0, 0, 0x7E, 0x66, 0x06, 0x0C, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'8', {{0, 0, 0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'9', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0, 0}}},
    {U':', {{0, 0, 0, 0x18, 0x18, 0, 0, 0x18, 0x18, 0, 0, 0}}},
    {U';', {{0, 0, 0, 0x18, 0x18, 0, 0, 0x18, 0x18, 0x10, 0, 0}}},
    {U'<', {{0, 0, 0x0C, 0x18, 0x30, 0x60, 0x30, 0x18, 0x0C, 0, 0, 0}}},
    {U'=', {{0, 0, 0, 0, 0x7E, 0, 0x7E, 0, 0, 0, 0, 0}}},
    {U'>', {{0, 0, 0x30, 0x18, 0x0C, 0x06, 0x0C, 0x18, 0x30, 0, 0, 0}}},
    {U'?', {{0, 0, 0x3C, 0x66, 0x06, 0x0C, 0x18, 0x00, 0x18, 0x18, 0, 0}}},
    {U'@', {{0, 0, 0x3C, 0x42, 0x9A, 0xA6, 0xA6, 0x9E, 0x40, 0x3E, 0, 0}}},
    {U'A', {{0, 0, 0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'B', {{0, 0, 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'C', {{0, 0, 0x3C, 0x66, 0x60, 0x60, 0x60, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'D', {{0, 0, 0x78, 0x6C, 0x66, 0x66, 0x66, 0x66, 0x6C, 0x78, 0, 0}}},
    {U'E', {{0, 0, 0x7E, 0x62, 0x60, 0x78, 0x60, 0x60, 0x62, 0x7E, 0, 0}}},
    {U'F', {{0, 0, 0x7E, 0x62, 0x60, 0x78, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'G', {{0, 0, 0x3C, 0x66, 0x60, 0x60, 0x6E, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'H', {{0, 0, 0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'I', {{0, 0, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'J', {{0, 0, 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38, 0, 0}}},
    {U'K', {{0, 0, 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'L', {{0, 0, 0x60, 0x60, 0x60, 0x60, 0x60, 0x62, 0x62, 0x7E, 0, 0}}},
    {U'M', {{0, 0, 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x63, 0, 0}}},
    {U'N', {{0, 0, 0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'O', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'P', {{0, 0, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0, 0}}},
    {U'Q', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x6E, 0x3C, 0x0E, 0, 0}}},
    {U'R', {{0, 0, 0x7C, 0x66, 0x66, 0x7C, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'S', {{0, 0, 0x3C, 0x66, 0x60, 0x3C, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'T', {{0, 0, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'U', {{0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'V', {{0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x3C, 0x18, 0, 0}}},
    {U'W', {{0, 0, 0x63, 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0, 0}}},
    {U'X', {{0, 0, 0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x66, 0, 0}}},
    {U'Y', {{0, 0, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'Z', {{0, 0, 0x7E, 0x66, 0x0C, 0x18, 0x30, 0x62, 0x66, 0x7E, 0, 0}}},
    {U'[', {{0, 0, 0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0, 0}}},
    {U'\\', {{0, 0, 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x00, 0, 0}}},
    {U']', {{0, 0, 0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0, 0}}},
    {U'^', {{0, 0, 0x18, 0x3C, 0x66, 0, 0, 0, 0, 0, 0, 0}}},
    {U'_', {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x7E, 0}}},
    {U'`', {{0, 0, 0x30, 0x18, 0x0C, 0, 0, 0, 0, 0, 0, 0}}},
    {U'a', {{0, 0, 0, 0, 0x3C, 0x06, 0x3E, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'b', {{0, 0, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'c', {{0, 0, 0, 0, 0x3C, 0x66, 0x60, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'd', {{0, 0, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'e', {{0, 0, 0, 0, 0x3C, 0x66, 0x7E, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'f', {{0, 0, 0x1C, 0x36, 0x30, 0x7C, 0x30, 0x30, 0x30, 0x30, 0, 0}}},
    {U'g', {{0, 0, 0, 0, 0x3E, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x66, 0x3C}}},
    {U'h', {{0, 0, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'i', {{0, 0, 0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'j', {{0, 0, 0x0C, 0x00, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38}}},
    {U'k', {{0, 0, 0x60, 0x60, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'l', {{0, 0, 0x38, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'm', {{0, 0, 0, 0, 0x76, 0x7F, 0x6B, 0x6B, 0x63, 0x63, 0, 0}}},
    {U'n', {{0, 0, 0, 0, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'o', {{0, 0, 0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'p', {{0, 0, 0, 0, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60}}},
    {U'q', {{0, 0, 0, 0, 0x3E, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x06}}},
    {U'r', {{0, 0, 0, 0, 0x6E, 0x76, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U's', {{0, 0, 0, 0, 0x3E, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0, 0}}},
    {U't', {{0, 0, 0x30, 0x30, 0x7C, 0x30, 0x30, 0x30, 0x36, 0x1C, 0, 0}}},
    {U'u', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'v', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x3C, 0x3C, 0x18, 0, 0}}},
    {U'w', {{0, 0, 0, 0, 0x63, 0x63, 0x6B, 0x6B, 0x7F, 0x36, 0, 0}}},
    {U'x', {{0, 0, 0, 0, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0, 0}}},
    {U'y', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x66, 0x3C}}},
    {U'z', {{0, 0, 0, 0, 0x7E, 0x0C, 0x18, 0x30, 0x62, 0x7E, 0, 0}}},
    {U'{', {{0, 0, 0x0E, 0x18, 0x18, 0x70, 0x18, 0x18, 0x18, 0x0E, 0, 0}}},
    {U'|', {{0, 0, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'}', {{0, 0, 0x70, 0x18, 0x18, 0x0E, 0x18, 0x18, 0x18, 0x70, 0, 0}}},
    {U'~', {{0, 0, 0, 0x32, 0x4C, 0, 0, 0, 0, 0, 0, 0}}},
}};

// Full Latin-1 Supplement symbols, smart quotes, currency, RPG icons, and CJK punctuation.
constexpr std::array<RawGlyphEntry, 98> kSpecialGlyphs{{
    {U'\u00A0', {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}, kSpaceAdvance},
    {U'\u00A1', {{0, 0, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u00A2', {{0, 0, 0x08, 0x3C, 0x6A, 0x68, 0x68, 0x6A, 0x3C, 0x08, 0, 0}}},
    {U'\u00A3', {{0, 0, 0x1C, 0x36, 0x30, 0x7C, 0x30, 0x30, 0x66, 0x7C, 0, 0}}},
    {U'\u00A4', {{0, 0, 0, 0x42, 0x3C, 0x24, 0x24, 0x3C, 0x42, 0, 0, 0}}},
    {U'\u00A5', {{0, 0, 0x66, 0x66, 0x3C, 0x7E, 0x18, 0x7E, 0x18, 0x18, 0, 0}}},
    {U'\u00A6', {{0, 0, 0x18, 0x18, 0x18, 0x00, 0x00, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u00A7', {{0, 0, 0x3C, 0x60, 0x38, 0x4C, 0x64, 0x38, 0x0C, 0x78, 0, 0}}},
    {U'\u00A8', {{0, 0x24, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u00A9', {{0, 0, 0x3C, 0x42, 0x99, 0xA5, 0xA1, 0xA5, 0x99, 0x42, 0x3C, 0}}},
    {U'\u00AA', {{0, 0, 0x3C, 0x06, 0x3E, 0x66, 0x3E, 0x00, 0x3E, 0, 0, 0}}},
    {U'\u00AB', {{0, 0, 0, 0x12, 0x24, 0x48, 0x24, 0x12, 0, 0, 0, 0}}},
    {U'\u00AC', {{0, 0, 0, 0, 0x7E, 0x06, 0x06, 0, 0, 0, 0, 0}}},
    {U'\u00AD', {{0, 0, 0, 0, 0, 0x3C, 0, 0, 0, 0, 0, 0}}},
    {U'\u00AE', {{0, 0, 0x3C, 0x42, 0xB9, 0xA5, 0xB9, 0xA5, 0x42, 0x3C, 0, 0}}},
    {U'\u00AF', {{0, 0x7E, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u00B0', {{0, 0, 0x18, 0x24, 0x18, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u00B1', {{0, 0, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x7E, 0, 0, 0}}},
    {U'\u00B2', {{0, 0x3C, 0x06, 0x18, 0x30, 0x3E, 0, 0, 0, 0, 0, 0}}},
    {U'\u00B3', {{0, 0x3C, 0x06, 0x1C, 0x06, 0x3C, 0, 0, 0, 0, 0, 0}}},
    {U'\u00B4', {{0, 0x0C, 0x18, 0, 0, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u00B5', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x7E, 0x60, 0x60, 0}}},
    {U'\u00B6', {{0, 0, 0x3F, 0x7B, 0x7B, 0x3B, 0x1B, 0x1B, 0x1B, 0x1B, 0, 0}}},
    {U'\u00B7', {{0, 0, 0, 0, 0, 0x18, 0x18, 0, 0, 0, 0, 0}}},
    {U'\u00B8', {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0x18, 0x30, 0}}},
    {U'\u00B9', {{0, 0x18, 0x38, 0x18, 0x18, 0x3C, 0, 0, 0, 0, 0, 0}}},
    {U'\u00BA', {{0, 0, 0x18, 0x24, 0x24, 0x18, 0x00, 0x3C, 0, 0, 0, 0}}},
    {U'\u00BB', {{0, 0, 0, 0x48, 0x24, 0x12, 0x24, 0x48, 0, 0, 0, 0}}},
    {U'\u00BC', {{0, 0x40, 0xC2, 0x44, 0x48, 0x12, 0x26, 0x4F, 0x02, 0, 0, 0}}},
    {U'\u00BD', {{0, 0x40, 0xC2, 0x44, 0x4C, 0x12, 0x24, 0x48, 0x0E, 0, 0, 0}}},
    {U'\u00BE', {{0, 0xE0, 0x62, 0xC4, 0x68, 0x12, 0x26, 0x4F, 0x02, 0, 0, 0}}},
    {U'\u00BF', {{0, 0, 0x18, 0x18, 0x00, 0x18, 0x30, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u00C6', {{0, 0, 0x1F, 0x36, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x67, 0, 0}}},
    {U'\u00D0', {{0, 0, 0x78, 0x6C, 0x66, 0xF6, 0x66, 0x66, 0x6C, 0x78, 0, 0}}},
    {U'\u00D7', {{0, 0, 0, 0x42, 0x24, 0x18, 0x24, 0x42, 0, 0, 0, 0}}},
    {U'\u00D8', {{0, 0, 0x3E, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u00DE', {{0, 0, 0x60, 0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u00DF', {{0, 0, 0x3C, 0x66, 0x66, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0, 0}}},
    {U'\u00E6', {{0, 0, 0, 0, 0x3C, 0x06, 0x3E, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'\u00F0', {{0, 0, 0x38, 0x1C, 0x3E, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u00F7', {{0, 0, 0x18, 0x18, 0x00, 0x7E, 0x00, 0x18, 0x18, 0, 0, 0}}},
    {U'\u00F8', {{0, 0, 0, 0x06, 0x3E, 0x66, 0x6E, 0x76, 0x66, 0x7C, 0, 0}}},
    {U'\u00FE', {{0, 0, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0}}},
    {U'\u010F', {{0, 0x02, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'\u0110', {{0, 0, 0x78, 0x6C, 0x66, 0xF6, 0x66, 0x66, 0x6C, 0x78, 0, 0}}},
    {U'\u0111', {{0, 0, 0x06, 0x1F, 0x3E, 0x66, 0x66, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'\u0131', {{0, 0, 0, 0, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u0141', {{0, 0, 0x60, 0x60, 0x70, 0x60, 0xE0, 0x62, 0x62, 0x7E, 0, 0}}},
    {U'\u0142', {{0, 0, 0x38, 0x18, 0x1C, 0x38, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u0152', {{0, 0, 0x3E, 0x6C, 0x68, 0x7C, 0x68, 0x68, 0x6C, 0x3E, 0, 0}}},
    {U'\u0153', {{0, 0, 0, 0, 0x3C, 0x66, 0x7E, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'\u0165', {{0, 0x0C, 0x34, 0x30, 0x7C, 0x30, 0x30, 0x30, 0x36, 0x1C, 0, 0}}},
    {U'\u0192', {{0, 0, 0x0E, 0x18, 0x18, 0x3E, 0x18, 0x18, 0x18, 0x18, 0x30, 0}}},
    {U'\u2013', {{0, 0, 0, 0, 0, 0x7E, 0, 0, 0, 0, 0, 0}}},
    {U'\u2014', {{0, 0, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0}}},
    {U'\u2018', {{0, 0, 0x18, 0x30, 0x30, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u2019', {{0, 0, 0x18, 0x18, 0x30, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u201A', {{0, 0, 0, 0, 0, 0, 0, 0, 0x18, 0x18, 0x30, 0}}},
    {U'\u201B', {{0, 0, 0x18, 0x18, 0x0C, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u201C', {{0, 0, 0x36, 0x6C, 0x6C, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u201D', {{0, 0, 0x6C, 0x6C, 0xD8, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u201E', {{0, 0, 0, 0, 0, 0, 0, 0, 0x36, 0x36, 0x6C, 0}}},
    {U'\u201F', {{0, 0, 0x6C, 0x6C, 0x36, 0, 0, 0, 0, 0, 0, 0}}},
    {U'\u2022', {{0, 0, 0, 0, 0x18, 0x3C, 0x3C, 0x18, 0, 0, 0, 0}}},
    {U'\u2026', {{0, 0, 0, 0, 0, 0, 0, 0x00, 0xDB, 0xDB, 0, 0}}},
    {U'\u2039', {{0, 0, 0, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0, 0, 0, 0}}},
    {U'\u203A', {{0, 0, 0, 0x30, 0x18, 0x0C, 0x18, 0x30, 0, 0, 0, 0}}},
    {U'\u20AC', {{0, 0, 0x3C, 0x66, 0x7E, 0x60, 0x7E, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u2122', {{0, 0, 0xEE, 0x5A, 0x52, 0x52, 0, 0, 0, 0, 0, 0}}},
    {U'\u2190', {{0, 0, 0, 0x10, 0x20, 0x7E, 0x20, 0x10, 0, 0, 0, 0}}},
    {U'\u2191', {{0, 0, 0x18, 0x3C, 0x5A, 0x18, 0x18, 0x18, 0x18, 0, 0, 0}}},
    {U'\u2192', {{0, 0, 0, 0x08, 0x04, 0x7E, 0x04, 0x08, 0, 0, 0, 0}}},
    {U'\u2193', {{0, 0, 0x18, 0x18, 0x18, 0x18, 0x5A, 0x3C, 0x18, 0, 0, 0}}},
    {U'\u25A0', {{0, 0, 0, 0x7E, 0x7E, 0x7E, 0x7E, 0x7E, 0x7E, 0, 0, 0}}},
    {U'\u25A1', {{0, 0, 0, 0x7E, 0x42, 0x42, 0x42, 0x42, 0x7E, 0, 0, 0}}},
    {U'\u25B2', {{0, 0, 0, 0x18, 0x18, 0x3C, 0x3C, 0x7E, 0x7E, 0, 0, 0}}},
    {U'\u25B6', {{0, 0, 0x40, 0x60, 0x70, 0x78, 0x70, 0x60, 0x40, 0, 0, 0}}},
    {U'\u25BC', {{0, 0, 0, 0x7E, 0x7E, 0x3C, 0x3C, 0x18, 0x18, 0, 0, 0}}},
    {U'\u25C0', {{0, 0, 0x04, 0x0C, 0x1C, 0x3C, 0x1C, 0x0C, 0x04, 0, 0, 0}}},
    {U'\u25CB', {{0, 0, 0, 0x3C, 0x42, 0x42, 0x42, 0x42, 0x3C, 0, 0, 0}}},
    {U'\u25CF', {{0, 0, 0, 0x3C, 0x7E, 0x7E, 0x7E, 0x7E, 0x3C, 0, 0, 0}}},
    {U'\u2605', {{0, 0, 0x18, 0x18, 0xFF, 0x7E, 0x3C, 0x66, 0x42, 0, 0, 0}}},
    {U'\u2606', {{0, 0, 0x18, 0x24, 0xE7, 0x42, 0x24, 0x5A, 0x42, 0, 0, 0}}},
    {U'\u2660', {{0, 0, 0x18, 0x3C, 0x7E, 0xFF, 0xFF, 0x5A, 0x18, 0x3C, 0, 0}}},
    {U'\u2661', {{0, 0, 0, 0x6C, 0x92, 0x82, 0x44, 0x28, 0x10, 0, 0, 0}}},
    {U'\u2663', {{0, 0, 0x18, 0x3C, 0x3C, 0x5A, 0xFF, 0xDB, 0x18, 0x3C, 0, 0}}},
    {U'\u2665', {{0, 0, 0, 0x6C, 0xFE, 0xFE, 0x7C, 0x38, 0x10, 0, 0, 0}}},
    {U'\u2666', {{0, 0, 0x18, 0x3C, 0x7E, 0xFF, 0x7E, 0x3C, 0x18, 0, 0, 0}}},
    {U'\u266A', {{0, 0, 0x0C, 0x0A, 0x09, 0x08, 0x08, 0x38, 0x78, 0x30, 0, 0}}},
    {U'\u266B', {{0, 0, 0x0F, 0x09, 0x0F, 0x09, 0x09, 0x3B, 0x7F, 0x36, 0, 0}}},
    {U'\u3000', {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}, kMaxAdvance},
    {U'\u3001', {{0, 0, 0, 0, 0, 0, 0, 0x30, 0x18, 0x0C, 0, 0}}},
    {U'\u3002', {{0, 0, 0, 0, 0, 0, 0x18, 0x24, 0x24, 0x18, 0, 0}}},
    {U'\u300C', {{0, 0, 0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0, 0, 0, 0}}},
    {U'\u300D', {{0, 0, 0, 0, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0, 0}}},
    {U'\u30FB', {{0, 0, 0, 0, 0, 0x18, 0x18, 0, 0, 0, 0, 0}}},
    {U'\u30FC', {{0, 0, 0, 0, 0, 0x7E, 0, 0, 0, 0, 0, 0}}},
    {U'\uFF1F', {{0, 0, 0x3C, 0x66, 0x06, 0x0C, 0x18, 0x00, 0x18, 0x18, 0, 0}}},
}};

// Full Russian/Ukrainian/Belarusian/Bulgarian/Serbian/Macedonian Cyrillic block.
constexpr std::array<RawGlyphEntry, 89> kCyrillicGlyphs{{
    // Uppercase А-Я
    {U'\u0410', {{0, 0, 0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0411', {{0, 0, 0x7E, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u0412', {{0, 0, 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u0413', {{0, 0, 0x7E, 0x62, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0414', {{0, 0, 0x1E, 0x36, 0x36, 0x36, 0x36, 0x7E, 0x66, 0x66, 0x42, 0}}},
    {U'\u0415', {{0, 0, 0x7E, 0x62, 0x60, 0x78, 0x60, 0x60, 0x62, 0x7E, 0, 0}}},
    {U'\u0416', {{0, 0, 0x6B, 0x6B, 0x3E, 0x1C, 0x3E, 0x6B, 0x6B, 0x6B, 0, 0}}},
    {U'\u0417', {{0, 0, 0x3C, 0x66, 0x06, 0x1C, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u0418', {{0, 0, 0x66, 0x66, 0x6E, 0x7E, 0x76, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0419', {{0x18, 0x3C, 0x66, 0x66, 0x6E, 0x7E, 0x76, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u041A', {{0, 0, 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u041B', {{0, 0, 0x1E, 0x36, 0x36, 0x36, 0x36, 0x36, 0x66, 0x66, 0, 0}}},
    {U'\u041C', {{0, 0, 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x63, 0, 0}}},
    {U'\u041D', {{0, 0, 0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u041E', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u041F', {{0, 0, 0x7E, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0420', {{0, 0, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0421', {{0, 0, 0x3C, 0x66, 0x60, 0x60, 0x60, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u0422', {{0, 0, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u0423', {{0, 0, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u0424', {{0, 0, 0x18, 0x7E, 0xDB, 0xDB, 0xDB, 0x7E, 0x18, 0x18, 0, 0}}},
    {U'\u0425', {{0, 0, 0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0426', {{0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x7F, 0x03, 0, 0}}},
    {U'\u0427', {{0, 0, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x06, 0x06, 0, 0}}},
    {U'\u0428', {{0, 0, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x7F, 0, 0}}},
    {U'\u0429', {{0, 0, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x7F, 0x03, 0, 0}}},
    {U'\u042A', {{0, 0, 0x70, 0x30, 0x30, 0x3E, 0x33, 0x33, 0x33, 0x3E, 0, 0}}},
    {U'\u042B', {{0, 0, 0x63, 0x63, 0x63, 0x73, 0x6B, 0x6B, 0x6B, 0x73, 0, 0}}},
    {U'\u042C', {{0, 0, 0x60, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u042D', {{0, 0, 0x3C, 0x66, 0x06, 0x1E, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u042E', {{0, 0, 0x6C, 0x72, 0x62, 0x72, 0x62, 0x62, 0x72, 0x6C, 0, 0}}},
    {U'\u042F', {{0, 0, 0x3E, 0x66, 0x66, 0x3E, 0x1E, 0x36, 0x66, 0x66, 0, 0}}},
    // Lowercase а-я
    {U'\u0430', {{0, 0, 0, 0, 0x3C, 0x06, 0x3E, 0x66, 0x66, 0x3E, 0, 0}}},
    {U'\u0431', {{0, 0, 0x1C, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u0432', {{0, 0, 0, 0, 0x7C, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u0433', {{0, 0, 0, 0, 0x7E, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0434', {{0, 0, 0, 0, 0x1E, 0x36, 0x36, 0x36, 0x7E, 0x66, 0x42, 0}}},
    {U'\u0435', {{0, 0, 0, 0, 0x3C, 0x66, 0x7E, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u0436', {{0, 0, 0, 0, 0x6B, 0x3E, 0x1C, 0x3E, 0x6B, 0x6B, 0, 0}}},
    {U'\u0437', {{0, 0, 0, 0, 0x3C, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u0438', {{0, 0, 0, 0, 0x66, 0x6E, 0x7E, 0x76, 0x66, 0x66, 0, 0}}},
    {U'\u0439', {{0, 0, 0x3C, 0x00, 0x66, 0x6E, 0x7E, 0x76, 0x66, 0x66, 0, 0}}},
    {U'\u043A', {{0, 0, 0, 0, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u043B', {{0, 0, 0, 0, 0x1E, 0x36, 0x36, 0x36, 0x66, 0x66, 0, 0}}},
    {U'\u043C', {{0, 0, 0, 0, 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0, 0}}},
    {U'\u043D', {{0, 0, 0, 0, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u043E', {{0, 0, 0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u043F', {{0, 0, 0, 0, 0x7E, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0440', {{0, 0, 0, 0, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60}}},
    {U'\u0441', {{0, 0, 0, 0, 0x3C, 0x66, 0x60, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u0442', {{0, 0, 0, 0, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u0443', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x66, 0x3C}}},
    {U'\u0444', {{0, 0, 0x18, 0x18, 0x7E, 0xDB, 0xDB, 0x7E, 0x18, 0x18, 0x18, 0}}},
    {U'\u0445', {{0, 0, 0, 0, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0, 0}}},
    {U'\u0446', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x7F, 0x03, 0}}},
    {U'\u0447', {{0, 0, 0, 0, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x06, 0, 0}}},
    {U'\u0448', {{0, 0, 0, 0, 0x6B, 0x6B, 0x6B, 0x6B, 0x6B, 0x7F, 0, 0}}},
    {U'\u0449', {{0, 0, 0, 0, 0x6B, 0x6B, 0x6B, 0x6B, 0x7F, 0x03, 0, 0}}},
    {U'\u044A', {{0, 0, 0, 0, 0x70, 0x30, 0x3E, 0x33, 0x33, 0x3E, 0, 0}}},
    {U'\u044B', {{0, 0, 0, 0, 0x63, 0x63, 0x73, 0x6B, 0x6B, 0x73, 0, 0}}},
    {U'\u044C', {{0, 0, 0, 0, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u044D', {{0, 0, 0, 0, 0x3C, 0x06, 0x1E, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u044E', {{0, 0, 0, 0, 0x6C, 0x72, 0x62, 0x72, 0x72, 0x6C, 0, 0}}},
    {U'\u044F', {{0, 0, 0, 0, 0x3E, 0x66, 0x3E, 0x1E, 0x36, 0x66, 0, 0}}},
    // Extended Cyrillic: Ёё, Іі, Ґґ, ў, Serbian/Macedonian letters
    {U'\u0401', {{0x24, 0x00, 0x7E, 0x62, 0x60, 0x78, 0x60, 0x60, 0x62, 0x7E, 0, 0}}},
    {U'\u0402', {{0, 0, 0x7C, 0x30, 0x7C, 0x36, 0x36, 0x36, 0x36, 0x34, 0x08, 0}}},
    {U'\u0403', {{0x0C, 0x18, 0x7E, 0x62, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0405', {{0, 0, 0x3C, 0x66, 0x60, 0x3C, 0x06, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u0406', {{0, 0, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u0408', {{0, 0, 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38, 0, 0}}},
    {U'\u0409', {{0, 0, 0x3C, 0x6C, 0x6C, 0x6E, 0x6D, 0x6D, 0x6E, 0xC0, 0, 0}}},
    {U'\u040A', {{0, 0, 0x6C, 0x6C, 0x6C, 0x7E, 0x6D, 0x6D, 0x6D, 0x6E, 0, 0}}},
    {U'\u040B', {{0, 0, 0x7C, 0x30, 0x7C, 0x36, 0x36, 0x36, 0x36, 0x36, 0, 0}}},
    {U'\u040C', {{0x0C, 0x18, 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u040F', {{0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x7E, 0x18, 0x18, 0}}},
    {U'\u0451', {{0, 0, 0x24, 0x00, 0x3C, 0x66, 0x7E, 0x60, 0x66, 0x3C, 0, 0}}},
    {U'\u0452', {{0, 0, 0x60, 0xF0, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x0C, 0}}},
    {U'\u0453', {{0, 0x0C, 0x18, 0x00, 0x7E, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0455', {{0, 0, 0, 0, 0x3E, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0, 0}}},
    {U'\u0456', {{0, 0, 0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u0458', {{0, 0, 0x0C, 0x00, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38}}},
    {U'\u0459', {{0, 0, 0, 0, 0x3C, 0x6C, 0x6E, 0x6D, 0x6D, 0xCE, 0, 0}}},
    {U'\u045A', {{0, 0, 0, 0, 0x6C, 0x6C, 0x7E, 0x6D, 0x6D, 0x6E, 0, 0}}},
    {U'\u045B', {{0, 0, 0x60, 0xF0, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u045C', {{0, 0x0C, 0x18, 0x00, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u045E', {{0, 0x24, 0x18, 0x00, 0x66, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x66, 0x3C}}},
    {U'\u045F', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x66, 0x7E, 0x18, 0x18}}},
    {U'\u0490', {{0, 0x06, 0x7E, 0x62, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0491', {{0, 0, 0, 0x06, 0x7E, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
}};

constexpr std::array<RawGlyphEntry, 49> kGreekGlyphs{{
    {U'\u0391', {{0, 0, 0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0392', {{0, 0, 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0, 0}}},
    {U'\u0393', {{0, 0, 0x7E, 0x62, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u0394', {{0, 0, 0x18, 0x18, 0x3C, 0x3C, 0x66, 0x66, 0x66, 0x7E, 0, 0}}},
    {U'\u0395', {{0, 0, 0x7E, 0x62, 0x60, 0x78, 0x60, 0x60, 0x62, 0x7E, 0, 0}}},
    {U'\u0396', {{0, 0, 0x7E, 0x66, 0x0C, 0x18, 0x30, 0x62, 0x66, 0x7E, 0, 0}}},
    {U'\u0397', {{0, 0, 0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u0398', {{0, 0, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u0399', {{0, 0, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u039A', {{0, 0, 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u039B', {{0, 0, 0x18, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u039C', {{0, 0, 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x63, 0, 0}}},
    {U'\u039D', {{0, 0, 0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u039E', {{0, 0, 0x7E, 0x00, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x7E, 0, 0}}},
    {U'\u039F', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u03A0', {{0, 0, 0x7E, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u03A1', {{0, 0, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0, 0}}},
    {U'\u03A3', {{0, 0, 0x7E, 0x60, 0x30, 0x18, 0x30, 0x60, 0x62, 0x7E, 0, 0}}},
    {U'\u03A4', {{0, 0, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u03A5', {{0, 0, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x18, 0, 0}}},
    {U'\u03A6', {{0, 0, 0x18, 0x7E, 0xDB, 0xDB, 0xDB, 0x7E, 0x18, 0x18, 0, 0}}},
    {U'\u03A7', {{0, 0, 0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x66, 0, 0}}},
    {U'\u03A8', {{0, 0, 0x5A, 0x5A, 0x5A, 0x5A, 0x3C, 0x18, 0x18, 0x3C, 0, 0}}},
    {U'\u03A9', {{0, 0, 0x3C, 0x66, 0x66, 0x66, 0x3C, 0x24, 0x66, 0x66, 0, 0}}},
    {U'\u03B1', {{0, 0, 0, 0, 0x3A, 0x6C, 0x6C, 0x6C, 0x6C, 0x3A, 0, 0}}},
    {U'\u03B2', {{0, 0, 0x38, 0x6C, 0x6C, 0x78, 0x6C, 0x6C, 0x78, 0x60, 0x60, 0}}},
    {U'\u03B3', {{0, 0, 0, 0, 0x66, 0x66, 0x3C, 0x3C, 0x18, 0x18, 0x18, 0}}},
    {U'\u03B4', {{0, 0, 0x3C, 0x60, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u03B5', {{0, 0, 0, 0, 0x3C, 0x60, 0x38, 0x60, 0x60, 0x3C, 0, 0}}},
    {U'\u03B6', {{0, 0, 0x3C, 0x18, 0x30, 0x60, 0x60, 0x3C, 0x06, 0x1C, 0, 0}}},
    {U'\u03B7', {{0, 0, 0, 0, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x06, 0x06, 0}}},
    {U'\u03B8', {{0, 0, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u03B9', {{0, 0, 0, 0, 0x30, 0x18, 0x18, 0x18, 0x18, 0x0C, 0, 0}}},
    {U'\u03BA', {{0, 0, 0, 0, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x66, 0, 0}}},
    {U'\u03BB', {{0, 0, 0x60, 0x30, 0x38, 0x18, 0x3C, 0x34, 0x66, 0x66, 0, 0}}},
    {U'\u03BC', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x7E, 0x60, 0x60, 0}}},
    {U'\u03BD', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x3C, 0x3C, 0x18, 0, 0}}},
    {U'\u03BE', {{0, 0, 0x3C, 0x60, 0x3C, 0x60, 0x60, 0x3C, 0x06, 0x1C, 0, 0}}},
    {U'\u03BF', {{0, 0, 0, 0, 0x3C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u03C0', {{0, 0, 0, 0, 0x7E, 0x6C, 0x6C, 0x6C, 0x6C, 0x6C, 0, 0}}},
    {U'\u03C1', {{0, 0, 0, 0, 0x3C, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0}}},
    {U'\u03C2', {{0, 0, 0, 0, 0x3C, 0x60, 0x60, 0x3C, 0x0C, 0x38, 0, 0}}},
    {U'\u03C3', {{0, 0, 0, 0, 0x3E, 0x66, 0x66, 0x66, 0x66, 0x3C, 0, 0}}},
    {U'\u03C4', {{0, 0, 0, 0, 0x7E, 0x18, 0x18, 0x18, 0x18, 0x0C, 0, 0}}},
    {U'\u03C5', {{0, 0, 0, 0, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0, 0}}},
    {U'\u03C6', {{0, 0, 0, 0, 0x18, 0x7E, 0xDB, 0xDB, 0x7E, 0x18, 0x18, 0}}},
    {U'\u03C7', {{0, 0, 0, 0, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0, 0}}},
    {U'\u03C8', {{0, 0, 0, 0, 0x5A, 0x5A, 0x5A, 0x3C, 0x18, 0x18, 0, 0}}},
    {U'\u03C9', {{0, 0, 0, 0, 0x66, 0x66, 0x6B, 0x6B, 0x6B, 0x36, 0, 0}}},
}};

struct DiacriticPattern
{
    Diacritic mark;
    bool bottom;
    std::uint8_t row0;
    std::uint8_t row1;
};

constexpr std::array<DiacriticPattern, 18> kDiacriticPatterns{{
    {Diacritic::Acute, false, 0x0C, 0x18},
    {Diacritic::Grave, false, 0x30, 0x18},
    {Diacritic::Circumflex, false, 0x18, 0x24},
    {Diacritic::Tilde, false, 0x32, 0x4C},
    {Diacritic::Diaeresis, false, 0x24, 0x00},
    {Diacritic::Ring, false, 0x18, 0x18},
    {Diacritic::Caron, false, 0x24, 0x18},
    {Diacritic::Macron, false, 0x3C, 0x00},
    {Diacritic::Breve, false, 0x24, 0x18},
    {Diacritic::DotAbove, false, 0x18, 0x00},
    {Diacritic::DoubleAcute, false, 0x14, 0x28},
    {Diacritic::Cedilla, true, 0x18, 0x30},
    {Diacritic::Ogonek, true, 0x0C, 0x06},
    {Diacritic::CommaBelow, true, 0x18, 0x10},
    {Diacritic::HookAbove, false, 0x1C, 0x08},
    {Diacritic::DotBelow, true, 0x18, 0x00},
    {Diacritic::Horn, false, 0x03, 0x02},
    {Diacritic::Stroke, false, 0x00, 0x00},
}};

bool ApplySpecialDiacritic(GlyphRows& rows, Diacritic mark, bool uppercase) noexcept
{
    if (mark == Diacritic::None)
    {
        return true;
    }
    if (mark == Diacritic::Stroke)
    {
        constexpr std::size_t kUpperStrokeRow = 5U;
        constexpr std::size_t kLowerStrokeRow = 4U;
        constexpr std::uint8_t kStrokeMask = 0x7EU;
        rows[uppercase ? kUpperStrokeRow : kLowerStrokeRow] |= kStrokeMask;
        return true;
    }
    if (mark == Diacritic::Horn)
    {
        constexpr std::size_t kUpperHornRow0 = 2U;
        constexpr std::size_t kLowerHornRow0 = 3U;
        constexpr std::uint8_t kHornBits0 = 0x03U;
        constexpr std::uint8_t kHornBits1 = 0x02U;
        const std::size_t base = uppercase ? kUpperHornRow0 : kLowerHornRow0;
        rows[base] |= kHornBits0;
        rows[base + 1U] |= kHornBits1;
        return true;
    }
    return false;
}

void ApplyDiacritic(GlyphRows& rows, Diacritic mark, bool uppercase) noexcept
{
    if (ApplySpecialDiacritic(rows, mark, uppercase))
    {
        return;
    }
    const std::span patterns(kDiacriticPatterns);
    const auto it = std::ranges::find(patterns, mark, &DiacriticPattern::mark);
    if (it == patterns.end())
    {
        return;
    }
    constexpr std::size_t kBottomRow0 = 10U;
    const std::size_t top_row = uppercase ? 0U : 1U;
    const std::size_t r0 = it->bottom ? kBottomRow0 : top_row;
    rows[r0] |= B(it->row0);
    rows[r0 + 1U] |= B(it->row1);
}

// Covers Latin-1 Supplement (FR, ES, PT, DE, IT, Nordic), Latin Extended-A/B
// (PL, CS, SK, HU, RO, TR, Baltic, Vietnamese), and Ukrainian/Belarusian Cyrillic composites.
constexpr std::array<CompositeEntry, 154> kCompositeGlyphs{{
    // Latin-1 uppercase
    {U'\u00C0', U'A', Diacritic::Grave, true},
    {U'\u00C1', U'A', Diacritic::Acute, true},
    {U'\u00C2', U'A', Diacritic::Circumflex, true},
    {U'\u00C3', U'A', Diacritic::Tilde, true},
    {U'\u00C4', U'A', Diacritic::Diaeresis, true},
    {U'\u00C5', U'A', Diacritic::Ring, true},
    {U'\u00C7', U'C', Diacritic::Cedilla, true},
    {U'\u00C8', U'E', Diacritic::Grave, true},
    {U'\u00C9', U'E', Diacritic::Acute, true},
    {U'\u00CA', U'E', Diacritic::Circumflex, true},
    {U'\u00CB', U'E', Diacritic::Diaeresis, true},
    {U'\u00CC', U'I', Diacritic::Grave, true},
    {U'\u00CD', U'I', Diacritic::Acute, true},
    {U'\u00CE', U'I', Diacritic::Circumflex, true},
    {U'\u00CF', U'I', Diacritic::Diaeresis, true},
    {U'\u00D1', U'N', Diacritic::Tilde, true},
    {U'\u00D2', U'O', Diacritic::Grave, true},
    {U'\u00D3', U'O', Diacritic::Acute, true},
    {U'\u00D4', U'O', Diacritic::Circumflex, true},
    {U'\u00D5', U'O', Diacritic::Tilde, true},
    {U'\u00D6', U'O', Diacritic::Diaeresis, true},
    {U'\u00D9', U'U', Diacritic::Grave, true},
    {U'\u00DA', U'U', Diacritic::Acute, true},
    {U'\u00DB', U'U', Diacritic::Circumflex, true},
    {U'\u00DC', U'U', Diacritic::Diaeresis, true},
    {U'\u00DD', U'Y', Diacritic::Acute, true},
    // Latin-1 lowercase
    {U'\u00E0', U'a', Diacritic::Grave, false},
    {U'\u00E1', U'a', Diacritic::Acute, false},
    {U'\u00E2', U'a', Diacritic::Circumflex, false},
    {U'\u00E3', U'a', Diacritic::Tilde, false},
    {U'\u00E4', U'a', Diacritic::Diaeresis, false},
    {U'\u00E5', U'a', Diacritic::Ring, false},
    {U'\u00E7', U'c', Diacritic::Cedilla, false},
    {U'\u00E8', U'e', Diacritic::Grave, false},
    {U'\u00E9', U'e', Diacritic::Acute, false},
    {U'\u00EA', U'e', Diacritic::Circumflex, false},
    {U'\u00EB', U'e', Diacritic::Diaeresis, false},
    {U'\u00EC', U'\u0131', Diacritic::Grave, false},
    {U'\u00ED', U'\u0131', Diacritic::Acute, false},
    {U'\u00EE', U'\u0131', Diacritic::Circumflex, false},
    {U'\u00EF', U'\u0131', Diacritic::Diaeresis, false},
    {U'\u00F1', U'n', Diacritic::Tilde, false},
    {U'\u00F2', U'o', Diacritic::Grave, false},
    {U'\u00F3', U'o', Diacritic::Acute, false},
    {U'\u00F4', U'o', Diacritic::Circumflex, false},
    {U'\u00F5', U'o', Diacritic::Tilde, false},
    {U'\u00F6', U'o', Diacritic::Diaeresis, false},
    {U'\u00F9', U'u', Diacritic::Grave, false},
    {U'\u00FA', U'u', Diacritic::Acute, false},
    {U'\u00FB', U'u', Diacritic::Circumflex, false},
    {U'\u00FC', U'u', Diacritic::Diaeresis, false},
    {U'\u00FD', U'y', Diacritic::Acute, false},
    {U'\u00FF', U'y', Diacritic::Diaeresis, false},
    // Latin Extended-A: Polish, Czech, Slovak, Hungarian, Romanian, Turkish, Baltic
    {U'\u0100', U'A', Diacritic::Macron, true},
    {U'\u0101', U'a', Diacritic::Macron, false},
    {U'\u0102', U'A', Diacritic::Breve, true},
    {U'\u0103', U'a', Diacritic::Breve, false},
    {U'\u0104', U'A', Diacritic::Ogonek, true},
    {U'\u0105', U'a', Diacritic::Ogonek, false},
    {U'\u0106', U'C', Diacritic::Acute, true},
    {U'\u0107', U'c', Diacritic::Acute, false},
    {U'\u010C', U'C', Diacritic::Caron, true},
    {U'\u010D', U'c', Diacritic::Caron, false},
    {U'\u010E', U'D', Diacritic::Caron, true},
    {U'\u0118', U'E', Diacritic::Ogonek, true},
    {U'\u0119', U'e', Diacritic::Ogonek, false},
    {U'\u011A', U'E', Diacritic::Caron, true},
    {U'\u011B', U'e', Diacritic::Caron, false},
    {U'\u011E', U'G', Diacritic::Breve, true},
    {U'\u011F', U'g', Diacritic::Breve, false},
    {U'\u0130', U'I', Diacritic::DotAbove, true},
    {U'\u0143', U'N', Diacritic::Acute, true},
    {U'\u0144', U'n', Diacritic::Acute, false},
    {U'\u0147', U'N', Diacritic::Caron, true},
    {U'\u0148', U'n', Diacritic::Caron, false},
    {U'\u0150', U'O', Diacritic::DoubleAcute, true},
    {U'\u0151', U'o', Diacritic::DoubleAcute, false},
    {U'\u0158', U'R', Diacritic::Caron, true},
    {U'\u0159', U'r', Diacritic::Caron, false},
    {U'\u015A', U'S', Diacritic::Acute, true},
    {U'\u015B', U's', Diacritic::Acute, false},
    {U'\u015E', U'S', Diacritic::Cedilla, true},
    {U'\u015F', U's', Diacritic::Cedilla, false},
    {U'\u0160', U'S', Diacritic::Caron, true},
    {U'\u0161', U's', Diacritic::Caron, false},
    {U'\u0162', U'T', Diacritic::Cedilla, true},
    {U'\u0163', U't', Diacritic::Cedilla, false},
    {U'\u0164', U'T', Diacritic::Caron, true},
    {U'\u016E', U'U', Diacritic::Ring, true},
    {U'\u016F', U'u', Diacritic::Ring, false},
    {U'\u0170', U'U', Diacritic::DoubleAcute, true},
    {U'\u0171', U'u', Diacritic::DoubleAcute, false},
    {U'\u0178', U'Y', Diacritic::Diaeresis, true},
    {U'\u0179', U'Z', Diacritic::Acute, true},
    {U'\u017A', U'z', Diacritic::Acute, false},
    {U'\u017B', U'Z', Diacritic::DotAbove, true},
    {U'\u017C', U'z', Diacritic::DotAbove, false},
    {U'\u017D', U'Z', Diacritic::Caron, true},
    {U'\u017E', U'z', Diacritic::Caron, false},
    {U'\u0218', U'S', Diacritic::CommaBelow, true},
    {U'\u0219', U's', Diacritic::CommaBelow, false},
    {U'\u021A', U'T', Diacritic::CommaBelow, true},
    {U'\u021B', U't', Diacritic::CommaBelow, false},
    {U'\u0407', U'I', Diacritic::Diaeresis, true},
    {U'\u0457', U'\u0131', Diacritic::Diaeresis, false},
    {U'\u0404', U'\u0421', Diacritic::None, true},
    {U'\u0454', U'\u0441', Diacritic::None, false},
    {U'\u040E', U'\u0423', Diacritic::Breve, true},
    // Additional Latin Ext-A (SK, HR, MT, LV) & Vietnamese Latin Ext-B/Additional
    {U'\u0126', U'H', Diacritic::Stroke, true},
    {U'\u0127', U'h', Diacritic::Stroke, false},
    {U'\u0139', U'L', Diacritic::Acute, true},
    {U'\u013A', U'l', Diacritic::Acute, false},
    {U'\u013D', U'L', Diacritic::Caron, true},
    {U'\u013E', U'l', Diacritic::Caron, false},
    {U'\u0154', U'R', Diacritic::Acute, true},
    {U'\u0155', U'r', Diacritic::Acute, false},
    {U'\u0156', U'R', Diacritic::CommaBelow, true},
    {U'\u0157', U'r', Diacritic::CommaBelow, false},
    {U'\u0166', U'T', Diacritic::Stroke, true},
    {U'\u0167', U't', Diacritic::Stroke, false},
    {U'\u01A0', U'O', Diacritic::Horn, true},
    {U'\u01A1', U'o', Diacritic::Horn, false},
    {U'\u01AF', U'U', Diacritic::Horn, true},
    {U'\u01B0', U'u', Diacritic::Horn, false},
    {U'\u1EA0', U'A', Diacritic::DotBelow, true},
    {U'\u1EA1', U'a', Diacritic::DotBelow, false},
    {U'\u1EA2', U'A', Diacritic::HookAbove, true},
    {U'\u1EA3', U'a', Diacritic::HookAbove, false},
    {U'\u1EB8', U'E', Diacritic::DotBelow, true},
    {U'\u1EB9', U'e', Diacritic::DotBelow, false},
    {U'\u1EBA', U'E', Diacritic::HookAbove, true},
    {U'\u1EBB', U'e', Diacritic::HookAbove, false},
    {U'\u1EBC', U'E', Diacritic::Tilde, true},
    {U'\u1EBD', U'e', Diacritic::Tilde, false},
    {U'\u1EC8', U'I', Diacritic::HookAbove, true},
    {U'\u1EC9', U'\u0131', Diacritic::HookAbove, false},
    {U'\u1ECA', U'I', Diacritic::DotBelow, true},
    {U'\u1ECB', U'i', Diacritic::DotBelow, false},
    {U'\u1ECC', U'O', Diacritic::DotBelow, true},
    {U'\u1ECD', U'o', Diacritic::DotBelow, false},
    {U'\u1ECE', U'O', Diacritic::HookAbove, true},
    {U'\u1ECF', U'o', Diacritic::HookAbove, false},
    {U'\u1EE4', U'U', Diacritic::DotBelow, true},
    {U'\u1EE5', U'u', Diacritic::DotBelow, false},
    {U'\u1EE6', U'U', Diacritic::HookAbove, true},
    {U'\u1EE7', U'u', Diacritic::HookAbove, false},
    {U'\u1EF2', U'Y', Diacritic::Grave, true},
    {U'\u1EF3', U'y', Diacritic::Grave, false},
    {U'\u1EF4', U'Y', Diacritic::DotBelow, true},
    {U'\u1EF5', U'y', Diacritic::DotBelow, false},
    {U'\u1EF6', U'Y', Diacritic::HookAbove, true},
    {U'\u1EF7', U'y', Diacritic::HookAbove, false},
    {U'\u1EF8', U'Y', Diacritic::Tilde, true},
    {U'\u1EF9', U'y', Diacritic::Tilde, false},
}};

constexpr std::uint8_t kCyrillicIeBarMask = 0x78U;
constexpr Color4 kGameTextShadowColor{0.063F, 0.071F, 0.110F, 0.92F};

struct FontTable
{
    std::array<GamePixelGlyph, kAsciiEnd - kAsciiStart + 1> ascii{};
    ankerl::unordered_dense::map<char32_t, GamePixelGlyph> extended;

    void AddRawGlyphs(std::span<const RawGlyphEntry> entries)
    {
        for (const auto& entry : entries)
        {
            extended.emplace(entry.cp,
                             BuildMeasuredGlyph(entry.cp, entry.rows, entry.fixed_advance));
        }
    }

    [[nodiscard]] const GamePixelGlyph* FindBase(char32_t base) const noexcept
    {
        if (base >= kAsciiStart && base <= kAsciiEnd)
        {
            return &ascii[static_cast<std::size_t>(base - kAsciiStart)];
        }
        const auto it = extended.find(base);
        return it == extended.end() ? nullptr : &it->second;
    }

    void ApplyCompositeGlyph(const CompositeEntry& comp)
    {
        const GamePixelGlyph* base_glyph = FindBase(comp.base);
        if (base_glyph == nullptr)
        {
            return;
        }
        GlyphRows rows = base_glyph->rows;
        if (comp.cp == U'\u0404' || comp.cp == U'\u0454')
        {
            constexpr std::size_t kUpperIeBarRow = 5U;
            constexpr std::size_t kLowerIeBarRow = 6U;
            rows[comp.uppercase ? kUpperIeBarRow : kLowerIeBarRow] |= kCyrillicIeBarMask;
        }
        else
        {
            ApplyDiacritic(rows, comp.mark, comp.uppercase);
            ApplyDiacritic(rows, comp.mark2, comp.uppercase);
        }
        GamePixelGlyph glyph = BuildMeasuredGlyph(comp.cp, rows);
        glyph.advance = base_glyph->advance;
        glyph.bearing_x = base_glyph->bearing_x;
        extended.emplace(comp.cp, glyph);
    }

    FontTable()
    {
        for (const auto& entry : kAsciiGlyphs)
        {
            const auto idx = static_cast<std::size_t>(entry.cp - kAsciiStart);
            ascii[idx] = BuildMeasuredGlyph(entry.cp, entry.rows, entry.fixed_advance);
        }
        AddRawGlyphs(kSpecialGlyphs);
        AddRawGlyphs(kCyrillicGlyphs);
        AddRawGlyphs(kGreekGlyphs);
        for (const auto& comp : kCompositeGlyphs)
        {
            ApplyCompositeGlyph(comp);
        }
    }
};

const FontTable& Table()
{
    static const FontTable s_table;
    return s_table;
}

// BOF3 PS1 UI_TEXT_* palette colors (index = palette & 0x7).
constexpr std::array<Color4, kGameTextPaletteCount> kGameTextPalettes{{
    {0.965F, 0.953F, 0.910F, 1.0F}, // 0: UI_TEXT_NORMAL (warm ivory)
    {0.620F, 0.720F, 1.000F, 1.0F}, // 1: UI_TEXT_STATUS (violet-blue)
    {1.000F, 0.420F, 0.360F, 1.0F}, // 2: UI_TEXT_HIGHLIGHT / STRING_COLOR_RED
    {0.420F, 0.840F, 1.000F, 1.0F}, // 3: UI_TEXT_ACCENT / STRING_COLOR_BLUE
    {1.000F, 0.880F, 0.400F, 1.0F}, // 4: UI_TEXT_CAUTION (warm gold)
    {0.950F, 0.550F, 0.840F, 1.0F}, // 5: UI_TEXT_SQUARE (magenta rose)
    {0.420F, 0.910F, 0.550F, 1.0F}, // 6: UI_TEXT_TRIANGLE (emerald green)
    {0.550F, 0.575F, 0.620F, 1.0F}, // 7: UI_TEXT_DIM (muted slate)
}};

} // namespace

const GamePixelGlyph* LookupGamePixelGlyph(char32_t cp) noexcept
{
    const FontTable& table = Table();
    if (cp >= kAsciiStart && cp <= kAsciiEnd)
    {
        return &table.ascii[static_cast<std::size_t>(cp - kAsciiStart)];
    }
    const auto it = table.extended.find(cp);
    return it == table.extended.end() ? nullptr : &it->second;
}

namespace
{
template <typename SampleFn>
void WriteScale2xCell(UpscaledGlyphMask& out, int x, int y, SampleFn&& sample) noexcept
{
    const bool e = sample(x, y);
    const bool a = sample(x, y - 1);
    const bool b = sample(x + 1, y);
    const bool c = sample(x - 1, y);
    const bool d = sample(x, y + 1);
    bool e0 = e;
    bool e1 = e;
    bool e2 = e;
    bool e3 = e;
    if (c != b && a != d)
    {
        e0 = c == a ? a : e;
        e1 = a == b ? b : e;
        e2 = c == d ? c : e;
        e3 = d == b ? b : e;
    }
    constexpr std::uint32_t kMsb = 0x80000000U;
    auto set_pixel = [&out](int px, int py, bool on) noexcept
    {
        if (on)
        {
            out.rows[static_cast<std::size_t>(py)] |= kMsb >> static_cast<unsigned>(px);
        }
    };
    const int ox = x * kGameHQScale;
    const int oy = y * kGameHQScale;
    set_pixel(ox, oy, e0);
    set_pixel(ox + 1, oy, e1);
    set_pixel(ox, oy + 1, e2);
    set_pixel(ox + 1, oy + 1, e3);
}

template <typename SampleFn>
[[nodiscard]] UpscaledGlyphMask Scale2xGlyph(int src_w, int src_h, int bearing_x, int advance,
                                             SampleFn&& sample) noexcept
{
    UpscaledGlyphMask out{};
    const int clamped_w = std::clamp(src_w, 0, kGameHQGlyphMaxWidth / kGameHQScale);
    const int clamped_h = std::clamp(src_h, 0, kGameHQGlyphMaxHeight / kGameHQScale);
    out.width = clamped_w * kGameHQScale;
    out.height = clamped_h * kGameHQScale;
    out.bearing_x = bearing_x * kGameHQScale;
    out.advance = advance * kGameHQScale;
    for (int y = 0; y < clamped_h; ++y)
    {
        for (int x = 0; x < clamped_w; ++x)
        {
            WriteScale2xCell(out, x, y, sample);
        }
    }
    return out;
}
} // namespace

UpscaledGlyphMask UpscaleGameGlyph2x(const GamePixelGlyph& glyph) noexcept
{
    constexpr std::uint8_t kHighBit = 0x80U;
    const int src_w = std::clamp(glyph.width, 0, kGamePixelGlyphWidth);
    auto sample = [&glyph, src_w](int x, int y) noexcept -> bool
    {
        if (x < 0 || x >= src_w || x >= kGamePixelGlyphWidth || y < 0 || y >= kGamePixelGlyphHeight)
        {
            return false;
        }
        return (glyph.rows[static_cast<std::size_t>(y)] & (kHighBit >> static_cast<unsigned>(x))) !=
               0U;
    };
    return Scale2xGlyph(src_w, kGamePixelGlyphHeight, glyph.bearing_x, glyph.advance, sample);
}

UpscaledGlyphMask UpscaleBitmapGlyph2x(std::span<const std::uint16_t> rows, int width,
                                       int bearing_x, int advance) noexcept
{
    const int src_w = std::clamp(width, 0, kGameHQGlyphMaxWidth / kGameHQScale);
    const int src_h = std::min(static_cast<int>(rows.size()), kGameHQGlyphMaxHeight / kGameHQScale);
    const int effective_advance = advance > 0 ? advance : src_w;
    auto sample = [rows, src_w, src_h](int x, int y) noexcept -> bool
    {
        if (x < 0 || x >= src_w || y < 0 || y >= src_h)
        {
            return false;
        }
        const auto shift = static_cast<unsigned>(src_w - 1 - x);
        return (rows[static_cast<std::size_t>(y)] & (1U << shift)) != 0U;
    };
    return Scale2xGlyph(src_w, src_h, bearing_x, effective_advance, sample);
}

Color4 GameTextPaletteColor(int palette_index) noexcept
{
    constexpr int kPaletteMask = 0x7;
    return kGameTextPalettes[static_cast<std::size_t>(palette_index & kPaletteMask)];
}

Color4 GameTextShadowColor() noexcept
{
    return kGameTextShadowColor;
}

} // namespace ui
