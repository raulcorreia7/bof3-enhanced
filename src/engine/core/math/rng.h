#pragma once

// Deterministic, fast SplitMix64 and xoshiro256++ PRNG utilities.

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace core::rng
{

inline constexpr std::size_t kXoshiroStateWords = 4U;
using XoshiroState = std::array<std::uint64_t, kXoshiroStateWords>;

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

[[nodiscard]] constexpr XoshiroState SeedXoshiro256(std::uint64_t seed) noexcept
{
    XoshiroState state{};
    std::uint64_t sm = seed;
    for (std::uint64_t& word : state)
    {
        word = NextSplitMix64(sm);
    }
    return state;
}

[[nodiscard]] constexpr std::uint64_t NextXoshiro256(XoshiroState& state) noexcept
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

struct Xoshiro256
{
    XoshiroState state{};

    [[nodiscard]] static constexpr Xoshiro256 Seed(std::uint64_t seed) noexcept
    {
        return Xoshiro256{.state = SeedXoshiro256(seed)};
    }

    [[nodiscard]] constexpr std::uint64_t Next() noexcept { return NextXoshiro256(state); }

    [[nodiscard]] constexpr std::uint64_t NextBounded(std::uint64_t bound) noexcept
    {
        if (bound <= 1ULL)
        {
            return 0ULL;
        }
        const std::uint64_t threshold = (0ULL - bound) % bound;
        for (;;)
        {
            const std::uint64_t value = Next();
            if (value >= threshold)
            {
                return value % bound;
            }
        }
    }
};

} // namespace core::rng
