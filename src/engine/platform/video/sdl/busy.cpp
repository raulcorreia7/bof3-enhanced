#include "engine/core/math/math.h"
#include "engine/platform/video/gpu_busy_probe.h"
#include "engine/platform/video/video.h"
#include "internal.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace platform::gfx
{
namespace detail
{
namespace
{

constexpr std::uint64_t kSampleNs = 500'000'000ULL;
constexpr std::uint64_t kStaleNs = 4U * kSampleNs;
constexpr float kFullPercent = 100.0F;

std::string_view FdinfoValue(std::string_view text, std::string_view key) noexcept
{
    for (std::size_t at = 0U; at < text.size();)
    {
        const std::size_t end = core::math::Min(text.find('\n', at), text.size());
        std::string_view line = text.substr(at, end - at);
        at = end + 1U;
        if (!line.starts_with(key) || line.size() <= key.size() || line[key.size()] != ':')
        {
            continue;
        }
        line.remove_prefix(key.size() + 1U);
        line.remove_prefix(core::math::Min(line.find_first_not_of(" \t"), line.size()));
        return line;
    }
    return {};
}

bool ParseCount(std::string_view value, std::uint64_t& out) noexcept
{
    return std::from_chars(value.data(), value.data() + value.size(), out).ec == std::errc{};
}

struct GPUBusyState
{
    std::uint64_t last_ns = 0U;
    std::optional<GPUBusy> cached;
    std::unique_ptr<IGpuBusyProbe> probe;
    bool probe_initialized = false;
};

GPUBusyState& BusyState()
{
    static GPUBusyState s_state;
    return s_state;
}

} // namespace

std::optional<DrmClientBusy> ParseDrmFdinfo(std::string_view text, std::string_view driver)
{
    if (driver.empty())
    {
        return std::nullopt;
    }
    const std::string_view fd_driver = FdinfoValue(text, "drm-driver");
    const bool driver_match = fd_driver == driver || (driver == "i915" && fd_driver == "xe");
    if (!driver_match)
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
    if (ParseCount(FdinfoValue(text, "drm-cycles-rcs"), out.busy_ns) &&
        ParseCount(FdinfoValue(text, "drm-total-cycles-rcs"), out.total_cycles) &&
        out.total_cycles > 0U)
    {
        return out;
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
    return core::math::Min(static_cast<float>(busy - last->second) / static_cast<float>(wall_ns) *
                               kFullPercent,
                           kFullPercent);
}

void ResetGPUBusy()
{
    auto& state = BusyState();
    state.last_ns = 0U;
    state.cached.reset();
    if (state.probe)
    {
        state.probe->Reset();
    }
}

} // namespace detail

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
    if (!state.probe_initialized)
    {
        state.probe = platform::gfx::detail::CreateOsGpuBusyProbe();
        state.probe_initialized = true;
    }
    state.cached.reset();
    if (state.probe)
    {
        const SDL_PropertiesID props = SDL_GetGPUDeviceProperties(device);
        const std::string_view name =
            SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_NAME_STRING, "");
        const std::string_view driver =
            SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "");
        const bool fresh = state.last_ns != 0U && wall < platform::gfx::detail::kStaleNs;
        state.cached = state.probe->Sample(name, driver, wall, fresh);
    }
    state.last_ns = now;
    return state.cached;
}

} // namespace platform::gfx
