#include "platform/classic/audio/audio_out.h"

#include "console/spu/audio.h"
#include "console/spu/resampler.h"

#include "base/log.h"
#include "base/math.h"
#include "base/trace.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace classic_host
{
namespace
{
constexpr std::uint32_t kSampleRate = psx::kAudioSampleRate;
constexpr std::uint16_t kChannels = 2;
constexpr int kChannelsInt = 2;
constexpr int kBytesPerS16Frame = kChannelsInt * static_cast<int>(sizeof(std::int16_t));
constexpr int kBytesPerF32Frame = kChannelsInt * static_cast<int>(sizeof(float));
constexpr int kPullChunkFrames = 512;
constexpr std::uint32_t kDefaultDevFrames = 512U;

static_assert(std::atomic<bool>::is_always_lock_free,
              "audio callback requires lock-free bool atomics");

bool SDLCALL WatchAudioAppEvent(void* userdata, SDL_Event* event)
{
    return AudioOut::OnAppEventWatch(userdata, event);
}
}

void AudioStreamDeleter::operator()(SDL_AudioStream* stream) const noexcept
{
    if (stream != nullptr)
    {
        SDL_DestroyAudioStream(stream);
    }
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PullIntoStream(SDL_AudioStream* stream, int additional_amount)
{
    if (additional_amount <= 0)
    {
        return;
    }
    const bool paused = m_paused.load(std::memory_order_acquire);
    const bool speed_muted = m_speed_muted.load(std::memory_order_acquire);
    const bool frozen = paused || speed_muted;
    const float gain = frozen ? 0.0F : 1.0F;
    if (m_use_float)
    {
        PullTypedIntoStream<float>(stream, additional_amount, kBytesPerF32Frame,
                                   [&](float* p, std::uint32_t n)
                                   { m_resampler.PullFloat(p, n, frozen, gain); });
        return;
    }
    PullTypedIntoStream<std::int16_t>(stream, additional_amount, kBytesPerS16Frame,
                                      [&](std::int16_t* p, std::uint32_t n)
                                      { m_resampler.Pull(p, n, frozen, gain); });
}

template <typename Sample, typename PullFn>
void AudioOut::PullTypedIntoStream(SDL_AudioStream* stream, int additional_amount, int frame_bytes,
                                   PullFn pull)
{
    int frames_needed = core::CeilDiv(additional_amount, frame_bytes);
    m_resampler.ReserveCallbackFrames(static_cast<std::uint32_t>(frames_needed));
    std::array<Sample, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    while (frames_needed > 0)
    {
        const int chunk = std::min(frames_needed, kPullChunkFrames);
        pull(out.data(), static_cast<std::uint32_t>(chunk));
        if (!SDL_PutAudioStreamData(stream, out.data(), chunk * frame_bytes))
        {
            break;
        }
        frames_needed -= chunk;
    }
}

bool AudioOut::HandleAppEvent(std::uint32_t event_type)
{
    if (event_type == SDL_EVENT_TERMINATING)
    {
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event_type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (!m_in_background.exchange(true, std::memory_order_acq_rel))
        {
            m_resume_after_background.store(!m_paused.load(std::memory_order_acquire),
                                            std::memory_order_release);
        }
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        m_in_background.store(false, std::memory_order_release);
        if (m_resume_after_background.exchange(false, std::memory_order_acq_rel))
        {
            SetPaused(false);
        }
    }
    return true;
}

void AudioOut::OnPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                              [[maybe_unused]] int total_amount)
{
    if (auto* self = static_cast<AudioOut*>(userdata))
    {
        self->PullIntoStream(stream, additional_amount);
    }
}

bool AudioOut::OnAppEventWatch(void* userdata, void* event_ptr)
{
    if (auto* self = static_cast<AudioOut*>(userdata); self != nullptr && event_ptr != nullptr)
    {
        return self->HandleAppEvent(static_cast<const SDL_Event*>(event_ptr)->type);
    }
    return true;
}

bool AudioOut::OpenStream()
{
    constexpr SDL_AudioDeviceID kDev = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioSpec dev_spec{};
    int dev_frames = 0;
    if (!SDL_GetAudioDeviceFormat(kDev, &dev_spec, &dev_frames))
    {
        dev_spec.freq = static_cast<int>(kSampleRate);
        dev_frames = static_cast<int>(kDefaultDevFrames);
    }
    const std::uint32_t out_freq =
        dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : kSampleRate;
    const std::uint32_t out_frames =
        dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
    m_resampler.Configure(out_freq, out_frames);
    m_use_float = SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == SDL_AUDIO_UNKNOWN;
    const SDL_AudioSpec spec{
        .format = m_use_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = static_cast<int>(out_freq),
    };
    m_stream.reset(SDL_OpenAudioDeviceStream(kDev, &spec, &AudioOut::OnPullCallback, this));
    if (!m_stream)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return false;
    }
    if (!m_paused.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(m_stream.get()))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    return true;
}

