#pragma once

#include <cstddef>
#include <string_view>

namespace engine::ui
{

inline constexpr char32_t kReplacementCodepoint = U'\uFFFD';

// Decodes the code point at `pos` and advances past it; 0 at the end of the text.
[[nodiscard]] char32_t NextUtf8Codepoint(std::string_view text, std::size_t& pos) noexcept;

void RemoveLastUtf8Codepoint(std::string_view& text) noexcept;

} // namespace engine::ui
