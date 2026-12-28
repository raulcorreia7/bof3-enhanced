#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace core::math
{

template <std::floating_point T> inline constexpr T kEpsilon = static_cast<T>(1e-5);
template <> inline constexpr double kEpsilon<double> = 1e-9;
template <> inline constexpr long double kEpsilon<long double> = 1e-12L;

template <std::floating_point T>
[[nodiscard]] constexpr bool NearZero(T value, T eps = kEpsilon<T>) noexcept
{
    return value >= -eps && value <= eps;
}

template <std::floating_point T>
[[nodiscard]] constexpr bool NearlyEqual(T a, T b, T eps = kEpsilon<T>) noexcept
{
    const T diff = a - b;
    return diff >= -eps && diff <= eps;
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Min(T a, T b) noexcept
{
    return b < a ? b : a;
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Max(T a, T b) noexcept
{
    return a < b ? b : a;
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Abs(T value) noexcept
{
    if constexpr (std::unsigned_integral<T>)
    {
        return value;
    }
    else
    {
        return value < T{0} ? static_cast<T>(-value) : value;
    }
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return value < lo ? lo : (value > hi ? hi : value);
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> CeilDiv(T value, U divisor) noexcept
{
    using R = std::common_type_t<T, U>;
    const R quotient = static_cast<R>(value) / static_cast<R>(divisor);
    const R remainder = static_cast<R>(value) % static_cast<R>(divisor);
    return (remainder != 0 && ((remainder > 0) == (static_cast<R>(divisor) > 0)))
               ? static_cast<R>(quotient + 1)
               : quotient;
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> DivRoundNearest(T value, U divisor) noexcept
{
    using R = std::common_type_t<T, U>;
    const R v = static_cast<R>(value);
    const R d = static_cast<R>(divisor);
    return static_cast<R>((v + d / 2) / d);
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T MoveTowards(T current, T target, T max_delta) noexcept
{
    if (current < target)
    {
        return Min(target, static_cast<T>(current + max_delta));
    }
    if (current > target)
    {
        return Max(target, static_cast<T>(current - max_delta));
    }
    return current;
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> PosMod(T value, U modulus) noexcept
{
    using R = std::common_type_t<T, U>;
    const R remainder = static_cast<R>(value) % static_cast<R>(modulus);
    return remainder < 0 ? static_cast<R>(remainder + static_cast<R>(modulus)) : remainder;
}

[[nodiscard]] constexpr std::size_t SystemRamCacheTierScale(int system_ram_mib) noexcept
{
    constexpr int kLowRamMiB = 1024;
    constexpr int kSmallRamMiB = 2048;
    constexpr int kMidRamMiB = 4096;
    if (system_ram_mib <= 0)
    {
        return 0UZ;
    }
    if (system_ram_mib <= kLowRamMiB)
    {
        return 1UZ;
    }
    if (system_ram_mib <= kSmallRamMiB)
    {
        return 2UZ;
    }
    if (system_ram_mib <= kMidRamMiB)
    {
        return 4UZ;
    }
    return 8UZ;
}

} // namespace core::math

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using math::Abs;
using math::CeilDiv;
using math::Clamp;
using math::DivRoundNearest;
using math::kEpsilon;
using math::Max;
using math::Min;
using math::MoveTowards;
using math::NearlyEqual;
using math::NearZero;
using math::PosMod;
using math::SystemRamCacheTierScale;
} // namespace core
