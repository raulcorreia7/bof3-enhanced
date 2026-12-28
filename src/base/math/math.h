#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace core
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
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return std::clamp(value, lo, hi);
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

[[nodiscard]] constexpr std::uint64_t SplitMix64Mix(std::uint64_t z) noexcept
{
    constexpr std::uint64_t kMulA = 0xBF58476D1CE4E5B9ULL;
    constexpr std::uint64_t kMulB = 0x94D049BB133111EBULL;
    constexpr unsigned kShiftA = 30U;
    constexpr unsigned kShiftB = 27U;
    constexpr unsigned kShiftC = 31U;
    z = (z ^ (z >> kShiftA)) * kMulA;
    z = (z ^ (z >> kShiftB)) * kMulB;
    return z ^ (z >> kShiftC);
}

[[nodiscard]] constexpr std::uint64_t NextSplitMix64(std::uint64_t& state) noexcept
{
    constexpr std::uint64_t kSplitMixGamma = 0x9E3779B97F4A7C15ULL;
    state += kSplitMixGamma;
    return SplitMix64Mix(state);
}

[[nodiscard]] constexpr std::uint64_t NextXoshiro256(std::array<std::uint64_t, 4>& state) noexcept
{
    constexpr int kRotlOut = 23;
    constexpr int kRotlState = 45;
    constexpr unsigned kShiftState = 17U;
    auto& [s0, s1, s2, s3] = state;
    const std::uint64_t result = std::rotl(s0 + s3, kRotlOut) + s0;
    const std::uint64_t shifted = s1 << kShiftState;
    s2 ^= s0;
    s3 ^= s1;
    s1 ^= s2;
    s0 ^= s3;
    s2 ^= shifted;
    s3 = std::rotl(s3, kRotlState);
    return result;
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

}
