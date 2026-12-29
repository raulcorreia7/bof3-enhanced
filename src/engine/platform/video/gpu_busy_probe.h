#pragma once

#include "engine/platform/api/video_types.h"
#include "engine/platform/window/shared_library.h"

#include <ankerl/unordered_dense.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace platform::gfx::detail
{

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

    NvmlDevice(std::string_view renderer, const char* library_name)
    {
        if (Open(library_name))
        {
            Select(renderer);
        }
    }

    [[nodiscard]] std::optional<float> Percent() const noexcept
    {
        constexpr float kFullPercent = 100.0F;
        Utilization use{};
        if (m_device == nullptr || m_rates(m_device, &use) != 0)
        {
            return std::nullopt;
        }
        const float pct = static_cast<float>(use.gpu);
        return pct < kFullPercent ? pct : kFullPercent;
    }

private:
    struct Utilization
    {
        unsigned gpu = 0;
        unsigned memory = 0;
    };

    using Rates = int (*)(void*, Utilization*);

    template <typename Fn> [[nodiscard]] Fn Load(const char* symbol) const
    {
        std::string error;
        return reinterpret_cast<Fn>(FindSharedLibraryFunction(m_library, symbol, error));
    }

    [[nodiscard]] bool Open(const char* library_name)
    {
        using Init = int (*)();
        std::string error;
        m_library = OpenSharedLibrary(library_name, error);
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
        constexpr std::size_t kNvmlNameBytes = 96U;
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

struct DrmClientBusy
{
    std::string device;
    std::uint64_t client = 0;
    std::uint64_t busy_ns = 0;
    std::uint64_t total_cycles = 0;
};

using DrmBusyTotals = ankerl::unordered_dense::map<std::string, std::uint64_t>;
[[nodiscard]] std::optional<DrmClientBusy> ParseDrmFdinfo(std::string_view text,
                                                          std::string_view driver);
[[nodiscard]] std::string_view DrmDriverFor(std::string_view sdl_driver) noexcept;
[[nodiscard]] std::optional<float> DrmBusyPercent(const DrmBusyTotals& before,
                                                  const DrmBusyTotals& after,
                                                  std::uint64_t wall_ns) noexcept;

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
