#include "platform/audio/audio_out.h"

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
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace platform::audio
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
constexpr float kLowPassCutoffHz = 8000.0F;
constexpr float kLowPassMixStep = 1.0F / 64.0F;
constexpr float kMinS16Float = -32768.0F;
constexpr float kMaxS16Float = 32767.0F;
constexpr double kTimeStretchRatioEpsilon = psx::AudioRingResampler::kTimeStretchRatioEpsilon;
constexpr double kUnityRatio = 1.0;
constexpr int kFastForwardAudioTimeStretch =
    static_cast<int>(psx::FastForwardAudioMode::TimeStretch);
constexpr int kFastForwardAudioMute = static_cast<int>(psx::FastForwardAudioMode::Mute);

static_assert(std::atomic<bool>::is_always_lock_free,
              "audio callback requires lock-free bool atomics");

template <typename Sample> Sample LowPassSample(float blended) noexcept
{
    if constexpr (std::is_same_v<Sample, std::int16_t>)
    {
        return static_cast<Sample>(core::Clamp(blended, kMinS16Float, kMaxS16Float));
    }
    else
    {
        return blended;
    }
}

template <typename Sample>
void ApplyLowPass(std::span<Sample> stereo, float alpha, std::array<float, 2>& state,
                  float target_mix, float& mix) noexcept
{
    if (stereo.size() < kChannels || (target_mix == 0.0F && mix == 0.0F))
    {
        return;
    }
    if (mix == 0.0F)
    {
        state = {static_cast<float>(stereo[0]), static_cast<float>(stereo[1])};
    }
    for (std::size_t i = 0U; i + 1U < stereo.size(); i += kChannels)
    {
        mix = core::MoveTowards(mix, target_mix, kLowPassMixStep);
        if (mix == 0.0F)
        {
            break;
        }
        for (std::size_t ch = 0U; ch < kChannels; ++ch)
        {
            const auto dry = static_cast<float>(stereo[i + ch]);
            state[ch] += alpha * (dry - state[ch]);
            const float blended = std::lerp(dry, state[ch], mix);
            stereo[i + ch] = LowPassSample<Sample>(blended);
        }
    }
}

