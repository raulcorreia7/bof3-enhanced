#pragma once

#include "console/spu/audio.h"
#include "console/spu/resampler.h"

#include "base/raii.h"
#include "platform/audio/null_audio.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform::audio
{

struct AudioStreamDeleter
{
    void operator()(void* stream) const noexcept;
};

using UniqueAudioStream = core::UniqueHandle<void, AudioStreamDeleter>;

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
    AudioOut() = default;
    ~AudioOut() override;

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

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

    void SetCharacter(int mode) noexcept override
    {
        m_character.store(mode, std::memory_order_relaxed);
    }

    [[nodiscard]] bool IsLowPassEnabled() const noexcept;
    void SetDeviceName(std::string_view name) override;

    [[nodiscard]] const std::string& DeviceName() const noexcept { return m_device_name; }

    [[nodiscard]] static std::vector<std::string> PlaybackDevices();
    void ArmSmoothRamp() override;

    void RequestRefill() noexcept { m_resampler.RequestRefill(); }

    void Flush() override;
    void SetStepStats(float step_us, std::uint32_t active_voices) override;
    [[nodiscard]] psx::AudioStats Stats() const override;

    static bool OnAppEventWatch(void* userdata, void* event_ptr);
    static void OnPullCallback(void* userdata, void* stream, int additional_amount,
                               int total_amount);

private:
    bool OpenStream();
    bool PrepareSpeedMode(double ff_substeps, int mode);
    void PullIntoStream(void* stream, int additional_amount);
    template <typename Sample, typename PullFn, typename MixFn>
    void PullTypedIntoStream(void* stream, int additional_amount, int frame_bytes, PullFn pull,
                             MixFn mix_sfx_fn, bool low_pass);
    void MixUISfxFloat(std::span<float> stereo, bool muted) noexcept;
    void MixUISfxS16(std::span<std::int16_t> stereo, bool muted) noexcept;
    void RecoverForegroundStream();
    void RecoverDefaultDeviceIfLost();
    bool HandleAppEvent(std::uint32_t event_type);

    struct UISfxState
    {
        std::vector<std::int16_t> pcm;
        double pos = 0.0;
        double step = 1.0;
        float gain = 1.0F;
        bool active = false;
    };

    std::mutex m_stream_mutex;
    UniqueAudioStream m_stream;
    std::string m_device_name;
    std::array<float, 2> m_lp_state{0.0F, 0.0F};
    float m_lp_alpha = 1.0F;
    float m_lp_mix = 0.0F;
    std::optional<int> m_latency_target_ms;
    std::uint32_t m_out_rate = psx::kAudioSampleRate;
    bool m_use_float = false;
    bool m_event_watch_installed = false;
    bool m_initialized = false;

    static constexpr std::size_t kMaxUiSfxVoices = 4U;
    std::mutex m_ui_sfx_mutex;
    std::array<UISfxState, kMaxUiSfxVoices> m_ui_sfx{};
    std::size_t m_ui_sfx_next = 0U;

    std::atomic<float> m_volume{1.0F};
    std::atomic<bool> m_muted{false};
    std::atomic<bool> m_output_muted{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_speed_muted{false};
    std::atomic<int> m_ff_audio_mode{0};
    std::atomic<bool> m_low_pass{false};
    std::atomic<int> m_character{0};
    ToneFilter m_tone;
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_resume_after_background{false};
    std::atomic<float> m_last_step_us{0.0F};
    std::atomic<std::uint32_t> m_active_voices{0U};

    psx::AudioRingResampler m_resampler;
};

[[nodiscard]] float LowPassAlphaForRate(std::uint32_t sample_rate) noexcept;
void ApplyAudioLowPassFloat(std::span<float> stereo, float alpha,
                            std::array<float, 2>& state) noexcept;
void ApplyAudioLowPassS16(std::span<std::int16_t> stereo, float alpha,
                          std::array<float, 2>& state) noexcept;

} // namespace platform::audio
