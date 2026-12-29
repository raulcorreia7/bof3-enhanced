#include "engine/core/fs/fs.h"
#include "engine/platform/video/gpu_busy_probe.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform::gfx::detail
{
namespace
{

struct DrmPollSample
{
    DrmBusyTotals busy;
    DrmBusyTotals total_cycles;
};

std::vector<std::string> ReadDrmFdinfoTexts()
{
    constexpr std::size_t kFdinfoBytes = 4096U;
    std::vector<std::string> texts;
    std::error_code error;
    for (std::filesystem::directory_iterator it("/proc/self/fd", error), end; !error && it != end;
         it.increment(error))
    {
        std::error_code link_error;
        const auto target = std::filesystem::read_symlink(it->path(), link_error);
        if (link_error || !target.native().starts_with("/dev/dri/"))
        {
            continue;
        }
        const std::filesystem::path fdinfo_path =
            std::filesystem::path("/proc/self/fdinfo") / it->path().filename();
        if (auto text = core::fs::ReadTextFile(fdinfo_path, nullptr, kFdinfoBytes);
            text && !text->empty())
        {
            texts.push_back(std::move(*text));
        }
    }
    return texts;
}

DrmPollSample ReadDrmTotals(std::string_view driver)
{
    DrmPollSample sample;
    constexpr std::size_t kMaxClients = 16U;
    std::array<std::pair<std::string, std::uint64_t>, kMaxClients> seen{};
    std::size_t seen_count = 0U;
    for (const std::string& text : ReadDrmFdinfoTexts())
    {
        const auto client = ParseDrmFdinfo(text, driver);
        if (!client)
        {
            continue;
        }
        bool duplicate = false;
        for (std::size_t i = 0U; i < seen_count; ++i)
        {
            if (seen[i].first == client->device && seen[i].second == client->client)
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
        {
            if (seen_count < kMaxClients)
            {
                seen[seen_count++] = {client->device, client->client};
            }
            sample.busy[client->device] += client->busy_ns;
            if (client->total_cycles > 0U)
            {
                sample.total_cycles[client->device] += client->total_cycles;
            }
        }
    }
    return sample;
}

class LinuxGpuBusyProbe final : public IGpuBusyProbe
{
public:
    [[nodiscard]] std::optional<GPUBusy> Sample(std::string_view adapter_name,
                                                std::string_view driver_name, std::uint64_t wall_ns,
                                                bool fresh) override
    {
        if (driver_name.find("NVIDIA") != std::string_view::npos)
        {
            if (!m_nvml)
            {
                m_nvml = std::make_unique<NvmlDevice>(adapter_name, "libnvidia-ml.so.1");
            }
            if (const auto percent = m_nvml->Percent())
            {
                return GPUBusy{.percent = *percent, .whole_device = true};
            }
            return std::nullopt;
        }
        const std::string_view drm = DrmDriverFor(driver_name);
        if (drm.empty())
        {
            return std::nullopt;
        }
        auto sample = ReadDrmTotals(drm);
        std::optional<float> percent;
        if (fresh)
        {
            if (sample.total_cycles.size() == 1U && sample.busy.size() == 1U)
            {
                const auto& [dev, cur_total] = *sample.total_cycles.begin();
                const auto prev_total = m_total_cycles.find(dev);
                if (prev_total != m_total_cycles.end() && cur_total > prev_total->second)
                {
                    percent = DrmBusyPercent(m_totals, sample.busy, cur_total - prev_total->second);
                }
            }
            else
            {
                percent = DrmBusyPercent(m_totals, sample.busy, wall_ns);
            }
        }
        m_totals = std::move(sample.busy);
        m_total_cycles = std::move(sample.total_cycles);
        if (percent)
        {
            return GPUBusy{.percent = *percent, .whole_device = false};
        }
        return std::nullopt;
    }

    void Reset() noexcept override
    {
        m_totals.clear();
        m_total_cycles.clear();
        m_nvml.reset();
    }

private:
    DrmBusyTotals m_totals;
    DrmBusyTotals m_total_cycles;
    std::unique_ptr<NvmlDevice> m_nvml;
};

} // namespace

std::unique_ptr<IGpuBusyProbe> CreateOsGpuBusyProbe()
{
    return std::make_unique<LinuxGpuBusyProbe>();
}

} // namespace platform::gfx::detail