SDL_AudioDeviceID ResolvePlaybackDeviceID(std::string_view device_name)
{
    if (device_name.empty())
    {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    if (devices == nullptr)
    {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    for (int i = 0; i < count; ++i)
    {
        const char* name = SDL_GetAudioDeviceName(devices[i]);
        if (name != nullptr && std::string_view(name) == device_name)
        {
            found = devices[i];
            break;
        }
    }
    SDL_free(devices);
    if (found == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
    {
        core::Log::Warn("audio", R"(playback device "{}" not found; using system default)",
                        device_name);
    }
    return found;
}

bool SDLCALL WatchAudioAppEvent(void* userdata, SDL_Event* event)
{
    return AudioOut::OnAppEventWatch(userdata, event);
}

} // namespace

void AudioStreamDeleter::operator()(void* stream) const noexcept
{
    if (stream != nullptr)
    {
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(stream));
    }
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PullIntoStream(void* stream, int additional_amount)
{
    if (additional_amount <= 0)
    {
        return;
    }
    const bool paused = m_paused.load(std::memory_order_acquire);
    const bool speed_muted = m_speed_muted.load(std::memory_order_acquire);
    const bool muted =
        m_muted.load(std::memory_order_acquire) || m_output_muted.load(std::memory_order_acquire);
    const bool frozen = paused || speed_muted;
    const float target_gain = (frozen || muted) ? 0.0F : m_volume.load(std::memory_order_acquire);
    const bool low_pass = m_low_pass.load(std::memory_order_relaxed);
    if (m_use_float)
    {
        PullTypedIntoStream<float>(
            stream, additional_amount, kBytesPerF32Frame,
            [&](float* p, std::uint32_t n) { m_resampler.PullFloat(p, n, frozen, target_gain); },
            [&](std::span<float> s) { MixUISfxFloat(s, muted); }, low_pass);
        return;
    }
    PullTypedIntoStream<std::int16_t>(
        stream, additional_amount, kBytesPerS16Frame,
        [&](std::int16_t* p, std::uint32_t n) { m_resampler.Pull(p, n, frozen, target_gain); },
        [&](std::span<std::int16_t> s) { MixUISfxS16(s, muted); }, low_pass);
}

template <typename Sample, typename PullFn, typename MixFn>
void AudioOut::PullTypedIntoStream(void* stream, int additional_amount, int frame_bytes,
                                   PullFn pull, MixFn mix_sfx_fn, bool low_pass)
{
    int frames_needed = core::CeilDiv(additional_amount, frame_bytes);
    // The device consumes this whole request even when we mix it in small batches.
    m_resampler.ReserveCallbackFrames(static_cast<std::uint32_t>(frames_needed));
    std::array<Sample, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    const float target_mix = low_pass ? 1.0F : 0.0F;
    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        const std::span<Sample> chunk(out.data(), static_cast<std::size_t>(batch) * kChannels);
        pull(out.data(), static_cast<std::uint32_t>(batch));
        ApplyLowPass(chunk, m_lp_alpha, m_lp_state, target_mix, m_lp_mix);
        m_tone.Apply(chunk, m_character.load(std::memory_order_relaxed));
        mix_sfx_fn(chunk);
        SDL_PutAudioStreamData(static_cast<SDL_AudioStream*>(stream), out.data(),
                               batch * frame_bytes);
        frames_needed -= batch;
    }
}

void AudioOut::PlayUISfx(std::span<const std::int16_t> stereo_pcm, int sample_rate, float gain)
{
    if (stereo_pcm.size() < kChannels || sample_rate <= 0 || gain <= 0.0F)
    {
        return;
    }
    std::vector<std::int16_t> staged(stereo_pcm.begin(), stereo_pcm.end());
    {
        const std::scoped_lock lock(m_ui_sfx_mutex);
        std::size_t slot = m_ui_sfx_next;
        for (std::size_t i = 0U; i < m_ui_sfx.size(); ++i)
        {
            if (!m_ui_sfx[i].active)
            {
                slot = i;
                break;
            }
        }
        UISfxState& v = m_ui_sfx[slot];
        v.pcm.swap(staged);
        v.pos = 0.0;
        v.step = static_cast<double>(sample_rate) /
                 static_cast<double>(m_out_rate > 0U ? m_out_rate : kSampleRate);
        v.gain = std::clamp(gain, 0.0F, 1.0F);
        v.active = true;
        m_ui_sfx_next = (slot + 1U) % m_ui_sfx.size();
    }
    if (m_stream && !m_in_background.load(std::memory_order_acquire))
    {
        (void)SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get()));
    }
}

void AudioOut::MixUISfxFloat(std::span<float> stereo, bool muted) noexcept
{
    constexpr float kInvS16Scale = 1.0F / 32768.0F;
    const std::unique_lock lock(m_ui_sfx_mutex, std::try_to_lock);
    if (!lock.owns_lock())
    {
        return;
    }
    const std::size_t dst_frames = stereo.size() / kChannels;
    for (UISfxState& v : m_ui_sfx)
    {
        if (!v.active)
        {
            continue;
        }
        const std::size_t src_frames = v.pcm.size() / kChannels;
        if (src_frames == 0U)
        {
            v.active = false;
            continue;
        }
        const float scale = v.gain * kInvS16Scale;
        for (std::size_t i = 0U; i < dst_frames; ++i)
        {
            const auto idx = static_cast<std::size_t>(v.pos);
            if (idx >= src_frames)
            {
                v.active = false;
                break;
            }
            if (!muted)
            {
                const auto next = std::min(idx + 1U, src_frames - 1U);
                const auto frac = static_cast<float>(v.pos - static_cast<double>(idx));
                for (std::size_t ch = 0U; ch < kChannels; ++ch)
                {
                    const auto s0 = static_cast<float>(v.pcm[(idx * kChannels) + ch]);
                    const auto s1 = static_cast<float>(v.pcm[(next * kChannels) + ch]);
                    const float mixed =
                        stereo[(i * kChannels) + ch] + ((s0 + ((s1 - s0) * frac)) * scale);
                    stereo[(i * kChannels) + ch] = std::clamp(mixed, -1.0F, 1.0F);
                }
            }
            v.pos += v.step;
        }
    }
}

