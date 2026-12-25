#pragma once

#include "base/os/cpu.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace platform::gfx
{

enum class SimdIsa : std::uint8_t
{
    Scalar = 0U,
    Sse = 1U,
    Avx2 = 2U,
    Neon = 3U,
};

template <bool RequireSse41 = false> [[nodiscard]] inline SimdIsa SelectSimdIsa() noexcept
{
    const core::CPUFeatureSet cpu = core::CPUFeatures();
#if defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
    if (cpu.avx2)
    {
        return SimdIsa::Avx2;
    }
    if constexpr (RequireSse41)
    {
        if (cpu.sse4_1)
        {
            return SimdIsa::Sse;
        }
    }
    else if (cpu.sse2)
    {
        return SimdIsa::Sse;
    }
    return SimdIsa::Scalar;
#elif defined(__ARM_NEON)
    return cpu.neon ? SimdIsa::Neon : SimdIsa::Scalar;
#else
    (void)cpu;
    return SimdIsa::Scalar;
#endif
}

template <bool RequireSse41, typename Kernels>
[[nodiscard]] inline const Kernels& ActiveSimdKernel(const std::array<Kernels, 4>& table) noexcept
{
    static std::atomic<std::uint32_t> s_gen{0U};
    static std::atomic<SimdIsa> s_isa{SimdIsa::Scalar};
    const std::uint32_t gen = core::CPUFeaturesGeneration();
    if (gen != s_gen.load(std::memory_order_acquire)) [[unlikely]]
    {
        s_isa.store(SelectSimdIsa<RequireSse41>(), std::memory_order_release);
        s_gen.store(gen, std::memory_order_release);
    }
    return table[static_cast<std::size_t>(s_isa.load(std::memory_order_acquire))];
}

} // namespace platform::gfx
