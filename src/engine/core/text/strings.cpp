#include "engine/core/text/strings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::string
{

namespace
{

constexpr int HexNibble(char ch, bool allow_upper) noexcept
{
    constexpr int kHexAlphaBase = 10;
    if (ch >= '0' && ch <= '9')
    {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return kHexAlphaBase + (ch - 'a');
    }
    if (allow_upper && ch >= 'A' && ch <= 'F')
    {
        return kHexAlphaBase + (ch - 'A');
    }
    return -1;
}

} // namespace

std::string_view TrimRightAscii(std::string_view text) noexcept
{
    while (!text.empty() && IsAsciiSpace(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

std::string_view TrimAscii(std::string_view text) noexcept
{
    while (!text.empty() && IsAsciiSpace(text.front()))
    {
        text.remove_prefix(1);
    }
    return TrimRightAscii(text);
}

std::string LowerAscii(std::string_view text)
{
    std::string out(text);
    for (char& ch : out)
    {
        ch = ToLowerAsciiChar(ch);
    }
    return out;
}

std::string UpperAscii(std::string_view text)
{
    std::string out(text);
    for (char& ch : out)
    {
        ch = ToUpperAsciiChar(ch);
    }
    return out;
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (ToLowerAsciiChar(a[i]) != ToLowerAsciiChar(b[i]))
        {
            return false;
        }
    }
    return true;
}

bool StartsWithIgnoreCaseAscii(std::string_view text, std::string_view prefix) noexcept
{
    if (text.size() < prefix.size())
    {
        return false;
    }
    return EqualsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

bool EndsWithIgnoreCaseAscii(std::string_view text, std::string_view suffix) noexcept
{
    if (text.size() < suffix.size())
    {
        return false;
    }
    return EqualsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
}

bool ContainsIgnoreCaseAscii(std::string_view haystack, std::string_view needle) noexcept
{
    if (needle.empty())
    {
        return true;
    }
    if (needle.size() > haystack.size())
    {
        return false;
    }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i)
    {
        if (EqualsIgnoreCaseAscii(haystack.substr(i, needle.size()), needle))
        {
            return true;
        }
    }
    return false;
}

void ReplaceAll(std::string& text, std::string_view needle, std::string_view replacement)
{
    if (needle.empty() || needle == replacement)
    {
        return;
    }
    std::size_t pos = text.find(needle);
    if (pos == std::string::npos)
    {
        return;
    }
    std::string out;
    out.reserve(text.size());
    std::size_t cursor = 0U;
    while (pos != std::string::npos)
    {
        out.append(text, cursor, pos - cursor);
        out.append(replacement);
        cursor = pos + needle.size();
        pos = text.find(needle, cursor);
    }
    out.append(text, cursor, text.size() - cursor);
    text = std::move(out);
}

std::optional<bool> ParseBool(std::string_view text) noexcept
{
    const std::string_view trimmed = TrimAscii(text);
    if (EqualsIgnoreCaseAscii(trimmed, "true") || trimmed == "1" ||
        EqualsIgnoreCaseAscii(trimmed, "yes") || EqualsIgnoreCaseAscii(trimmed, "on"))
    {
        return true;
    }
    if (EqualsIgnoreCaseAscii(trimmed, "false") || trimmed == "0" ||
        EqualsIgnoreCaseAscii(trimmed, "no") || EqualsIgnoreCaseAscii(trimmed, "off"))
    {
        return false;
    }
    return std::nullopt;
}

std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter, bool skip_empty)
{
    std::vector<std::string_view> parts;
    if (TrimAscii(text).empty())
    {
        return parts;
    }
    while (true)
    {
        const std::size_t pos = text.find(delimiter);
        const std::string_view part = TrimAscii(text.substr(0, pos));
        if (!part.empty() || !skip_empty)
        {
            parts.push_back(part);
        }
        if (pos == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(pos + 1);
    }
    return parts;
}

std::string HexEncode(std::span<const std::uint8_t> bytes, bool uppercase)
{
    constexpr std::string_view kLower = "0123456789abcdef";
    constexpr std::string_view kUpper = "0123456789ABCDEF";
    constexpr unsigned kHighNibbleShift = 4U;
    constexpr std::uint8_t kLowNibbleMask = 0x0FU;
    const std::string_view digits = uppercase ? kUpper : kLower;

    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes)
    {
        out.push_back(digits[byte >> kHighNibbleShift]);
        out.push_back(digits[byte & kLowNibbleMask]);
    }
    return out;
}

bool IsHexDigest(std::string_view text, std::size_t expected_len, bool allow_upper) noexcept
{
    if (text.size() != expected_len)
    {
        return false;
    }
    return std::ranges::all_of(text,
                               [allow_upper](char ch) { return HexNibble(ch, allow_upper) >= 0; });
}

std::optional<std::vector<std::uint8_t>> HexDecode(std::string_view hex)
{
    constexpr unsigned kHighNibbleShift = 4U;
    if ((hex.size() % 2U) != 0U)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2U);
    for (std::size_t i = 0; i < hex.size(); i += 2U)
    {
        const int hi = HexNibble(hex[i], true);
        const int lo = HexNibble(hex[i + 1U], true);
        if (hi < 0 || lo < 0)
        {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint8_t>((static_cast<unsigned>(hi) << kHighNibbleShift) |
                                                static_cast<unsigned>(lo)));
    }
    return out;
}

void AppendUTF8(std::string& out, char32_t codepoint)
{
    constexpr char32_t kMaxAscii = 0x7FU;
    constexpr char32_t kMaxTwoByte = 0x7FFU;
    constexpr char32_t kMaxThreeByte = 0xFFFFU;
    constexpr char32_t kMaxCodepoint = 0x10FFFFU;
    constexpr char32_t kSurrogateMin = 0xD800U;
    constexpr char32_t kSurrogateMax = 0xDFFFU;
    constexpr char32_t kReplacement = 0xFFFDU;
    constexpr char32_t kContMask = 0x3FU;
    constexpr unsigned kContTag = 0x80U;
    constexpr unsigned kTwoByteTag = 0xC0U;
    constexpr unsigned kThreeByteTag = 0xE0U;
    constexpr unsigned kFourByteTag = 0xF0U;
    constexpr unsigned kShift6 = 6U;
    constexpr unsigned kShift12 = 12U;
    constexpr unsigned kShift18 = 18U;

    if ((codepoint >= kSurrogateMin && codepoint <= kSurrogateMax) || codepoint > kMaxCodepoint)
    {
        codepoint = kReplacement;
    }
    if (codepoint <= kMaxAscii)
    {
        out.push_back(static_cast<char>(codepoint));
    }
    else if (codepoint <= kMaxTwoByte)
    {
        out.push_back(static_cast<char>(kTwoByteTag | (codepoint >> kShift6)));
        out.push_back(static_cast<char>(kContTag | (codepoint & kContMask)));
    }
    else if (codepoint <= kMaxThreeByte)
    {
        out.push_back(static_cast<char>(kThreeByteTag | (codepoint >> kShift12)));
        out.push_back(static_cast<char>(kContTag | ((codepoint >> kShift6) & kContMask)));
        out.push_back(static_cast<char>(kContTag | (codepoint & kContMask)));
    }
    else
    {
        out.push_back(static_cast<char>(kFourByteTag | (codepoint >> kShift18)));
        out.push_back(static_cast<char>(kContTag | ((codepoint >> kShift12) & kContMask)));
        out.push_back(static_cast<char>(kContTag | ((codepoint >> kShift6) & kContMask)));
        out.push_back(static_cast<char>(kContTag | (codepoint & kContMask)));
    }
}

} // namespace core::string
