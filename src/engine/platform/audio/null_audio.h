#pragma once

#include "compat/psx/spu/audio.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace platform::audio
{

// Minimal audio output contract for swappable host/headless audio backends.
class IAudioOutput
{
public:
    virtual ~IAudioOutput() = default;

    virtual bool Open() = 0;
    virtual void Close() = 0;
    virtual void PushVBlank(std::span<const std::int16_t> stereo_samples,
                            double ff_substeps = 1.0) = 0;

    virtual void SetFastForwardAudio(int /*mode*/) noexcept {}

    virtual void PlayUISfx(std::span<const std::int16_t> /*stereo_pcm*/, int /*sample_rate*/,
                           float /*gain*/)
    {
    }

    virtual void SetVolume(float volume) = 0;

    virtual void SetDuckGain(float /*gain*/) noexcept {}

    virtual void SetLatencyTargetMs(int /*target_ms*/) {}

    virtual void SetMuted(bool muted) = 0;

    virtual void SetOutputMuted(bool /*muted*/) {}

    virtual void SetPaused(bool paused) = 0;

    virtual void SetLowPassEnabled(bool /*enabled*/) {}

    virtual void SetCharacter(int /*mode*/) noexcept {}

    virtual void SetDeviceName(std::string_view /*name*/) {}

    virtual void ArmSmoothRamp() {}

    virtual void Flush() = 0;

    virtual void SetStepStats(float /*step_us*/, std::uint32_t /*active_voices*/) {}

    [[nodiscard]] virtual psx::AudioStats Stats() const = 0;
};

// Zero-SDL3 no-op audio sink for headless CI and backend swappability tests.
class NullAudioOutput final : public IAudioOutput
{
public:
    bool Open() override
    {
        m_open = true;
        return true;
    }

    void Close() override { m_open = false; }

    void PushVBlank(std::span<const std::int16_t> stereo_samples,
                    double /*ff_substeps*/ = 1.0) override
    {
        m_pushed_frames += stereo_samples.size() / 2U;
    }

    void SetVolume(float volume) override { m_volume = volume; }

    void SetMuted(bool muted) override { m_muted = muted; }

    void SetPaused(bool paused) override { m_paused = paused; }

    void Flush() override { ++m_flushes; }

    [[nodiscard]] psx::AudioStats Stats() const override
    {
        return psx::AudioStats{.device_sample_rate = psx::kAudioSampleRate};
    }

    [[nodiscard]] bool IsOpen() const noexcept { return m_open; }

    [[nodiscard]] std::uint64_t PushedFrames() const noexcept { return m_pushed_frames; }

    [[nodiscard]] std::uint64_t FlushCount() const noexcept { return m_flushes; }

    [[nodiscard]] float Volume() const noexcept { return m_volume; }

    [[nodiscard]] bool IsMuted() const noexcept { return m_muted; }

    [[nodiscard]] bool IsPaused() const noexcept { return m_paused; }

private:
    bool m_open = false;
    bool m_muted = false;
    bool m_paused = false;
    float m_volume = 1.0F;
    std::uint64_t m_pushed_frames = 0U;
    std::uint64_t m_flushes = 0U;
};

} // namespace platform::audio
