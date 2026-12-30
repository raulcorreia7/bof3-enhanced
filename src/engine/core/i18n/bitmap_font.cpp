#include "engine/core/i18n/bitmap_font.h"

#include "engine/core/i18n/catalog.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace core::i18n
{
namespace
{

constexpr std::size_t kMinHexCodepointDigits = 4U;
constexpr std::size_t kMaxHexCodepointDigits = 6U;
constexpr int kHexRadix = 16;
constexpr int kBitsPerHexDigit = 4;

template <typename UInt> bool ParseHex(std::string_view text, UInt& out) noexcept
{
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, out, kHexRadix);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool ParseGlyph(std::string_view line, char32_t& cp, BitmapGlyph& glyph) noexcept
{
    const auto divider = line.find(':');
    if (divider < kMinHexCodepointDigits || divider > kMaxHexCodepointDigits)
    {
        return false;
    }
    std::uint32_t scalar = 0U;
    if (!ParseHex(line.substr(0U, divider), scalar) || !IsUnicodeScalar(scalar))
    {
        return false;
    }
    const std::string_view pixels = line.substr(divider + 1U);
    constexpr std::size_t kNarrowRowDigits = 2U;
    constexpr std::size_t kWideRowDigits = 4U;
    if (pixels.size() != BitmapGlyph::kHeight * kNarrowRowDigits &&
        pixels.size() != BitmapGlyph::kHeight * kWideRowDigits)
    {
        return false;
    }
    const std::size_t row_digits = pixels.size() / BitmapGlyph::kHeight;
    for (std::size_t row = 0U; row < glyph.rows.size(); ++row)
    {
        if (!ParseHex(pixels.substr(row * row_digits, row_digits), glyph.rows[row]))
        {
            return false;
        }
    }
    glyph.width = static_cast<int>(row_digits) * kBitsPerHexDigit;
    cp = static_cast<char32_t>(scalar);
    return true;
}

} // namespace

bool BitmapFont::LoadHex(std::string_view data)
{
    if (data.size() > kMaxFontBytes)
    {
        return false;
    }
    std::array<BitmapGlyph, kAsciiCount> ascii_glyphs{};
    std::vector<std::pair<char32_t, BitmapGlyph>> extra_glyphs;
    std::size_t glyph_count = 0U;
    while (!data.empty())
    {
        const auto newline = data.find('\n');
        auto line = data.substr(0U, newline);
        data.remove_prefix(newline == std::string_view::npos ? data.size() : newline + 1U);
        if (line.ends_with('\r'))
        {
            line.remove_suffix(1U);
        }
        if (line.empty() || line.starts_with('#'))
        {
            continue;
        }
        char32_t cp = U'\0';
        BitmapGlyph glyph;
        if (glyph_count >= kMaxGlyphs || !ParseGlyph(line, cp, glyph))
        {
            return false;
        }
        if (cp < kAsciiCount)
        {
            if (ascii_glyphs[cp].width != 0)
            {
                return false;
            }
            ascii_glyphs[cp] = glyph;
        }
        else
        {
            extra_glyphs.emplace_back(cp, glyph);
        }
        ++glyph_count;
    }
    std::ranges::sort(extra_glyphs, {}, &std::pair<char32_t, BitmapGlyph>::first);
    if (std::ranges::adjacent_find(extra_glyphs, {}, &std::pair<char32_t, BitmapGlyph>::first) !=
        extra_glyphs.end())
    {
        return false;
    }
    m_ascii_glyphs = ascii_glyphs;
    m_extra_glyphs = std::move(extra_glyphs);
    m_glyph_count = glyph_count;
    return true;
}

const BitmapGlyph* BitmapFont::Find(char32_t cp) const noexcept
{
    if (cp < kAsciiCount)
    {
        return m_ascii_glyphs[cp].width != 0 ? &m_ascii_glyphs[cp] : nullptr;
    }
    const auto found =
        std::ranges::lower_bound(m_extra_glyphs, cp, {}, &std::pair<char32_t, BitmapGlyph>::first);
    return (found != m_extra_glyphs.end() && found->first == cp) ? &found->second : nullptr;
}

} // namespace core::i18n
