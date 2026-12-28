#include "engine/platform/video/gpu_busy_probe.h"

#include <memory>

namespace platform::gfx::detail
{

std::unique_ptr<IGpuBusyProbe> CreateOsGpuBusyProbe()
{
    return nullptr;
}

} // namespace platform::gfx::detail
