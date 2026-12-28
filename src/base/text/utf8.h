#pragma once

#include <cstddef>
#include <string_view>

namespace core::string
{

inline constexpr char32_t kReplacementCodepoint = U'\uFFFD';

// Decodes the code point at `pos` and advances past it; 0 at the end of the text.
[[nodiscard]] char32_t NextUTF8Codepoint(std::string_view text, std::size_t& pos) noexcept;

void RemoveLastUTF8Codepoint(std::string_view& text) noexcept;

} // namespace core::string
