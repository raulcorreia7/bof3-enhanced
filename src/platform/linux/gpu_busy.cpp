#include "base/os/os.h"
#include "platform/video/gpu_busy_probe.h"
#include "platform/video/sdl/internal.h"
#include "platform/window/shared_library.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx::detail
{
namespace
{

constexpr float kFullPercent = 100.0F;
constexpr std::size_t kNvmlNameBytes = 96U;

struct DrmPollSample
{
    DrmBusyTotals busy;
    DrmBusyTotals total_cycles;
};

DrmPollSample ReadDrmTotals(std::string_view driver)
{
    DrmPollSample sample;
    constexpr std::size_t kMaxClients = 16U;
    std::array<std::pair<std::string, std::uint64_t>, kMaxClients> seen{};
    std::size_t seen_count = 0U;
    for (const std::string& text : core::ReadDrmFdinfoTexts())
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

struct NvmlUtilization
{
    unsigned gpu = 0;
    unsigned memory = 0;
};

class NvmlDevice
{
public:
    NvmlDevice(const NvmlDevice&) = delete;
    NvmlDevice& operator=(const NvmlDevice&) = delete;

    ~NvmlDevice()
    {
        if (m_shutdown != nullptr)
        {
            m_shutdown();
        }
        CloseSharedLibrary(m_library);
    }

    explicit NvmlDevice(std::string_view renderer)
    {
        if (Open())
        {
            Select(renderer);
        }
    }

    [[nodiscard]] std::optional<float> Percent() const noexcept
    {
        NvmlUtilization use{};
        if (m_device == nullptr || m_rates(m_device, &use) != 0)
        {
            return std::nullopt;
        }
        return std::min(static_cast<float>(use.gpu), kFullPercent);
    }

private:
    using Rates = int (*)(void*, NvmlUtilization*);

    template <typename Fn> [[nodiscard]] Fn Load(const char* symbol) const
    {
        std::string error;
        return reinterpret_cast<Fn>(FindSharedLibraryFunction(m_library, symbol, error));
    }

    [[nodiscard]] bool Open()
    {
        using Init = int (*)();
        std::string error;
        m_library = OpenSharedLibrary("libnvidia-ml.so.1", error);
        if (m_library == nullptr)
        {
            return false;
        }
        const auto init = Load<Init>("nvmlInit_v2");
        const auto shutdown = Load<Init>("nvmlShutdown");
        m_rates = Load<Rates>("nvmlDeviceGetUtilizationRates");
        if (init == nullptr || shutdown == nullptr || m_rates == nullptr || init() != 0)
        {
            return false;
        }
        m_shutdown = shutdown;
        return true;
    }

    void Select(std::string_view renderer)
    {
        using Count = int (*)(unsigned*);
        using Handle = int (*)(unsigned, void**);
        using Name = int (*)(void*, char*, unsigned);
        const auto count = Load<Count>("nvmlDeviceGetCount_v2");
        const auto handle = Load<Handle>("nvmlDeviceGetHandleByIndex_v2");
        const auto name = Load<Name>("nvmlDeviceGetName");
        unsigned devices = 0U;
        if (count == nullptr || handle == nullptr || name == nullptr || count(&devices) != 0)
        {
            return;
        }
        unsigned matches = 0U;
        for (unsigned i = 0U; i < devices; ++i)
        {
            void* device = nullptr;
            std::array<char, kNvmlNameBytes> label{};
            if (handle(i, &device) == 0 &&
                name(device, label.data(), static_cast<unsigned>(label.size())) == 0 &&
                (devices == 1U || renderer == label.data()))
            {
                m_device = device;
                ++matches;
            }
        }
        if (matches != 1U)
        {
            m_device = nullptr;
        }
    }

    void* m_library = nullptr;
    int (*m_shutdown)() = nullptr;
    Rates m_rates = nullptr;
    void* m_device = nullptr;
};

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
                m_nvml = std::make_unique<NvmlDevice>(adapter_name);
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
