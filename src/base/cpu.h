#pragma once

#include <atomic>
#include <cstdint>

namespace core
{

struct CPUFeatureSet
{
    bool sse2 = false;
    bool sse4_1 = false;
    bool avx2 = false;
    bool neon = false;
};

namespace detail
{

inline constexpr std::uint32_t kCPUBitSse2 = 1U << 0U;
inline constexpr std::uint32_t kCPUBitSse41 = 1U << 1U;
inline constexpr std::uint32_t kCPUBitAvx2 = 1U << 2U;
inline constexpr std::uint32_t kCPUBitNeon = 1U << 3U;

[[nodiscard]] inline std::uint32_t PackCPUFeatures(CPUFeatureSet f) noexcept
{
    return (f.sse2 ? kCPUBitSse2 : 0U) | (f.sse4_1 ? kCPUBitSse41 : 0U) |
           (f.avx2 ? kCPUBitAvx2 : 0U) | (f.neon ? kCPUBitNeon : 0U);
}

[[nodiscard]] inline CPUFeatureSet UnpackCPUFeatures(std::uint32_t bits) noexcept
{
    return CPUFeatureSet{
        .sse2 = (bits & kCPUBitSse2) != 0U,
        .sse4_1 = (bits & kCPUBitSse41) != 0U,
        .avx2 = (bits & kCPUBitAvx2) != 0U,
        .neon = (bits & kCPUBitNeon) != 0U,
    };
}

[[nodiscard]] inline CPUFeatureSet FallbackCPUFeatures() noexcept
{
    CPUFeatureSet f{};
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

inline std::atomic<std::uint32_t>& CPUFeatureBits() noexcept
{
    static std::atomic<std::uint32_t> s_bits{PackCPUFeatures(FallbackCPUFeatures())};
    return s_bits;
}

inline std::atomic<std::uint32_t>& CPUFeatureGeneration() noexcept
{
    static std::atomic<std::uint32_t> s_gen{1U};
    return s_gen;
}

} // namespace detail

inline void SetCPUFeatures(CPUFeatureSet features) noexcept
{
    detail::CPUFeatureBits().store(detail::PackCPUFeatures(features), std::memory_order_release);
    detail::CPUFeatureGeneration().fetch_add(1U, std::memory_order_acq_rel);
}

[[nodiscard]] inline std::uint32_t CPUFeaturesGeneration() noexcept
{
    return detail::CPUFeatureGeneration().load(std::memory_order_acquire);
}

[[nodiscard]] inline CPUFeatureSet CPUFeatures() noexcept
{
    return detail::UnpackCPUFeatures(detail::CPUFeatureBits().load(std::memory_order_acquire));
}

} // namespace core
