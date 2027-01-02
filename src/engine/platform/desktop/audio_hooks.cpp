#include "engine/platform/audio/audio_platform_hooks.h"

#include <optional>

namespace platform::audio::detail
{

void RegisterActiveAudioBridge([[maybe_unused]] PlatformAudioBridge* bridge) {}

void UnregisterActiveAudioBridge([[maybe_unused]] PlatformAudioBridge* bridge) {}

std::optional<std::uint32_t> PendingWorkletSampleRate() noexcept
{
    return std::nullopt;
}

} // namespace platform::audio::detail
