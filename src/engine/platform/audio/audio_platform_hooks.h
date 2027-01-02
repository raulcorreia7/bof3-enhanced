#pragma once

#include <cstdint>
#include <optional>

namespace platform::audio::detail
{

inline constexpr std::uint16_t kBridgeChannels = 2U;
inline constexpr std::uint32_t kWebMinSampleRate = 8000U;
inline constexpr std::uint32_t kWebMaxSampleRate = 192000U;
inline constexpr std::uint32_t kWebDefaultSampleRate = 48000U;
inline constexpr std::uint32_t kWebPullMaxFrames = 4096U;

struct PlatformAudioBridge
{
    virtual ~PlatformAudioBridge() = default;
    virtual void ConfigureWorklet(std::uint32_t sample_rate) = 0;
    [[nodiscard]] virtual bool IsWorkletActive() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t OutputSampleRate() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t ReadyWorkletFrames() = 0;
    [[nodiscard]] virtual std::uint32_t PullWorkletFloat(float* dst, std::uint32_t max_frames) = 0;
    virtual void SetAndroidFocusState(int state) = 0;
};

void RegisterActiveAudioBridge(PlatformAudioBridge* bridge);
void UnregisterActiveAudioBridge(PlatformAudioBridge* bridge);
[[nodiscard]] std::optional<std::uint32_t> PendingWorkletSampleRate() noexcept;

} // namespace platform::audio::detail
