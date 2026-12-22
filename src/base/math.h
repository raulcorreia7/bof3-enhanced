#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
#include <type_traits>

namespace core
{

template <std::floating_point T> inline constexpr T kEpsilon = static_cast<T>(1e-5);
template <> inline constexpr double kEpsilon<double> = 1e-9;
template <> inline constexpr long double kEpsilon<long double> = 1e-12L;

template <std::floating_point T>
[[nodiscard]] constexpr bool NearZero(T value, T eps = kEpsilon<T>) noexcept
{
    return (value < static_cast<T>(0) ? -value : value) <= eps;
}

template <std::floating_point T>
[[nodiscard]] constexpr bool NearlyEqual(T a, T b, T eps = kEpsilon<T>) noexcept
{
    const T diff = a - b;
    return (diff < static_cast<T>(0) ? -diff : diff) <= eps;
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return value < lo ? lo : (hi < value ? hi : value);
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
        return std::min(target, static_cast<T>(current + max_delta));
    }
    if (current > target)
    {
        return std::max(target, static_cast<T>(current - max_delta));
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

}
