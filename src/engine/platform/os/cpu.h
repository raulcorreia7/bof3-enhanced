#pragma once

#include <cstdint>

namespace core::os
{

struct CPUFeatureSet
{
    bool sse2 = false;
    bool sse4_1 = false;
    bool avx2 = false;
    bool fma = false;
    bool neon = false;
};

void SetSystemRamMiB(int mib) noexcept;
[[nodiscard]] int SystemRamMiB() noexcept;
void SetCPUFeatures(CPUFeatureSet features) noexcept;
[[nodiscard]] std::uint32_t CPUFeaturesGeneration() noexcept;
[[nodiscard]] CPUFeatureSet CPUFeatures() noexcept;

} // namespace core::os

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using os::CPUFeatures;
using os::CPUFeatureSet;
using os::CPUFeaturesGeneration;
using os::SetCPUFeatures;
using os::SetSystemRamMiB;
using os::SystemRamMiB;
} // namespace core
