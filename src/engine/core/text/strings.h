#pragma once

#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace core::string
{

[[nodiscard]] constexpr bool IsAsciiSpace(char ch) noexcept
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

[[nodiscard]] constexpr bool IsAsciiDigit(char ch) noexcept
{
    return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool IsAsciiAlpha(char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] constexpr bool IsAsciiAlnum(char ch) noexcept
{
    return IsAsciiAlpha(ch) || IsAsciiDigit(ch);
}

[[nodiscard]] constexpr bool IsAsciiHex(char ch) noexcept
{
    return IsAsciiDigit(ch) || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

[[nodiscard]] constexpr char ToLowerAsciiChar(char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    return ch;
}

[[nodiscard]] constexpr char ToUpperAsciiChar(char ch) noexcept
{
    if (ch >= 'a' && ch <= 'z')
    {
        return static_cast<char>(ch - ('a' - 'A'));
    }
    return ch;
}

[[nodiscard]] std::string_view TrimRightAscii(std::string_view text) noexcept;
[[nodiscard]] std::string_view TrimAscii(std::string_view text) noexcept;
[[nodiscard]] std::string LowerAscii(std::string_view text);
[[nodiscard]] std::string UpperAscii(std::string_view text);
[[nodiscard]] bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool StartsWithIgnoreCaseAscii(std::string_view text,
                                             std::string_view prefix) noexcept;
[[nodiscard]] bool EndsWithIgnoreCaseAscii(std::string_view text, std::string_view suffix) noexcept;
[[nodiscard]] bool ContainsIgnoreCaseAscii(std::string_view haystack,
                                           std::string_view needle) noexcept;
void ReplaceAll(std::string& text, std::string_view needle, std::string_view replacement);

[[nodiscard]] std::optional<bool> ParseBool(std::string_view text) noexcept;

template <std::integral T>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
[[nodiscard]] std::optional<T> ParseInt(std::string_view text, int base = 10) noexcept
{
    if (text.empty())
    {
        return std::nullopt;
    }
    T value{};
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    if (ec != std::errc{} || ptr != end)
    {
        return std::nullopt;
    }
    return value;
}

template <std::floating_point T>
[[nodiscard]] std::optional<T> ParseFiniteFloat(std::string_view text) noexcept
{
    if (text.empty())
    {
        return std::nullopt;
    }
    T value{};
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L &&                                \
    (!defined(_LIBCPP_VERSION) || _LIBCPP_VERSION >= 200000)
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value))
    {
        return std::nullopt;
    }
    return value;
#else
    if (IsAsciiSpace(text.front()) || text.front() == '+')
    {
        return std::nullopt;
    }
    const std::size_t sign_offset = (text.front() == '-') ? 1U : 0U;
    if (text.size() >= sign_offset + 2U && text[sign_offset] == '0' &&
        (text[sign_offset + 1U] == 'x' || text[sign_offset + 1U] == 'X'))
    {
        return std::nullopt;
    }
    constexpr std::size_t kStackBufSize = 256U;
    if (text.size() >= kStackBufSize)
    {
        return std::nullopt;
    }
    std::array<char, kStackBufSize> buf{};
    std::memcpy(buf.data(), text.data(), text.size());
    buf[text.size()] = '\0';
    errno = 0;
    char* end = nullptr;
    if constexpr (std::same_as<std::remove_cv_t<T>, float>)
    {
        value = std::strtof(buf.data(), &end);
    }
    else if constexpr (std::same_as<std::remove_cv_t<T>, double>)
    {
        value = std::strtod(buf.data(), &end);
    }
    else
    {
        value = std::strtold(buf.data(), &end);
    }
    if (errno == ERANGE || end != buf.data() + text.size() || !std::isfinite(value))
    {
        return std::nullopt;
    }
    return value;
#endif
}

[[nodiscard]] std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter,
                                                         bool skip_empty = true);
[[nodiscard]] std::string HexEncode(std::span<const std::uint8_t> bytes, bool uppercase = false);
[[nodiscard]] bool IsHexDigest(std::string_view text, std::size_t expected_len,
                               bool allow_upper = true) noexcept;
[[nodiscard]] std::optional<std::vector<std::uint8_t>> HexDecode(std::string_view hex);

template <std::integral T>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
inline void AppendInt(std::string& out, T value)
{
    char buf[32];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    if (ec == std::errc{})
    {
        out.append(buf, static_cast<std::size_t>(ptr - buf));
    }
}

void AppendUTF8(std::string& out, char32_t codepoint);

} // namespace core::string

namespace core
{
using string::LowerAscii; // Reserved TU src/engine/runtime/sim_setup.cpp stays untouched for t3x8
                          // rebase.
} // namespace core
