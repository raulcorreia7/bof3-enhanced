#pragma once

#include <cstdint>

namespace runtime
{

[[nodiscard]] const char* FontInterRegularBase85();
[[nodiscard]] const char* FontInterSemiBoldBase85();
[[nodiscard]] const char* FontPromptIconsBase85();
} // namespace runtime

namespace ui::detail
{
inline constexpr std::uint16_t kPromptRangeStart = 0x2190U;
inline constexpr std::uint16_t kPromptRangeEnd = 0x24FFU;

} // namespace ui::detail