void AudioOut::MixUISfxS16(std::span<std::int16_t> stereo, bool muted) noexcept
{
    constexpr float kMinS16 = -32768.0F;
    constexpr float kMaxS16 = 32767.0F;
    const std::unique_lock lock(m_ui_sfx_mutex, std::try_to_lock);
    if (!lock.owns_lock())
    {
        return;
    }
    const std::size_t dst_frames = stereo.size() / kChannels;
    for (UISfxState& v : m_ui_sfx)
    {
        if (!v.active)
        {
            continue;
        }
        const std::size_t src_frames = v.pcm.size() / kChannels;
        if (src_frames == 0U)
        {
            v.active = false;
            continue;
        }
        for (std::size_t i = 0U; i < dst_frames; ++i)
        {
            const auto idx = static_cast<std::size_t>(v.pos);
            if (idx >= src_frames)
            {
                v.active = false;
                break;
            }
            if (!muted)
            {
                const auto next = std::min(idx + 1U, src_frames - 1U);
                const auto frac = static_cast<float>(v.pos - static_cast<double>(idx));
                for (std::size_t ch = 0U; ch < kChannels; ++ch)
                {
                    const auto s0 = static_cast<float>(v.pcm[(idx * kChannels) + ch]);
                    const auto s1 = static_cast<float>(v.pcm[(next * kChannels) + ch]);
                    const float mixed = static_cast<float>(stereo[(i * kChannels) + ch]) +
                                        ((s0 + ((s1 - s0) * frac)) * v.gain);
                    stereo[(i * kChannels) + ch] =
                        static_cast<std::int16_t>(std::clamp(mixed, kMinS16, kMaxS16));
                }
            }
            v.pos += v.step;
        }
    }
}

void AudioOut::RecoverForegroundStream()
{
    SetPaused(false);
    const std::scoped_lock lock(m_stream_mutex);
    if (m_initialized && !m_output_muted.load(std::memory_order_acquire) &&
        (!m_stream || !SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get()))))
    {
        m_stream.reset();
        (void)OpenStream();
    }
}

void AudioOut::RecoverDefaultDeviceIfLost()
{
    const std::scoped_lock lock(m_stream_mutex);
    if (m_initialized && m_device_name.empty() && !m_output_muted.load(std::memory_order_acquire) &&
        !m_stream)
    {
        (void)OpenStream();
    }
}

bool AudioOut::HandleAppEvent(std::uint32_t event_type)
{
    if (event_type == SDL_EVENT_TERMINATING)
    {
        SetPaused(true);
        return true;
    }
    if (event_type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
        event_type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (!m_in_background.exchange(true, std::memory_order_acq_rel))
        {
            m_resume_after_background.store(!IsPaused(), std::memory_order_release);
        }
        SetPaused(true);
        return true;
    }
    if (event_type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        m_in_background.store(false, std::memory_order_release);
        if (m_resume_after_background.exchange(false, std::memory_order_acq_rel))
        {
            RecoverForegroundStream();
        }
        return true;
    }
    if ((event_type == SDL_EVENT_AUDIO_DEVICE_REMOVED ||
         event_type == SDL_EVENT_AUDIO_DEVICE_ADDED) &&
        !m_in_background.load(std::memory_order_acquire))
    {
        RecoverDefaultDeviceIfLost();
    }
    return true;
}

void AudioOut::OnPullCallback(void* userdata, void* stream, int additional_amount,
                              [[maybe_unused]] int total_amount)
{
    if (auto* self = static_cast<AudioOut*>(userdata))
    {
        self->PullIntoStream(stream, additional_amount);
    }
}

namespace
{
void SdlPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                     int total_amount)
{
    AudioOut::OnPullCallback(userdata, stream, additional_amount, total_amount);
}
} // namespace

bool AudioOut::OnAppEventWatch(void* userdata, void* event_ptr)
{
    if (auto* self = static_cast<AudioOut*>(userdata); self != nullptr && event_ptr != nullptr)
    {
        return self->HandleAppEvent(static_cast<const SDL_Event*>(event_ptr)->type);
    }
    return true;
}

const SDL_AudioSpec* ResolvePreferredStreamSpec(SDL_AudioDeviceID dev_id,
                                                SDL_AudioSpec& desired) noexcept
{
    SDL_AudioSpec preferred{};
    if (!SDL_GetAudioDeviceFormat(dev_id, &preferred, nullptr) || preferred.freq <= 0)
    {
        return nullptr;
    }
    // Match the hardware sink's native sample rate (e.g. 48 kHz on PipeWire/WASAPI/CoreAudio)
    // so the OS mixer does not add a second resampler stage on top of AudioRingResampler.
    const bool pref_float =
        SDL_AUDIO_ISFLOAT(preferred.format) || preferred.format == SDL_AUDIO_UNKNOWN;
    desired = {
        .format = pref_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = preferred.freq,
    };
    return &desired;
}

