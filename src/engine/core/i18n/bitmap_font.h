#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace core::i18n
{

inline constexpr std::size_t kMaxFontBytes = 8UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxGlyphs = 120000U;

struct BitmapGlyph
{
    static constexpr std::size_t kHeight = 16U;
    std::array<std::uint16_t, kHeight> rows{};
    int width = 0;

    [[nodiscard]] bool operator==(const BitmapGlyph& other) const noexcept = default;
};

class BitmapFont
{
public:
    static constexpr std::size_t kAsciiCount = 128U;

    [[nodiscard]] bool LoadHex(std::string_view data);
    [[nodiscard]] const BitmapGlyph* Find(char32_t cp) const noexcept;

    [[nodiscard]] bool Empty() const noexcept { return m_glyph_count == 0U; }

    [[nodiscard]] std::size_t GlyphCount() const noexcept { return m_glyph_count; }

    [[nodiscard]] bool operator==(const BitmapFont& other) const noexcept = default;

private:
    std::array<BitmapGlyph, kAsciiCount> m_ascii_glyphs{};
    std::vector<std::pair<char32_t, BitmapGlyph>> m_extra_glyphs;
    std::size_t m_glyph_count = 0U;
};

} // namespace core::i18n
