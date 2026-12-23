#pragma once

#include "platform/video/video.h"

struct SDL_GPUDevice;

namespace platform
{

[[nodiscard]] SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode,
                                                   VulkanDeviceProfile* negotiated_out = nullptr);

} // namespace platform