bool AudioOut::OpenStream()
{
    const SDL_AudioDeviceID dev_id = ResolvePlaybackDeviceID(m_device_name);
    SDL_AudioSpec desired{};
    const SDL_AudioSpec* desired_ptr = ResolvePreferredStreamSpec(dev_id, desired);
    m_stream.reset(SDL_OpenAudioDeviceStream(dev_id, desired_ptr, &SdlPullCallback, this));
    if (!m_stream)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return false;
    }
    // The device is paused here. Read its negotiated period before filling the host ring.
    SDL_AudioSpec dev_spec{};
    int dev_frames = 0;
    const SDL_AudioDeviceID opened_device =
        SDL_GetAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get()));
    (void)SDL_GetAudioDeviceFormat(opened_device, &dev_spec, &dev_frames);
    const std::uint32_t out_freq =
        dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : kSampleRate;
    const std::uint32_t out_frames =
        dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
    const bool use_float =
        SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == SDL_AUDIO_UNKNOWN;
    const SDL_AudioSpec spec{
        .format = use_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = static_cast<int>(out_freq),
    };
    if (!SDL_SetAudioStreamFormat(static_cast<SDL_AudioStream*>(m_stream.get()), &spec, nullptr))
    {
        core::Log::Error("audio", "failed to set SDL audio stream format: {}", SDL_GetError());
        m_stream.reset();
        return false;
    }
    m_out_rate = out_freq;
    m_resampler.Configure(out_freq, out_frames);
    if (m_latency_target_ms)
    {
        m_resampler.SetLatencyTargetMs(*m_latency_target_ms);
    }
    m_lp_alpha = LowPassAlphaForRate(out_freq);
    m_tone.Configure(out_freq);
    m_lp_state = {0.0F, 0.0F};
    m_lp_mix = 0.0F;
    m_use_float = use_float;
    if (!m_paused.load(std::memory_order_acquire) &&
        !SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get())))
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
    if (m_output_muted.load(std::memory_order_acquire))
    {
        m_initialized = true;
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
    {
        const std::scoped_lock lock(m_stream_mutex);
        m_stream.reset();
    }
    m_use_float = false;
    m_paused.store(false, std::memory_order_release);
    m_speed_muted.store(false, std::memory_order_release);
    m_in_background.store(false, std::memory_order_release);
    m_resume_after_background.store(false, std::memory_order_release);
    m_last_step_us.store(0.0F, std::memory_order_release);
    m_active_voices.store(0U, std::memory_order_release);
    m_initialized = false;
}

