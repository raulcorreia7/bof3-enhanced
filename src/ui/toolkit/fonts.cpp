#include "ui/toolkit/fonts.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace runtime
{
[[nodiscard]] const char* FontInterRegularBase85();
} // namespace runtime

namespace ui::detail
{
[[nodiscard]] std::span<const std::string_view> InterRegularParts() noexcept;
[[nodiscard]] std::span<const std::string_view> InterSemiBoldParts() noexcept;
[[nodiscard]] std::span<const std::string_view> PromptIconsParts() noexcept;
} // namespace ui::detail

namespace runtime
{

namespace
{

std::string JoinParts(std::span<const std::string_view> parts)
{
    std::size_t total = 0U;
    for (const std::string_view part : parts)
    {
        total += part.size();
    }
    std::string out;
    out.reserve(total);
    for (const std::string_view part : parts)
    {
        out.append(part);
    }
    return out;
}

}

const char* FontInterRegularBase85()
{
    static const std::string s_joined = JoinParts(ui::detail::InterRegularParts());
    return s_joined.c_str();
}

const char* FontInterSemiBoldBase85()
{
    static const std::string s_joined = JoinParts(ui::detail::InterSemiBoldParts());
    return s_joined.c_str();
}

const char* FontPromptIconsBase85()
{
    static const std::string s_joined = JoinParts(ui::detail::PromptIconsParts());
    return s_joined.c_str();
}

}
