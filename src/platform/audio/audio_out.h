#pragma once

#include "console/spu/audio.h"

#include "platform/audio/null_audio.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform::audio
{

class ToneFilter
{
public:
    void Configure(std::uint32_t rate) noexcept;
    template <typename Sample> void Apply(std::span<Sample> stereo, int character) noexcept;

private:
    std::array<float, 2> m_low_state{};
    std::array<float, 2> m_high_state{};
    float m_low_alpha = 0.0F;
    float m_high_alpha = 0.0F;
    float m_low_mix = 0.0F;
    float m_high_mix = 0.0F;
};

class AudioOut final : public IAudioOutput
{
public:
    AudioOut();
    ~AudioOut() override;

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;
    AudioOut(AudioOut&&) = delete;
    AudioOut& operator=(AudioOut&&) = delete;

    bool Open() override;
    void Close() override;

    void PushVBlank(std::span<const std::int16_t> stereo_samples,
                    double ff_substeps = 1.0) override;
    // 0 = pitch-preserving time stretch, 1 = pitch-shifted decimation, 2 = mute.
    void SetFastForwardAudio(int mode) noexcept override;
    void PlayUISfx(std::span<const std::int16_t> stereo_pcm, int sample_rate, float gain) override;

    void SetVolume(float volume) override;
    void SetLatencyTargetMs(int target_ms) override;
    void SetMuted(bool muted) override;
    void SetOutputMuted(bool muted) override;
    [[nodiscard]] bool IsOutputMuted() const;
    void SetPaused(bool paused) override;
    [[nodiscard]] bool IsPaused() const;
    void SetLowPassEnabled(bool enabled) override;
    void SetCharacter(int mode) noexcept override;
    [[nodiscard]] bool IsLowPassEnabled() const noexcept;
    void SetDeviceName(std::string_view name) override;
    [[nodiscard]] const std::string& DeviceName() const noexcept;

    [[nodiscard]] static std::vector<std::string> PlaybackDevices();
    void ArmSmoothRamp() override;
    void RequestRefill() noexcept;
    void Flush() override;
    void SetStepStats(float step_us, std::uint32_t active_voices) override;
    [[nodiscard]] psx::AudioStats Stats() const override;

    static bool OnAppEventWatch(void* userdata, void* event_ptr);
    static void OnPullCallback(void* userdata, void* stream, int additional_amount,
                               int total_amount);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] float LowPassAlphaForRate(std::uint32_t sample_rate) noexcept;
void ApplyAudioLowPassFloat(std::span<float> stereo, float alpha,
                            std::array<float, 2>& state) noexcept;
void ApplyAudioLowPassS16(std::span<std::int16_t> stereo, float alpha,
                          std::array<float, 2>& state) noexcept;

} // namespace platform::audio