bool AudioOut::Open()
{
    if (m_initialized)
    {
        return true;
    }
    const bool initialized_here =
        SDL_WasInit(SDL_INIT_AUDIO) == 0U && SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0U)
    {
        core::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    if (!OpenStream())
    {
        if (initialized_here)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return false;
    }
    m_event_watch_installed = SDL_AddEventWatch(WatchAudioAppEvent, this);
    m_initialized = true;
    return true;
}

void AudioOut::Close()
{
    if (m_event_watch_installed)
    {
        SDL_RemoveEventWatch(WatchAudioAppEvent, this);
        m_event_watch_installed = false;
    }
    m_stream.reset();
    m_use_float = false;
    m_paused.store(false, std::memory_order_release);
    m_speed_muted.store(false, std::memory_order_release);
    m_in_background.store(false, std::memory_order_release);
    m_resume_after_background.store(false, std::memory_order_release);
    m_initialized = false;
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned ff_substeps)
{
    if (!m_stream || m_paused.load(std::memory_order_acquire) || stereo_samples.empty())
    {
        return;
    }
    const auto frames = static_cast<std::uint32_t>(stereo_samples.size() / kChannels);
    if (frames == 0U)
    {
        return;
    }
    const int mode = m_ff_audio_mode.load(std::memory_order_relaxed);
    const bool silence = ff_substeps == 0U || (ff_substeps > 1U && mode == 2);
    if (silence)
    {
        if (!m_speed_muted.exchange(true, std::memory_order_acq_rel))
        {
            CORE_TRACE_EVENT("audio_silence", "factor={} mode={}", ff_substeps, mode);
        }
        return;
    }
    if (m_speed_muted.exchange(false, std::memory_order_acq_rel))
    {
        m_resampler.Flush();
        CORE_TRACE_EVENT("audio_resume", "factor={} mode={}", ff_substeps, mode);
    }
    if (ff_substeps > 1U)
    {
        if (mode == 0)
        {
            (void)m_resampler.PushTimeStretched(stereo_samples.data(), frames, ff_substeps);
        }
        else
        {
            (void)m_resampler.PushDecimated(stereo_samples.data(), frames, ff_substeps);
        }
        return;
    }
    m_resampler.Push(stereo_samples.data(), frames);
}

void AudioOut::SetFastForwardAudio(int mode) noexcept
{
    const int clamped = core::Clamp(mode, 0, 2);
    if (m_ff_audio_mode.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "fast_forward_audio={}", clamped);
    }
}

void AudioOut::SetPaused(bool paused)
{
    const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (m_stream)
    {
        if (paused && !prev)
        {
            (void)SDL_PauseAudioStreamDevice(m_stream.get());
        }
        else if (prev && !paused)
        {
            m_resampler.ArmSmoothRamp();
            (void)SDL_ResumeAudioStreamDevice(m_stream.get());
        }
    }
    else if (prev && !paused)
    {
        m_resampler.ArmSmoothRamp();
    }
}

psx::AudioStats AudioOut::Stats() const
{
    const psx::ResamplerStats rs = m_resampler.Stats();
    return psx::AudioStats{
        .ring_fill_ms = rs.ring_fill_ms,
        .ring_fill_pct = rs.ring_fill_pct,
        .hardware_period_ms = rs.hardware_period_ms,
        .total_latency_ms = rs.total_latency_ms,
        .target_fill_ms = rs.target_fill_ms,
        .drc_ratio = rs.drc_ratio,
        .spu_pull_us = 0.0F,
        .device_sample_rate = m_resampler.DeviceFreq(),
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .active_voices = 0U,
    };
}

}
