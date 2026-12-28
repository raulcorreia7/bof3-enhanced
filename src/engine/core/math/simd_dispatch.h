#pragma once

#include "engine/platform/os/cpu.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace core::math
{

enum class SimdIsa : std::uint8_t
{
    Scalar = 0U,
    Sse2 = 1U,
    Ssse3 = 2U,
    Avx2 = 3U,
    Avx2Fma = 4U,
    Neon = 5U,
};

inline constexpr std::size_t kSimdIsaCount = 6U;

[[nodiscard]] inline SimdIsa SelectSimdIsa() noexcept
{
    const core::os::CPUFeatureSet cpu = core::os::CPUFeatures();
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86) ||             \
    defined(__SSE2__)
    if (cpu.avx2 && cpu.fma)
    {
        return SimdIsa::Avx2Fma;
    }
    if (cpu.avx2)
    {
        return SimdIsa::Avx2;
    }
    if (cpu.sse4_1)
    {
        return SimdIsa::Ssse3;
    }
    if (cpu.sse2)
    {
        return SimdIsa::Sse2;
    }
    return SimdIsa::Scalar;
#elif defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    return cpu.neon ? SimdIsa::Neon : SimdIsa::Scalar;
#else
    (void)cpu;
    return SimdIsa::Scalar;
#endif
}

[[nodiscard]] inline SimdIsa ActiveSimdIsa() noexcept
{
    static std::atomic<std::uint32_t> s_gen{0U};
    static std::atomic<std::uint8_t> s_isa{static_cast<std::uint8_t>(SimdIsa::Scalar)};
    const std::uint32_t gen = core::os::CPUFeaturesGeneration();
    if (s_gen.load(std::memory_order_acquire) != gen)
    {
        const SimdIsa selected = SelectSimdIsa();
        s_isa.store(static_cast<std::uint8_t>(selected), std::memory_order_relaxed);
        s_gen.store(gen, std::memory_order_release);
        return selected;
    }
    return static_cast<SimdIsa>(s_isa.load(std::memory_order_relaxed));
}

template <typename Kernels>
[[nodiscard]] inline const Kernels&
ActiveSimdKernel(const std::array<Kernels, kSimdIsaCount>& table) noexcept
{
    return table[static_cast<std::size_t>(ActiveSimdIsa())];
}

} // namespace core::math

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using math::ActiveSimdIsa;
using math::ActiveSimdKernel;
using math::kSimdIsaCount;
using math::SelectSimdIsa;
using math::SimdIsa;
} // namespace core
