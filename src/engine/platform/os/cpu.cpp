#include "engine/platform/os/cpu.h"

#include <atomic>
#include <cstdint>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
  #include <intrin.h>
#endif

namespace core::os
{
namespace
{

constexpr std::uint32_t kCPUBitSse2 = 1U << 0U;
constexpr std::uint32_t kCPUBitSse41 = 1U << 1U;
constexpr std::uint32_t kCPUBitAvx2 = 1U << 2U;
constexpr std::uint32_t kCPUBitFma = 1U << 3U;
constexpr std::uint32_t kCPUBitNeon = 1U << 4U;

[[nodiscard]] std::uint32_t PackCPUFeatures(CPUFeatureSet f) noexcept
{
    return (f.sse2 ? kCPUBitSse2 : 0U) | (f.sse4_1 ? kCPUBitSse41 : 0U) |
           (f.avx2 ? kCPUBitAvx2 : 0U) | (f.fma ? kCPUBitFma : 0U) | (f.neon ? kCPUBitNeon : 0U);
}

[[nodiscard]] CPUFeatureSet UnpackCPUFeatures(std::uint32_t bits) noexcept
{
    return CPUFeatureSet{
        .sse2 = (bits & kCPUBitSse2) != 0U,
        .sse4_1 = (bits & kCPUBitSse41) != 0U,
        .avx2 = (bits & kCPUBitAvx2) != 0U,
        .fma = (bits & kCPUBitFma) != 0U,
        .neon = (bits & kCPUBitNeon) != 0U,
    };
}

[[nodiscard]] CPUFeatureSet FallbackCPUFeatures() noexcept
{
    CPUFeatureSet f{};
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    f.sse2 = __builtin_cpu_supports("sse2") != 0;
    f.sse4_1 = __builtin_cpu_supports("sse4.1") != 0;
    f.avx2 = __builtin_cpu_supports("avx2") != 0;
    f.fma = __builtin_cpu_supports("fma") != 0;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int leaf0[4]{};
    __cpuid(leaf0, 0);
    const int max_leaf = leaf0[0];
    if (max_leaf >= 1)
    {
        int leaf1[4]{};
        __cpuid(leaf1, 1);
        constexpr int kEdxSse2Bit = 1 << 26;
        constexpr int kEcxFmaBit = 1 << 12;
        constexpr int kEcxSse41Bit = 1 << 19;
        constexpr int kEcxOsxsaveBit = 1 << 27;
        constexpr int kEcxAvxBit = 1 << 28;
        f.sse2 = (leaf1[3] & kEdxSse2Bit) != 0;
        f.sse4_1 = (leaf1[2] & kEcxSse41Bit) != 0;
        const bool osxsave_avx =
            (leaf1[2] & (kEcxOsxsaveBit | kEcxAvxBit)) == (kEcxOsxsaveBit | kEcxAvxBit);
        if (osxsave_avx)
        {
            constexpr unsigned long long kXcr0SseAvxMask = (1ULL << 1U) | (1ULL << 2U);
            if ((_xgetbv(0) & kXcr0SseAvxMask) == kXcr0SseAvxMask)
            {
                f.fma = (leaf1[2] & kEcxFmaBit) != 0;
                if (max_leaf >= 7)
                {
                    int leaf7[4]{};
                    __cpuidex(leaf7, 7, 0);
                    constexpr int kEbxAvx2Bit = 1 << 5;
                    f.avx2 = (leaf7[1] & kEbxAvx2Bit) != 0;
                }
            }
        }
    }
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    f.sse2 = true;
#endif
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    f.neon = true;
#endif
    return f;
}

std::atomic<std::uint32_t>& CPUFeatureBitsStore() noexcept
{
    static std::atomic<std::uint32_t> s_bits{PackCPUFeatures(FallbackCPUFeatures())};
    return s_bits;
}

std::atomic<std::uint32_t>& CPUFeatureGenerationStore() noexcept
{
    static std::atomic<std::uint32_t> s_gen{1U};
    return s_gen;
}

std::atomic<int>& SystemRamMiBStore() noexcept
{
    static std::atomic<int> s_mib{0};
    return s_mib;
}

} // namespace

void SetSystemRamMiB(int mib) noexcept
{
    SystemRamMiBStore().store(mib > 0 ? mib : 0, std::memory_order_release);
}

int SystemRamMiB() noexcept
{
    return SystemRamMiBStore().load(std::memory_order_acquire);
}

void SetCPUFeatures(CPUFeatureSet features) noexcept
{
    CPUFeatureBitsStore().store(PackCPUFeatures(features), std::memory_order_release);
    CPUFeatureGenerationStore().fetch_add(1U, std::memory_order_acq_rel);
}

std::uint32_t CPUFeaturesGeneration() noexcept
{
    return CPUFeatureGenerationStore().load(std::memory_order_acquire);
}

CPUFeatureSet CPUFeatures() noexcept
{
    return UnpackCPUFeatures(CPUFeatureBitsStore().load(std::memory_order_acquire));
}

} // namespace core::os
