#include "base/fs/fs.h"
#include "base/memory/raii.h"
#include "internal.h"
#include "platform/video/video.h"
#include "platform/window/shared_library.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform::gfx
{
namespace detail
{
namespace
{

constexpr std::uint64_t kSampleNs = 500'000'000ULL;
constexpr std::uint64_t kStaleNs = 4U * kSampleNs;
constexpr float kFullPercent = 100.0F;
[[maybe_unused]] constexpr std::size_t kFdinfoBytes = 4096U;
[[maybe_unused]] constexpr std::size_t kNvmlNameBytes = 96U;

std::string_view FdinfoValue(std::string_view text, std::string_view key) noexcept
{
    for (std::size_t at = 0U; at < text.size();)
    {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::string_view line = text.substr(at, end - at);
        at = end + 1U;
        if (!line.starts_with(key) || line.size() <= key.size() || line[key.size()] != ':')
        {
            continue;
        }
        line.remove_prefix(key.size() + 1U);
        line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
        return line;
    }
    return {};
}

bool ParseCount(std::string_view value, std::uint64_t& out) noexcept
{
    return std::from_chars(value.data(), value.data() + value.size(), out).ec == std::errc{};
}

DrmBusyTotals ReadDrmTotals(std::string_view driver)
{
    DrmBusyTotals totals;
#ifdef __linux__
    std::vector<std::pair<std::string, std::uint64_t>> seen;
    seen.reserve(8U);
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
        const core::memory::UniqueFile file = core::OpenFile(
            std::filesystem::path("/proc/self/fdinfo") / it->path().filename(), "rb");
        if (!file)
        {
            continue;
        }
        std::array<char, kFdinfoBytes> buffer{};
        const std::string_view text{buffer.data(),
                                    std::fread(buffer.data(), 1U, buffer.size(), file.get())};
        const auto client = ParseDrmFdinfo(text, driver);
        if (!client)
        {
            continue;
        }
        const std::pair<std::string, std::uint64_t> key{client->device, client->client};
        if (std::ranges::find(seen, key) == seen.end())
        {
            seen.push_back(key);
            totals[client->device] += client->busy_ns;
        }
    }
#else
    (void)driver;
#endif
    return totals;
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
#ifdef _WIN32
        m_library = OpenSharedLibrary("nvml.dll", error);
#else
        m_library = OpenSharedLibrary("libnvidia-ml.so.1", error);
#endif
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

struct GPUBusyState
{
    std::uint64_t last_ns = 0U;
    std::optional<GPUBusy> cached;
    DrmBusyTotals totals;
    std::unique_ptr<NvmlDevice> nvml;
};

GPUBusyState& BusyState()
{
    static GPUBusyState s_state;
    return s_state;
}

std::optional<GPUBusy> SampleNvml(GPUBusyState& state, std::string_view renderer)
{
    if (!state.nvml)
    {
        state.nvml = std::make_unique<NvmlDevice>(renderer);
    }
    if (const auto percent = state.nvml->Percent())
    {
        return GPUBusy{.percent = *percent, .whole_device = true};
    }
    return std::nullopt;
}

}

std::optional<DrmClientBusy> ParseDrmFdinfo(std::string_view text, std::string_view driver)
{
    if (driver.empty() || FdinfoValue(text, "drm-driver") != driver)
    {
        return std::nullopt;
    }
    DrmClientBusy out;
    out.device = FdinfoValue(text, "drm-pdev");
    if (out.device.empty() || !ParseCount(FdinfoValue(text, "drm-client-id"), out.client))
    {
        return std::nullopt;
    }
    for (const std::string_view key : {"drm-engine-gfx", "drm-engine-render"})
    {
        if (ParseCount(FdinfoValue(text, key), out.busy_ns))
        {
            return out;
        }
    }
    return std::nullopt;
}

std::string_view DrmDriverFor(std::string_view sdl_driver) noexcept
{
    if (sdl_driver.find("radv") != std::string_view::npos ||
        sdl_driver.find("AMD") != std::string_view::npos)
    {
        return "amdgpu";
    }
    return sdl_driver.find("Intel") != std::string_view::npos ? "i915" : "";
}

std::optional<float> DrmBusyPercent(const DrmBusyTotals& before, const DrmBusyTotals& after,
                                    std::uint64_t wall_ns) noexcept
{
    if (wall_ns == 0U || after.size() != 1U)
    {
        return std::nullopt;
    }
    const auto& [device, busy] = *after.begin();
    const auto last = before.find(device);
    if (last == before.end() || busy < last->second)
    {
        return std::nullopt;
    }
    return std::min(static_cast<float>(busy - last->second) / static_cast<float>(wall_ns) *
                        kFullPercent,
                    kFullPercent);
}

std::optional<GPUBusy> SampleDrm(GPUBusyState& state, std::string_view driver,
                                 std::uint64_t wall_ns)
{
    auto totals = ReadDrmTotals(driver);
    const bool fresh = state.last_ns != 0U && wall_ns < kStaleNs;
    const auto percent = fresh ? DrmBusyPercent(state.totals, totals, wall_ns) : std::nullopt;
    state.totals = std::move(totals);
    if (percent)
    {
        return GPUBusy{.percent = *percent, .whole_device = false};
    }
    return std::nullopt;
}

void ResetGPUBusy()
{
    BusyState() = {};
}

}

std::optional<GPUBusy> SampleGPUBusy()
{
    SDL_GPUDevice* device = platform::gfx::detail::ActiveGPU().res.device.get();
    if (device == nullptr)
    {
        return std::nullopt;
    }
    platform::gfx::detail::GPUBusyState& state = platform::gfx::detail::BusyState();
    const std::uint64_t now = SDL_GetTicksNS();
    const std::uint64_t wall = now - state.last_ns;
    if (state.last_ns != 0U && wall < platform::gfx::detail::kSampleNs)
    {
        return state.cached;
    }
    const SDL_PropertiesID props = SDL_GetGPUDeviceProperties(device);
    const std::string_view name = SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const std::string_view driver =
        SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "");
    state.cached.reset();
    if (driver.find("NVIDIA") != std::string_view::npos)
    {
        state.cached = platform::gfx::detail::SampleNvml(state, name);
    }
    else if (const std::string_view drm = platform::gfx::detail::DrmDriverFor(driver); !drm.empty())
    {
        state.cached = platform::gfx::detail::SampleDrm(state, drm, wall);
    }
    state.last_ns = now;
    return state.cached;
}