bool AudioOut::PrepareSpeedMode(double ff_substeps, int mode)
{
    const bool silence =
        ff_substeps <= 0.0 ||
        (ff_substeps > (kUnityRatio + kTimeStretchRatioEpsilon) && mode == kFastForwardAudioMute);
    if (silence)
    {
        // Uncapped/loading turbo cannot follow real time, and Mute is the explicit
        // fast-forward policy: fade out and discard stale pre-speed audio.
        if (!m_speed_muted.exchange(true, std::memory_order_acq_rel))
        {
            CORE_TRACE_EVENT("audio_silence", "factor={:.3f} mode={}", ff_substeps, mode);
        }
        return false;
    }
    if (m_speed_muted.exchange(false, std::memory_order_acq_rel))
    {
        // Keep the resampler history and prefill only a short recovery window
        // instead of flushing to ~50ms of silence.
        m_resampler.RequestRecovery();
        CORE_TRACE_EVENT("audio_resume", "factor={:.3f} mode={}", ff_substeps, mode);
    }
    return true;
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, double ff_substeps)
{
    const std::scoped_lock lock(m_stream_mutex);
    if (!m_stream || m_paused.load(std::memory_order_acquire) || stereo_samples.empty())
    {
        return;
    }
    const auto frames = static_cast<std::uint32_t>(stereo_samples.size() / kChannels);
    const int mode = m_ff_audio_mode.load(std::memory_order_relaxed);
    if (frames == 0U || !PrepareSpeedMode(ff_substeps, mode))
    {
        return;
    }
    if (ff_substeps > (kUnityRatio + kTimeStretchRatioEpsilon))
    {
        if (mode == kFastForwardAudioTimeStretch)
        {
            (void)m_resampler.PushTimeStretched(stereo_samples.data(), frames, ff_substeps);
        }
        else
        {
            (void)m_resampler.PushPitchShifted(stereo_samples.data(), frames, ff_substeps);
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

void AudioOut::SetVolume(float volume)
{
    const float clamped = core::Clamp(volume, 0.0F, 1.0F);
    if (m_volume.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "volume={:.3f}", clamped);
    }
}

void AudioOut::SetLatencyTargetMs(int target_ms)
{
    m_latency_target_ms = target_ms;
    m_resampler.SetLatencyTargetMs(target_ms);
    CORE_TRACE_EVENT("audio_param", "latency_ms={} target_fill_ms={:.2f}", target_ms,
                     m_resampler.Stats().target_fill_ms);
}

void AudioOut::SetMuted(bool muted)
{
    if (m_muted.exchange(muted, std::memory_order_acq_rel) != muted)
    {
        CORE_TRACE_EVENT("audio_param", "muted={}", muted ? 1 : 0);
    }
}

void AudioOut::SetOutputMuted(bool muted)
{
    if (m_output_muted.exchange(muted, std::memory_order_acq_rel) != muted)
    {
        CORE_TRACE_EVENT("audio_param", "output_muted={}", muted ? 1 : 0);
    }
}

bool AudioOut::IsOutputMuted() const
{
    return m_output_muted.load(std::memory_order_acquire);
}

void AudioOut::SetPaused(bool paused)
{
    const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (prev == paused)
    {
        return;
    }
    CORE_TRACE_EVENT("audio_param", "paused={}", paused ? 1 : 0);
    m_resampler.RequestRefill();
    const std::scoped_lock lock(m_stream_mutex);
    if (!m_stream)
    {
        return;
    }
    if (paused)
    {
        (void)SDL_PauseAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get()));
        return;
    }
    (void)SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_stream.get()));
}

bool AudioOut::IsPaused() const
{
    return m_paused.load(std::memory_order_acquire);
}

void AudioOut::SetLowPassEnabled(bool enabled)
{
    m_low_pass.store(enabled, std::memory_order_relaxed);
}

bool AudioOut::IsLowPassEnabled() const noexcept
{
    return m_low_pass.load(std::memory_order_relaxed);
}

void AudioOut::SetDeviceName(std::string_view name)
{
    const std::scoped_lock lock(m_stream_mutex);
    if (m_device_name == name)
    {
        return;
    }
    m_device_name.assign(name);
    CORE_TRACE_EVENT("audio_param", "device={}", name);
    if (m_initialized && !m_output_muted.load(std::memory_order_acquire))
    {
        m_stream.reset();
        (void)OpenStream();
    }
}

std::vector<std::string> AudioOut::PlaybackDevices()
{
    std::vector<std::string> out;
    const bool initialized_here =
        SDL_WasInit(SDL_INIT_AUDIO) == 0U && SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0U)
    {
        return out;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    if (devices == nullptr)
    {
        if (initialized_here)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return out;
    }
    out.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i)
    {
        if (const char* name = SDL_GetAudioDeviceName(devices[i]); name != nullptr && *name != '\0')
        {
            out.emplace_back(name);
        }
    }
    SDL_free(devices);
    if (initialized_here)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    return out;
}

static float FilterAlpha(std::uint32_t sample_rate, float frequency) noexcept
{
    const float rate = static_cast<float>(std::max(sample_rate, 1U));
    const float cutoff = std::min(frequency, rate * 0.5F);
    // Place the digital filter's -3 dB point at the cutoff for each output rate.
    const float sine = std::sin(std::numbers::pi_v<float> * cutoff / rate);
    constexpr float kTwice = 2.0F;
    return (kTwice * sine) / (std::sqrt(1.0F + (sine * sine)) + sine);
}

float LowPassAlphaForRate(std::uint32_t sample_rate) noexcept
{
    return FilterAlpha(sample_rate, kLowPassCutoffHz);
}

