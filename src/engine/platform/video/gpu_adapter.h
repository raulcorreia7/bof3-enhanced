#pragma once

#include "engine/platform/api/video_types.h"

#include <span>

namespace platform::gfx
{

namespace detail
{
[[nodiscard]] std::span<const VulkanDeviceProfile> VulkanFallbackProfiles(bool is_android) noexcept;
} // namespace detail

[[nodiscard]] GpuAdapterClass ClassifyGpuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsHandheldApuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsLowPowerIgpuAdapter(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsHandheldGpuHost(const char* name, const char* driver) noexcept;
[[nodiscard]] bool IsGamescopeOrHandheldSession() noexcept;

} // namespace platform::gfx
