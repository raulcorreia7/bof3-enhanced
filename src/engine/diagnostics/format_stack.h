#pragma once

#include <array>
#include <cstddef>
#include <format>
#include <string_view>
#include <utility>

namespace runtime
{

template <std::size_t N> struct StackString
{
    static_assert(N > 0U, "StackString capacity must be > 0");

    std::array<char, N> buf{};
    std::size_t length = 0U;

    [[nodiscard]] const char* Data() const noexcept { return buf.data(); }

    [[nodiscard]] const char* CStr() const noexcept { return buf.data(); }

    [[nodiscard]] std::size_t Size() const noexcept { return length; }

    [[nodiscard]] std::string_view View() const noexcept { return {buf.data(), length}; }
};

inline constexpr std::size_t kDefaultStackStringSize = 96U;

template <std::size_t N = kDefaultStackStringSize, typename... Args>
[[nodiscard]] StackString<N> FormatStack(std::format_string<Args...> fmt, Args&&... args)
{
    StackString<N> out{};
    const auto res = std::format_to_n(out.buf.data(), static_cast<std::ptrdiff_t>(N - 1U), fmt,
                                      std::forward<Args>(args)...);
    *res.out = '\0';
    out.length = static_cast<std::size_t>(res.out - out.buf.data());
    return out;
}

} // namespace runtime