void ToneFilter::Configure(std::uint32_t rate) noexcept
{
    constexpr float kLowShelfHz = 140.0F;
    constexpr float kHighShelfHz = 5500.0F;
    m_low_alpha = FilterAlpha(rate, kLowShelfHz);
    m_high_alpha = FilterAlpha(rate, kHighShelfHz);
    m_low_state = {};
    m_high_state = {};
    m_low_mix = 0.0F;
    m_high_mix = 0.0F;
}

template <typename Sample>
static Sample StudioShelfSample(Sample input, float& low_state, float& high_state, float low_alpha,
                                float high_alpha, float low_mix, float high_mix) noexcept
{
    const auto dry = static_cast<float>(input);
    low_state += low_alpha * (dry - low_state);
    high_state += high_alpha * (dry - high_state);
    const float shaped = dry + (low_mix * low_state) + (high_mix * (dry - high_state));
    constexpr float kPeak = std::is_same_v<Sample, float> ? 1.0F : -kMinS16Float;
    const float norm = shaped / kPeak;
    const float limited = (std::abs(norm) > 0.85F) ? (std::tanh(norm) * kPeak) : shaped;
    return LowPassSample<Sample>(limited);
}

template <typename Sample> void ToneFilter::Apply(std::span<Sample> stereo, int character) noexcept
{
    // Character 0: transparent bypass; 1 (Warm): rich 140Hz low + gentle high rolloff;
    // 2 (Clear): punchy low body + airy 5.5kHz presence shelf.
    constexpr std::array<float, 3> kLowTargets{0.0F, 0.22F, 0.10F};
    constexpr std::array<float, 3> kHighTargets{0.0F, -0.28F, 0.20F};
    constexpr float kStep = 1.0F / 512.0F;
    const auto mode = static_cast<std::size_t>(character);
    const float low_target = mode < kLowTargets.size() ? kLowTargets[mode] : 0.0F;
    const float high_target = mode < kHighTargets.size() ? kHighTargets[mode] : 0.0F;
    if (stereo.size() < kChannels ||
        (low_target == 0.0F && high_target == 0.0F && m_low_mix == 0.0F && m_high_mix == 0.0F))
    {
        return;
    }
    if (m_low_mix == 0.0F && m_high_mix == 0.0F)
    {
        m_low_state = {static_cast<float>(stereo[0]), static_cast<float>(stereo[1])};
        m_high_state = m_low_state;
    }
    for (std::size_t i = 0; i + 1U < stereo.size(); i += kChannels)
    {
        m_low_mix = core::MoveTowards(m_low_mix, low_target, kStep);
        m_high_mix = core::MoveTowards(m_high_mix, high_target, kStep);
        for (std::size_t ch = 0; ch < kChannels; ++ch)
        {
            stereo[i + ch] = StudioShelfSample(stereo[i + ch], m_low_state[ch], m_high_state[ch],
                                               m_low_alpha, m_high_alpha, m_low_mix, m_high_mix);
        }
    }
}

template void ToneFilter::Apply(std::span<float>, int) noexcept;
template void ToneFilter::Apply(std::span<std::int16_t>, int) noexcept;

void ApplyAudioLowPassFloat(std::span<float> stereo, float alpha,
                            std::array<float, 2>& state) noexcept
{
    float mix = 1.0F;
    ApplyLowPass(stereo, alpha, state, 1.0F, mix);
}

void ApplyAudioLowPassS16(std::span<std::int16_t> stereo, float alpha,
                          std::array<float, 2>& state) noexcept
{
    float mix = 1.0F;
    ApplyLowPass(stereo, alpha, state, 1.0F, mix);
}

void AudioOut::ArmSmoothRamp()
{
    m_resampler.ArmSmoothRamp();
}

void AudioOut::Flush()
{
    m_resampler.Flush();
    const std::scoped_lock lock(m_stream_mutex);
    if (m_stream)
    {
        (void)SDL_ClearAudioStream(static_cast<SDL_AudioStream*>(m_stream.get()));
    }
}

void AudioOut::SetStepStats(float step_us, std::uint32_t active_voices)
{
    m_last_step_us.store(step_us, std::memory_order_release);
    m_active_voices.store(active_voices, std::memory_order_release);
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
        .spu_pull_us = m_last_step_us.load(std::memory_order_acquire),
        .device_sample_rate = m_resampler.DeviceFreq(),
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .dropped_frames = rs.dropped_frames,
        .active_voices = m_active_voices.load(std::memory_order_acquire),
    };
}

} // namespace platform::audio
