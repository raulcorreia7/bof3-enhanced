#include "engine/platform/video/gpu_busy_probe.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace platform::gfx::detail
{
namespace
{

class Win32GpuBusyProbe final : public IGpuBusyProbe
{
public:
    [[nodiscard]] std::optional<GPUBusy> Sample(std::string_view adapter_name,
                                                std::string_view driver_name, std::uint64_t,
                                                bool) override
    {
        if (driver_name.find("NVIDIA") == std::string_view::npos)
        {
            return std::nullopt;
        }
        if (!m_nvml)
        {
            m_nvml = std::make_unique<NvmlDevice>(adapter_name, "nvml.dll");
        }
        if (const auto percent = m_nvml->Percent())
        {
            return GPUBusy{.percent = *percent, .whole_device = true};
        }
        return std::nullopt;
    }

    void Reset() noexcept override { m_nvml.reset(); }

private:
    std::unique_ptr<NvmlDevice> m_nvml;
};

} // namespace

std::unique_ptr<IGpuBusyProbe> CreateOsGpuBusyProbe()
{
    return std::make_unique<Win32GpuBusyProbe>();
}

} // namespace platform::gfx::detail
