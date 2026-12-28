#pragma once

#include "engine/core/math/endian.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace core::hash
{

inline constexpr std::uint64_t kFnv1a64OffsetBasis = 14695981039346656037ULL;
inline constexpr std::uint64_t kFnv1a64Prime = 1099511628211ULL;

[[nodiscard]] inline std::span<const std::uint8_t> AsBytes(std::string_view text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

template <typename T>
    requires std::is_trivially_copyable_v<T>
[[nodiscard]] inline std::span<const std::uint8_t> AsBytes(std::span<const T> values) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(values.data()), values.size_bytes()};
}

template <typename T>
    requires std::has_unique_object_representations_v<T>
[[nodiscard]] inline std::span<const std::uint8_t> AsBytes(const T& value) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(&value), sizeof(T)};
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64UpdateByte(std::uint64_t hash,
                                                        std::uint8_t byte) noexcept
{
    hash ^= static_cast<std::uint64_t>(byte);
    hash *= kFnv1a64Prime;
    return hash;
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64UpdateLe64(std::uint64_t hash,
                                                        std::uint64_t value) noexcept
{
    constexpr unsigned kBitsPerByte = 8U;
    for (std::size_t i = 0; i < sizeof(std::uint64_t); ++i)
    {
        hash = Fnv1a64UpdateByte(hash, static_cast<std::uint8_t>(value));
        value >>= kBitsPerByte;
    }
    return hash;
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64Update(std::uint64_t hash,
                                                    std::span<const std::uint8_t> data) noexcept
{
    for (const std::uint8_t byte : data)
    {
        hash = Fnv1a64UpdateByte(hash, byte);
    }
    return hash;
}

[[nodiscard]] inline std::uint64_t Fnv1a64Update(std::uint64_t hash, std::string_view text) noexcept
{
    return Fnv1a64Update(hash, AsBytes(text));
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64(std::span<const std::uint8_t> data) noexcept
{
    return Fnv1a64Update(kFnv1a64OffsetBasis, data);
}

[[nodiscard]] inline std::uint64_t Fnv1a64(std::string_view text) noexcept
{
    return Fnv1a64Update(kFnv1a64OffsetBasis, AsBytes(text));
}

[[nodiscard]] constexpr std::uint64_t HashCombine64(std::uint64_t seed,
                                                    std::uint64_t value) noexcept
{
    constexpr std::uint64_t kMixGamma = 0x9E3779B97F4A7C15ULL;
    constexpr unsigned kShiftLeft = 6U;
    constexpr unsigned kShiftRight = 2U;
    return seed ^ (value + kMixGamma + (seed << kShiftLeft) + (seed >> kShiftRight));
}

template <typename T>
    requires(sizeof(T) == 2U && std::integral<T>)
[[nodiscard]] constexpr std::uint64_t Fnv1a64Le16(std::span<const T> words) noexcept
{
    constexpr std::uint16_t kSampleByteMask = 0xFFU;
    constexpr unsigned kSampleByteShift = 8U;
    std::uint64_t hash = kFnv1a64OffsetBasis;
    for (const T word : words)
    {
        const auto u = static_cast<std::uint16_t>(word);
        hash ^= static_cast<std::uint64_t>(u & kSampleByteMask);
        hash *= kFnv1a64Prime;
        hash ^= static_cast<std::uint64_t>(u >> kSampleByteShift);
        hash *= kFnv1a64Prime;
    }
    return hash;
}

namespace detail
{
inline constexpr std::uint64_t kFastSecret0 = 0xA0761D6478BD642FULL;
inline constexpr std::uint64_t kFastSecret1 = 0xE7037ED1A0B428DBULL;
inline constexpr std::uint64_t kFastSecret2 = 0x8EBC6AF09C88C6E3ULL;
inline constexpr std::uint64_t kFastSecret3 = 0x589965CC75374CC3ULL;
inline constexpr unsigned kHalfBits = 32U;
inline constexpr std::uint64_t kLow32Mask = 0xFFFFFFFFULL;

[[nodiscard]] inline std::uint64_t MulMix64(std::uint64_t lhs, std::uint64_t rhs) noexcept
{
#if defined(__SIZEOF_INT128__)
    __extension__ using UInt128 = unsigned __int128;
    const UInt128 prod = static_cast<UInt128>(lhs) * static_cast<UInt128>(rhs);
    return static_cast<std::uint64_t>(prod) ^ static_cast<std::uint64_t>(prod >> 64U);
#else
    const std::uint64_t lo_a = lhs & kLow32Mask;
    const std::uint64_t hi_a = lhs >> kHalfBits;
    const std::uint64_t lo_b = rhs & kLow32Mask;
    const std::uint64_t hi_b = rhs >> kHalfBits;
    const std::uint64_t ll = lo_a * lo_b;
    const std::uint64_t lh = lo_a * hi_b;
    const std::uint64_t hl = hi_a * lo_b;
    const std::uint64_t hh = hi_a * hi_b;
    const std::uint64_t mid = (ll >> kHalfBits) + (lh & kLow32Mask) + (hl & kLow32Mask);
    const std::uint64_t lo = (ll & kLow32Mask) | (mid << kHalfBits);
    const std::uint64_t hi = hh + (lh >> kHalfBits) + (hl >> kHalfBits) + (mid >> kHalfBits);
    return lo ^ hi;
#endif
}

[[nodiscard]] inline std::uint64_t ReadSmall(const std::uint8_t* p, std::size_t k) noexcept
{
    constexpr unsigned kShiftHi = 56U;
    constexpr unsigned kShiftMid = 32U;
    return (static_cast<std::uint64_t>(p[0]) << kShiftHi) |
           (static_cast<std::uint64_t>(p[k >> 1U]) << kShiftMid) |
           static_cast<std::uint64_t>(p[k - 1U]);
}
}

[[nodiscard]] inline std::uint64_t FastHash64(std::span<const std::uint8_t> data,
                                              std::uint64_t seed = 0ULL) noexcept
{
    constexpr std::size_t kStripeBytes = 48U;
    constexpr std::size_t kChunkBytes = 16U;
    constexpr std::size_t kWordBytes = 8U;
    constexpr std::size_t kHalfWordBytes = 4U;

    const std::uint8_t* p = data.data();
    std::size_t len = data.size();
    seed ^= detail::MulMix64(seed ^ detail::kFastSecret0, detail::kFastSecret1);
    std::uint64_t a = 0ULL;
    std::uint64_t b = 0ULL;

    if (len <= kChunkBytes) [[likely]]
    {
        if (len >= kHalfWordBytes)
        {
            const std::size_t mid = (len >> 3U) << 2U;
            a = (static_cast<std::uint64_t>(core::endian::ReadLe32(p)) << detail::kHalfBits) |
                core::endian::ReadLe32(p + mid);
            b = (static_cast<std::uint64_t>(core::endian::ReadLe32(p + len - kHalfWordBytes))
                 << detail::kHalfBits) |
                core::endian::ReadLe32(p + len - kHalfWordBytes - mid);
        }
        else if (len > 0U)
        {
            a = detail::ReadSmall(p, len);
        }
    }
    else
    {
        std::size_t rem = len;
        if (rem > kStripeBytes)
        {
            std::uint64_t see1 = seed;
            std::uint64_t see2 = seed;
            do
            {
                seed = detail::MulMix64(core::endian::ReadLe64(p) ^ detail::kFastSecret1,
                                        core::endian::ReadLe64(p + kWordBytes) ^ seed);
                see1 =
                    detail::MulMix64(core::endian::ReadLe64(p + kChunkBytes) ^ detail::kFastSecret2,
                                     core::endian::ReadLe64(p + kChunkBytes + kWordBytes) ^ see1);
                see2 = detail::MulMix64(
                    core::endian::ReadLe64(p + (2U * kChunkBytes)) ^ detail::kFastSecret3,
                    core::endian::ReadLe64(p + (2U * kChunkBytes) + kWordBytes) ^ see2);
                p += kStripeBytes;
                rem -= kStripeBytes;
            } while (rem > kStripeBytes);
            seed ^= see1 ^ see2;
        }
        while (rem > kChunkBytes)
        {
            seed = detail::MulMix64(core::endian::ReadLe64(p) ^ detail::kFastSecret1,
                                    core::endian::ReadLe64(p + kWordBytes) ^ seed);
            p += kChunkBytes;
            rem -= kChunkBytes;
        }
        a = core::endian::ReadLe64(p + rem - kChunkBytes);
        b = core::endian::ReadLe64(p + rem - kWordBytes);
    }

    a ^= detail::kFastSecret1;
    b ^= seed;
    return detail::MulMix64(a ^ b ^ static_cast<std::uint64_t>(len),
                            detail::MulMix64(a, b) ^ detail::kFastSecret1 ^
                                static_cast<std::uint64_t>(len));
}

[[nodiscard]] inline std::uint64_t FastHash64(std::string_view text,
                                              std::uint64_t seed = 0ULL) noexcept
{
    return FastHash64(AsBytes(text), seed);
}

} // namespace core::hash

namespace core
{
// Reserved TUs (src/engine/runtime/machine.cpp, tests/runtime/machine_test.cpp) stay untouched for
// t3x8.
using hash::AsBytes;
using hash::Fnv1a64;
using hash::Fnv1a64Update;
using hash::kFnv1a64OffsetBasis;
} // namespace core
