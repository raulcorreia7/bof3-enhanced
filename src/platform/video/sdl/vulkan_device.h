#pragma once

#include "platform/api/video_types.h"

#include <span>

struct SDL_GPUDevice;

namespace platform::gfx
{

namespace detail
{
[[nodiscard]] std::span<const VulkanDeviceProfile> VulkanFallbackProfiles(bool is_android) noexcept;
} // namespace detail

[[nodiscard]] SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode,
                                                   VulkanDeviceProfile* negotiated_out = nullptr);

} // namespace platform::gfx
