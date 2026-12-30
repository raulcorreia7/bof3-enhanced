#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ui
{

inline constexpr std::size_t kMinSfntFontBytes = 12U;
inline constexpr std::size_t kMaxSfntFontBytes = 16UZ * 1024UZ * 1024UZ;

// Validates SFNT (.ttf/.otf) and TrueType Collection (.ttc) container structure, table bounds,
// and core table invariants before handing untrusted buffers to stb_truetype.
[[nodiscard]] bool ValidateSfntFont(std::span<const std::uint8_t> bytes) noexcept;

} // namespace ui