namespace detail
{

GpuFeatureTier ClassifyGpuTier(const GpuFeatureCapabilities& caps, bool headless) noexcept
{
    if (caps.is_constrained_driver)
    {
        return GpuFeatureTier::Basic;
    }
    if (headless || caps.is_software || caps.is_handheld_apu || caps.is_low_power_igpu)
    {
        return GpuFeatureTier::Standard;
    }
    if (caps.supports_scene_depth_mrt && caps.supports_hdr_float && caps.supports_compute)
    {
        return caps.supports_msaa_4x ? GpuFeatureTier::Ultra : GpuFeatureTier::High;
    }
    return GpuFeatureTier::Standard;
}

SDL_GPUTextureFormat SelectLinearLightFormat(bool supports_hdr_float) noexcept
{
    return supports_hdr_float ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
                              : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUTextureFormat LinearLightFormat() noexcept
{
    const auto cached = ActiveGPU().res.linear_light_format;
    return cached != SDL_GPU_TEXTUREFORMAT_INVALID
               ? cached
               : SelectLinearLightFormat(ActiveGPU().present.feature_caps.supports_hdr_float);
}

SDL_GPUTextureFormat CascadeFormat() noexcept
{
    const auto& caps = ActiveGPU().present.feature_caps;
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    if ((caps.is_handheld_apu || caps.is_low_power_igpu) && caps.supports_r11g11b10_float &&
        light_fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
    {
        return SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
    }
    return light_fmt;
}

std::uint32_t DioramaFragFlagBits() noexcept
{
    const auto& present = ActiveGPU().present;
    if (!present.light_controls.diorama_details)
    {
        return 0U;
    }
    constexpr std::uint32_t kDioramaDetailsFlagBit = 1U << 20U;
    constexpr std::uint32_t kLowPowerTerrainFlagBit = 1U << 21U;
    const auto& caps = present.feature_caps;
    const bool low_power = caps.is_handheld_apu || caps.is_low_power_igpu;
    return kDioramaDetailsFlagBit | (low_power ? kLowPowerTerrainFlagBit : 0U);
}

SDL_GPUTextureFormat LightAoFormat() noexcept
{
    const auto& p = ActiveGPU().present;
    // Keep the target stable as individual emitters enter and leave view.
    const bool shafts = p.light_controls.diorama_details && !p.flash_reduction &&
                        p.light_controls.experimental_shadow_mode >= 2 &&
                        (p.radiance_cascades != 0 || p.render_overrides_scene);
    return shafts ? LinearLightFormat() : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

} // namespace detail

} // namespace platform::gfx
