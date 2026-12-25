#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace core
{

[[nodiscard]] std::string_view TrimAscii(std::string_view text) noexcept;
[[nodiscard]] std::string LowerAscii(std::string_view text);
[[nodiscard]] std::string UpperAscii(std::string_view text);
[[nodiscard]] bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool StartsWithIgnoreCaseAscii(std::string_view text,
                                             std::string_view prefix) noexcept;
[[nodiscard]] std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter,
                                                         bool skip_empty = true);
[[nodiscard]] std::string HexEncode(std::span<const std::uint8_t> bytes, bool uppercase = false);
[[nodiscard]] bool IsHexDigest(std::string_view text, std::size_t expected_len,
                               bool allow_upper = true) noexcept;
[[nodiscard]] std::optional<std::vector<std::uint8_t>> HexDecode(std::string_view hex);
void AppendUTF8(std::string& out, char32_t codepoint);

namespace detail
{
[[nodiscard]] inline bool DecodeJSONEscape(std::string_view text, std::size_t& pos,
                                           std::string& out)
{
    constexpr std::size_t kUnicodeDigits = 4U;
    constexpr int kHexBase = 16;
    constexpr std::uint32_t kSurrogateMin = 0xD800U;
    constexpr std::uint32_t kSurrogateMax = 0xDFFFU;
    if (pos >= text.size())
    {
        return false;
    }
    const char esc = text[pos++];
    switch (esc)
    {
    case '"':
    case '\\':
    case '/':
        out.push_back(esc);
        return true;
    case 'b':
        out.push_back('\b');
        return true;
    case 'f':
        out.push_back('\f');
        return true;
    case 'n':
        out.push_back('\n');
        return true;
    case 'r':
        out.push_back('\r');
        return true;
    case 't':
        out.push_back('\t');
        return true;
    case 'u':
    {
        if (pos + kUnicodeDigits > text.size())
        {
            return false;
        }
        std::uint32_t code = 0U;
        const auto [ptr, ec] =
            std::from_chars(text.data() + pos, text.data() + pos + kUnicodeDigits, code, kHexBase);
        if (ec != std::errc{} || ptr != text.data() + pos + kUnicodeDigits ||
            (code >= kSurrogateMin && code <= kSurrogateMax))
        {
            return false;
        }
        pos += kUnicodeDigits;
        AppendUTF8(out, static_cast<char32_t>(code));
        return true;
    }
    default:
        return false;
    }
}
} // namespace detail

// Parses a JSON string literal starting at text[pos] == '"' and advances pos past the closing '"'.
[[nodiscard]] inline std::optional<std::string> ParseJSONStringAt(std::string_view text,
                                                                  std::size_t& pos)
{
    if (pos >= text.size() || text[pos] != '"')
    {
        return std::nullopt;
    }
    ++pos;
    std::string out;
    while (pos < text.size())
    {
        const char ch = text[pos++];
        if (ch == '"')
        {
            return out;
        }
        if (ch == '\\')
        {
            if (!detail::DecodeJSONEscape(text, pos, out))
            {
                return std::nullopt;
            }
            continue;
        }
        out.push_back(ch);
    }
    return std::nullopt;
}

}
