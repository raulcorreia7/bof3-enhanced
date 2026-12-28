#pragma once

#include "platform/video/video.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace platform::gfx::detail
{

class IGpuBusyProbe
{
public:
    virtual ~IGpuBusyProbe() = default;
    [[nodiscard]] virtual std::optional<GPUBusy> Sample(std::string_view adapter_name,
                                                        std::string_view driver_name,
                                                        std::uint64_t wall_ns, bool fresh) = 0;
    virtual void Reset() noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IGpuBusyProbe> CreateOsGpuBusyProbe();

} // namespace platform::gfx::detail
