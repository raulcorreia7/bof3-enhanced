#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
void AppendUtf8(std::string& out, char32_t codepoint);

}
