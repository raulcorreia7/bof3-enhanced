#pragma once

#include <atomic>
#include <cstdint>

namespace core
{

struct CpuFeatureSet
{
    bool sse2 = false;
    bool sse4_1 = false;
    bool avx2 = false;
    bool neon = false;
};

namespace detail
{

inline constexpr std::uint32_t kCpuBitSse2 = 1U << 0U;
inline constexpr std::uint32_t kCpuBitSse41 = 1U << 1U;
inline constexpr std::uint32_t kCpuBitAvx2 = 1U << 2U;
inline constexpr std::uint32_t kCpuBitNeon = 1U << 3U;

[[nodiscard]] inline std::uint32_t PackCpuFeatures(CpuFeatureSet f) noexcept
{
    return (f.sse2 ? kCpuBitSse2 : 0U) | (f.sse4_1 ? kCpuBitSse41 : 0U) |
           (f.avx2 ? kCpuBitAvx2 : 0U) | (f.neon ? kCpuBitNeon : 0U);
}

[[nodiscard]] inline CpuFeatureSet UnpackCpuFeatures(std::uint32_t bits) noexcept
{
    return CpuFeatureSet{
        .sse2 = (bits & kCpuBitSse2) != 0U,
        .sse4_1 = (bits & kCpuBitSse41) != 0U,
        .avx2 = (bits & kCpuBitAvx2) != 0U,
        .neon = (bits & kCpuBitNeon) != 0U,
    };
}

[[nodiscard]] inline CpuFeatureSet FallbackCpuFeatures() noexcept
{
    CpuFeatureSet f{};
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    f.sse2 = __builtin_cpu_supports("sse2") != 0;
    f.sse4_1 = __builtin_cpu_supports("sse4.1") != 0;
    f.avx2 = __builtin_cpu_supports("avx2") != 0;
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    f.sse2 = true;
#endif
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    f.neon = true;
#endif
    return f;
}

inline std::atomic<std::uint32_t>& CpuFeatureBits() noexcept
{
    static std::atomic<std::uint32_t> s_bits{PackCpuFeatures(FallbackCpuFeatures())};
    return s_bits;
}

inline std::atomic<std::uint32_t>& CpuFeatureGeneration() noexcept
{
    static std::atomic<std::uint32_t> s_gen{1U};
    return s_gen;
}

} // namespace detail

inline void SetCpuFeatures(CpuFeatureSet features) noexcept
{
    detail::CpuFeatureBits().store(detail::PackCpuFeatures(features), std::memory_order_release);
    detail::CpuFeatureGeneration().fetch_add(1U, std::memory_order_acq_rel);
}

[[nodiscard]] inline std::uint32_t CpuFeaturesGeneration() noexcept
{
    return detail::CpuFeatureGeneration().load(std::memory_order_acquire);
}

[[nodiscard]] inline CpuFeatureSet CpuFeatures() noexcept
{
    return detail::UnpackCpuFeatures(detail::CpuFeatureBits().load(std::memory_order_acquire));
}

} // namespace core
