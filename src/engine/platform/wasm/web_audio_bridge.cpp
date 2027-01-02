#include "engine/platform/audio/audio_platform_hooks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <emscripten/emscripten.h>
#include <mutex>
#include <optional>

namespace platform::audio::detail
{
namespace
{

std::mutex s_bridge_mutex;
PlatformAudioBridge* s_active_bridge = nullptr;
std::atomic<bool> s_worklet_requested{false};
std::atomic<std::uint32_t> s_worklet_rate{kWebDefaultSampleRate};
std::array<float, static_cast<std::size_t>(kWebPullMaxFrames) * kBridgeChannels> s_pull_scratch{};

} // namespace

void RegisterActiveAudioBridge(PlatformAudioBridge* bridge)
{
    const std::scoped_lock lock(s_bridge_mutex);
    s_active_bridge = bridge;
}

void UnregisterActiveAudioBridge(PlatformAudioBridge* bridge)
{
    const std::scoped_lock lock(s_bridge_mutex);
    if (s_active_bridge == bridge)
    {
        s_active_bridge = nullptr;
    }
}

std::optional<std::uint32_t> PendingWorkletSampleRate() noexcept
{
    if (!s_worklet_requested.load(std::memory_order_acquire))
    {
        return std::nullopt;
    }
    return s_worklet_rate.load(std::memory_order_acquire);
}

} // namespace platform::audio::detail

extern "C"
{
    EMSCRIPTEN_KEEPALIVE int engine_web_audio_enable_worklet(std::uint32_t sample_rate)
    {
        namespace detail = platform::audio::detail;
        const std::uint32_t clamped =
            std::clamp(sample_rate > 0U ? sample_rate : detail::kWebDefaultSampleRate,
                       detail::kWebMinSampleRate, detail::kWebMaxSampleRate);
        detail::s_worklet_rate.store(clamped, std::memory_order_release);
        detail::s_worklet_requested.store(true, std::memory_order_release);
        const std::scoped_lock lock(detail::s_bridge_mutex);
        if (detail::s_active_bridge != nullptr)
        {
            detail::s_active_bridge->ConfigureWorklet(clamped);
        }
        return 1;
    }

    EMSCRIPTEN_KEEPALIVE int engine_web_audio_worklet_active()
    {
        namespace detail = platform::audio::detail;
        const std::scoped_lock lock(detail::s_bridge_mutex);
        return (detail::s_active_bridge != nullptr && detail::s_active_bridge->IsWorkletActive())
                   ? 1
                   : 0;
    }

    EMSCRIPTEN_KEEPALIVE std::uint32_t engine_web_audio_sample_rate()
    {
        namespace detail = platform::audio::detail;
        const std::scoped_lock lock(detail::s_bridge_mutex);
        if (detail::s_active_bridge != nullptr)
        {
            const std::uint32_t rate = detail::s_active_bridge->OutputSampleRate();
            if (rate > 0U)
            {
                return rate;
            }
        }
        return detail::s_worklet_rate.load(std::memory_order_acquire);
    }

    EMSCRIPTEN_KEEPALIVE float* engine_web_audio_scratch_ptr()
    {
        return platform::audio::detail::s_pull_scratch.data();
    }

    EMSCRIPTEN_KEEPALIVE std::uint32_t engine_web_audio_ready_frames()
    {
        namespace detail = platform::audio::detail;
        const std::scoped_lock lock(detail::s_bridge_mutex);
        return detail::s_active_bridge != nullptr ? detail::s_active_bridge->ReadyWorkletFrames()
                                                  : 0U;
    }

    EMSCRIPTEN_KEEPALIVE std::uint32_t engine_web_audio_pull_f32(std::uint32_t max_frames)
    {
        namespace detail = platform::audio::detail;
        const std::scoped_lock lock(detail::s_bridge_mutex);
        if (detail::s_active_bridge == nullptr)
        {
            return 0U;
        }
        return detail::s_active_bridge->PullWorkletFloat(detail::s_pull_scratch.data(), max_frames);
    }

} // extern "C"
