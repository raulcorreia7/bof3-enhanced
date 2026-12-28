#include "platform/audio/audio_out.h"

#include "console/spu/audio.h"
#include "console/spu/resampler.h"

#include "base/log/log.h"
#include "base/log/trace.h"
#include "base/math/math.h"
#include "base/memory/raii.h"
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
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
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

struct SdlFreeDeleter
{
    void operator()(void* ptr) const noexcept
    {
        if (ptr != nullptr)
        {
            SDL_free(ptr);
        }
    }
};

using UniqueDeviceList = core::memory::UniqueHandle<SDL_AudioDeviceID, SdlFreeDeleter>;

struct AudioStreamDeleter
{
    void operator()(void* stream) const noexcept
    {
        if (stream != nullptr)
        {
            SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(stream));
        }
    }
};

using UniqueAudioStream = core::memory::UniqueHandle<void, AudioStreamDeleter>;

struct UISfxState
{
    std::vector<std::int16_t> pcm;
    double pos = 0.0;
    double step = 1.0;
    float gain = 1.0F;
    bool active = false;
};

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
    const UniqueDeviceList devices(SDL_GetAudioPlaybackDevices(&count));
    if (!devices)
    {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    for (int i = 0; i < count; ++i)
    {
        const char* name = SDL_GetAudioDeviceName(devices.get()[i]);
        if (name != nullptr && std::string_view(name) == device_name)
        {
            found = devices.get()[i];
            break;
        }
    }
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

void SdlPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                     int total_amount)
{
    AudioOut::OnPullCallback(userdata, stream, additional_amount, total_amount);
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

template <typename Voice, typename MixSampleFn>
void MixSingleUISfxVoice(Voice& v, std::size_t dst_frames, std::size_t channels, bool muted,
                         MixSampleFn&& mix_sample) noexcept
{
    if (!v.active)
    {
        return;
    }
    const std::size_t src_frames = v.pcm.size() / channels;
    if (src_frames == 0U)
    {
        v.active = false;
        return;
    }
    for (std::size_t i = 0U; i < dst_frames; ++i)
    {
        const auto idx = static_cast<std::size_t>(v.pos);
        if (idx >= src_frames)
        {
            v.active = false;
            return;
        }
        if (!muted)
        {
            const auto next = std::min(idx + 1U, src_frames - 1U);
            const auto frac = static_cast<float>(v.pos - static_cast<double>(idx));
            for (std::size_t ch = 0U; ch < channels; ++ch)
            {
                const auto s0 = static_cast<float>(v.pcm[(idx * channels) + ch]);
                const auto s1 = static_cast<float>(v.pcm[(next * channels) + ch]);
                mix_sample((i * channels) + ch, s0 + ((s1 - s0) * frac));
            }
        }
        v.pos += v.step;
    }
}

float FilterAlpha(std::uint32_t sample_rate, float frequency) noexcept
{
    const float rate = static_cast<float>(std::max(sample_rate, 1U));
    const float cutoff = std::min(frequency, rate * 0.5F);
    // Place the digital filter's -3 dB point at the cutoff for each output rate.
    const float sine = std::sin(std::numbers::pi_v<float> * cutoff / rate);
    constexpr float kTwice = 2.0F;
    return (kTwice * sine) / (std::sqrt(1.0F + (sine * sine)) + sine);
}

template <typename Sample>
Sample StudioShelfSample(Sample input, float& low_state, float& high_state, float low_alpha,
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

} // namespace

struct AudioOut::Impl
{
    static constexpr std::size_t kMaxUISfxVoices = 4U;

    std::mutex stream_mutex;
    std::string device_name;
    std::array<float, 2> lp_state{0.0F, 0.0F};
    float lp_alpha = 1.0F;
    float lp_mix = 0.0F;
    std::optional<int> latency_target_ms;
    std::uint32_t out_rate = psx::kAudioSampleRate;
    bool use_float = false;
    bool event_watch_installed = false;
    bool initialized = false;

    std::mutex ui_sfx_mutex;
    std::array<UISfxState, kMaxUISfxVoices> ui_sfx{};
    std::size_t ui_sfx_next = 0U;
    std::atomic<std::uint8_t> ui_sfx_active_count{0U};

    std::atomic<float> volume{1.0F};
    std::atomic<bool> muted{false};
    std::atomic<bool> output_muted{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> speed_muted{false};
    std::atomic<int> ff_audio_mode{0};
    std::atomic<bool> low_pass{false};
    std::atomic<int> character{0};
    ToneFilter tone;
    std::atomic<bool> in_background{false};
    std::atomic<bool> resume_after_background{false};
    std::atomic<float> last_step_us{0.0F};
    std::atomic<std::uint32_t> active_voices{0U};

    psx::AudioRingResampler resampler;
    // Declared last so reverse destruction order always tears down the SDL callback stream
    // before any mutex, resampler, tone filter, or atomic accessed by the audio thread.
    UniqueAudioStream stream;

    template <typename Sample, typename PullFn, typename MixFn>
    void PullTypedIntoStream(void* sdl_stream, int additional_amount, int frame_bytes, PullFn pull,
                             MixFn mix_sfx_fn, bool lp_enabled)
    {
        int frames_needed = core::CeilDiv(additional_amount, frame_bytes);
        // The device consumes this whole request even when we mix it in small batches.
        resampler.ReserveCallbackFrames(static_cast<std::uint32_t>(frames_needed));
        std::array<Sample, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
        const float target_mix = lp_enabled ? 1.0F : 0.0F;
        while (frames_needed > 0)
        {
            const int batch = std::min(frames_needed, kPullChunkFrames);
            const std::span<Sample> chunk(out.data(), static_cast<std::size_t>(batch) * kChannels);
            pull(out.data(), static_cast<std::uint32_t>(batch));
            ApplyLowPass(chunk, lp_alpha, lp_state, target_mix, lp_mix);
            tone.Apply(chunk, character.load(std::memory_order_relaxed));
            mix_sfx_fn(chunk);
            SDL_PutAudioStreamData(static_cast<SDL_AudioStream*>(sdl_stream), out.data(),
                                   batch * frame_bytes);
            frames_needed -= batch;
        }
    }

    void MixUISfxFloat(std::span<float> stereo, bool is_muted) noexcept
    {
        if (ui_sfx_active_count.load(std::memory_order_acquire) == 0U)
        {
            return;
        }
        constexpr float kInvS16Scale = 1.0F / 32768.0F;
        const std::unique_lock lock(ui_sfx_mutex, std::try_to_lock);
        if (!lock.owns_lock())
        {
            return;
        }
        const std::size_t dst_frames = stereo.size() / kChannels;
        std::uint8_t active = 0U;
        for (UISfxState& v : ui_sfx)
        {
            const float scale = v.gain * kInvS16Scale;
            MixSingleUISfxVoice(
                v, dst_frames, kChannels, is_muted,
                [stereo, scale](std::size_t dst_idx, float sample) noexcept
                { stereo[dst_idx] = std::clamp(stereo[dst_idx] + (sample * scale), -1.0F, 1.0F); });
            if (v.active)
            {
                ++active;
            }
        }
        ui_sfx_active_count.store(active, std::memory_order_release);
    }

    void MixUISfxS16(std::span<std::int16_t> stereo, bool is_muted) noexcept
    {
        if (ui_sfx_active_count.load(std::memory_order_acquire) == 0U)
        {
            return;
        }
        const std::unique_lock lock(ui_sfx_mutex, std::try_to_lock);
        if (!lock.owns_lock())
        {
            return;
        }
        const std::size_t dst_frames = stereo.size() / kChannels;
        std::uint8_t active = 0U;
        for (UISfxState& v : ui_sfx)
        {
            const float gain = v.gain;
            MixSingleUISfxVoice(v, dst_frames, kChannels, is_muted,
                                [stereo, gain](std::size_t dst_idx, float sample) noexcept
                                {
                                    constexpr float kMinS16 = -32768.0F;
                                    constexpr float kMaxS16 = 32767.0F;
                                    const float mixed =
                                        static_cast<float>(stereo[dst_idx]) + (sample * gain);
                                    stereo[dst_idx] = static_cast<std::int16_t>(
                                        std::clamp(mixed, kMinS16, kMaxS16));
                                });
            if (v.active)
            {
                ++active;
            }
        }
        ui_sfx_active_count.store(active, std::memory_order_release);
    }

    void PullIntoStream(void* sdl_stream, int additional_amount)
    {
        if (additional_amount <= 0)
        {
            return;
        }
        const bool is_paused = paused.load(std::memory_order_acquire);
        const bool is_speed_muted = speed_muted.load(std::memory_order_acquire);
        const bool is_muted =
            muted.load(std::memory_order_acquire) || output_muted.load(std::memory_order_acquire);
        const bool frozen = is_paused || is_speed_muted;
        const float target_gain =
            (frozen || is_muted) ? 0.0F : volume.load(std::memory_order_acquire);
        const bool lp_enabled = low_pass.load(std::memory_order_relaxed);
        if (use_float)
        {
            PullTypedIntoStream<float>(
                sdl_stream, additional_amount, kBytesPerF32Frame,
                [&](float* p, std::uint32_t n) { resampler.PullFloat(p, n, frozen, target_gain); },
                [&](std::span<float> s) { MixUISfxFloat(s, is_muted); }, lp_enabled);
            return;
        }
        PullTypedIntoStream<std::int16_t>(
            sdl_stream, additional_amount, kBytesPerS16Frame,
            [&](std::int16_t* p, std::uint32_t n) { resampler.Pull(p, n, frozen, target_gain); },
            [&](std::span<std::int16_t> s) { MixUISfxS16(s, is_muted); }, lp_enabled);
    }

    bool OpenStream(AudioOut* owner)
    {
        const SDL_AudioDeviceID dev_id = ResolvePlaybackDeviceID(device_name);
        SDL_AudioSpec desired{};
        const SDL_AudioSpec* desired_ptr = ResolvePreferredStreamSpec(dev_id, desired);
        stream.reset(SDL_OpenAudioDeviceStream(dev_id, desired_ptr, &SdlPullCallback, owner));
        if (!stream)
        {
            core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
            return false;
        }
        // The device is paused here. Read its negotiated period before filling the host ring.
        SDL_AudioSpec dev_spec{};
        int dev_frames = 0;
        const SDL_AudioDeviceID opened_device =
            SDL_GetAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get()));
        (void)SDL_GetAudioDeviceFormat(opened_device, &dev_spec, &dev_frames);
        const std::uint32_t out_freq =
            dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : kSampleRate;
        const std::uint32_t out_frames =
            dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
        const bool pref_float =
            SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == SDL_AUDIO_UNKNOWN;
        const SDL_AudioSpec spec{
            .format = pref_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
            .channels = kChannelsInt,
            .freq = static_cast<int>(out_freq),
        };
        if (!SDL_SetAudioStreamFormat(static_cast<SDL_AudioStream*>(stream.get()), &spec, nullptr))
        {
            core::Log::Error("audio", "failed to set SDL audio stream format: {}", SDL_GetError());
            stream.reset();
            return false;
        }
        out_rate = out_freq;
        resampler.Configure(out_freq, out_frames);
        if (latency_target_ms)
        {
            resampler.SetLatencyTargetMs(*latency_target_ms);
        }
        lp_alpha = LowPassAlphaForRate(out_freq);
        tone.Configure(out_freq);
        lp_state = {0.0F, 0.0F};
        lp_mix = 0.0F;
        use_float = pref_float;
        if (!paused.load(std::memory_order_acquire) &&
            !SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get())))
        {
            core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
        }
        return true;
    }

    bool PrepareSpeedMode(double ff_substeps, int mode)
    {
        const bool silence =
            ff_substeps <= 0.0 || (ff_substeps > (kUnityRatio + kTimeStretchRatioEpsilon) &&
                                   mode == kFastForwardAudioMute);
        if (silence)
        {
            // Uncapped/loading turbo cannot follow real time, and Mute is the explicit
            // fast-forward policy: fade out and discard stale pre-speed audio.
            if (!speed_muted.exchange(true, std::memory_order_acq_rel))
            {
                CORE_TRACE_EVENT("audio_silence", "factor={:.3f} mode={}", ff_substeps, mode);
            }
            return false;
        }
        if (speed_muted.exchange(false, std::memory_order_acq_rel))
        {
            // Keep the resampler history and prefill only a short recovery window
            // instead of flushing to ~50ms of silence.
            resampler.RequestRecovery();
            CORE_TRACE_EVENT("audio_resume", "factor={:.3f} mode={}", ff_substeps, mode);
        }
        return true;
    }

    void RecoverForegroundStream(AudioOut* owner)
    {
        owner->SetPaused(false);
        const std::scoped_lock lock(stream_mutex);
        if (initialized && !output_muted.load(std::memory_order_acquire) &&
            (!stream || !SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get()))))
        {
            stream.reset();
            (void)OpenStream(owner);
        }
    }

    void RecoverDefaultDeviceIfLost(AudioOut* owner)
    {
        const std::scoped_lock lock(stream_mutex);
        if (initialized && device_name.empty() && !output_muted.load(std::memory_order_acquire) &&
            !stream)
        {
            (void)OpenStream(owner);
        }
    }

    bool HandleAppEvent(AudioOut* owner, std::uint32_t event_type)
    {
        if (event_type == SDL_EVENT_TERMINATING)
        {
            owner->SetPaused(true);
            return true;
        }
        if (event_type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
            event_type == SDL_EVENT_DID_ENTER_BACKGROUND)
        {
            if (!in_background.exchange(true, std::memory_order_acq_rel))
            {
                resume_after_background.store(!owner->IsPaused(), std::memory_order_release);
            }
            owner->SetPaused(true);
            return true;
        }
        if (event_type == SDL_EVENT_DID_ENTER_FOREGROUND)
        {
            in_background.store(false, std::memory_order_release);
            if (resume_after_background.exchange(false, std::memory_order_acq_rel))
            {
                RecoverForegroundStream(owner);
            }
            return true;
        }
        if ((event_type == SDL_EVENT_AUDIO_DEVICE_REMOVED ||
             event_type == SDL_EVENT_AUDIO_DEVICE_ADDED) &&
            !in_background.load(std::memory_order_acquire))
        {
            RecoverDefaultDeviceIfLost(owner);
        }
        return true;
    }
};

AudioOut::AudioOut() : m_impl(std::make_unique<Impl>()) {}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PlayUISfx(std::span<const std::int16_t> stereo_pcm, int sample_rate, float gain)
{
    if (stereo_pcm.size() < kChannels || sample_rate <= 0 || gain <= 0.0F)
    {
        return;
    }
    std::vector<std::int16_t> staged(stereo_pcm.begin(), stereo_pcm.end());
    {
        const std::scoped_lock lock(m_impl->ui_sfx_mutex);
        std::size_t slot = m_impl->ui_sfx_next;
        for (std::size_t i = 0U; i < m_impl->ui_sfx.size(); ++i)
        {
            if (!m_impl->ui_sfx[i].active)
            {
                slot = i;
                break;
            }
        }
        UISfxState& v = m_impl->ui_sfx[slot];
        v.pcm.swap(staged);
        v.pos = 0.0;
        v.step = static_cast<double>(sample_rate) /
                 static_cast<double>(m_impl->out_rate > 0U ? m_impl->out_rate : kSampleRate);
        v.gain = std::clamp(gain, 0.0F, 1.0F);
        v.active = true;
        m_impl->ui_sfx_next = (slot + 1U) % m_impl->ui_sfx.size();
        std::uint8_t active = 0U;
        for (const UISfxState& voice : m_impl->ui_sfx)
        {
            if (voice.active)
            {
                ++active;
            }
        }
        m_impl->ui_sfx_active_count.store(active, std::memory_order_release);
    }
    if (m_impl->stream && !m_impl->in_background.load(std::memory_order_acquire))
    {
        (void)SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_impl->stream.get()));
    }
}

void AudioOut::OnPullCallback(void* userdata, void* stream, int additional_amount,
                              [[maybe_unused]] int total_amount)
{
    if (auto* self = static_cast<AudioOut*>(userdata))
    {
        self->m_impl->PullIntoStream(stream, additional_amount);
    }
}

bool AudioOut::OnAppEventWatch(void* userdata, void* event_ptr)
{
    if (auto* self = static_cast<AudioOut*>(userdata); self != nullptr && event_ptr != nullptr)
    {
        return self->m_impl->HandleAppEvent(self, static_cast<const SDL_Event*>(event_ptr)->type);
    }
    return true;
}

bool AudioOut::Open()
{
    if (m_impl->initialized)
    {
        return true;
    }
    if (m_impl->output_muted.load(std::memory_order_acquire))
    {
        m_impl->initialized = true;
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
    if (!m_impl->OpenStream(this))
    {
        if (initialized_here)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return false;
    }
    m_impl->event_watch_installed = SDL_AddEventWatch(WatchAudioAppEvent, this);
    m_impl->initialized = true;
    return true;
}

void AudioOut::Close()
{
    if (!m_impl)
    {
        return;
    }
    if (m_impl->event_watch_installed)
    {
        SDL_RemoveEventWatch(WatchAudioAppEvent, this);
        m_impl->event_watch_installed = false;
    }
    {
        const std::scoped_lock lock(m_impl->stream_mutex);
        m_impl->stream.reset();
    }
    m_impl->use_float = false;
    m_impl->paused.store(false, std::memory_order_release);
    m_impl->speed_muted.store(false, std::memory_order_release);
    m_impl->in_background.store(false, std::memory_order_release);
    m_impl->resume_after_background.store(false, std::memory_order_release);
    m_impl->last_step_us.store(0.0F, std::memory_order_release);
    m_impl->active_voices.store(0U, std::memory_order_release);
    m_impl->initialized = false;
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, double ff_substeps)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    if (!m_impl->stream || m_impl->paused.load(std::memory_order_acquire) || stereo_samples.empty())
    {
        return;
    }
    const auto frames = static_cast<std::uint32_t>(stereo_samples.size() / kChannels);
    const int mode = m_impl->ff_audio_mode.load(std::memory_order_relaxed);
    if (frames == 0U || !m_impl->PrepareSpeedMode(ff_substeps, mode))
    {
        return;
    }
    if (ff_substeps > (kUnityRatio + kTimeStretchRatioEpsilon))
    {
        if (mode == kFastForwardAudioTimeStretch)
        {
            (void)m_impl->resampler.PushTimeStretched(stereo_samples.data(), frames, ff_substeps);
        }
        else
        {
            (void)m_impl->resampler.PushPitchShifted(stereo_samples.data(), frames, ff_substeps);
        }
        return;
    }
    m_impl->resampler.Push(stereo_samples.data(), frames);
}

void AudioOut::SetFastForwardAudio(int mode) noexcept
{
    const int clamped = core::Clamp(mode, 0, 2);
    if (m_impl->ff_audio_mode.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "fast_forward_audio={}", clamped);
    }
}

void AudioOut::SetVolume(float volume)
{
    const float clamped = core::Clamp(volume, 0.0F, 1.0F);
    if (m_impl->volume.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "volume={:.3f}", clamped);
    }
}

void AudioOut::SetLatencyTargetMs(int target_ms)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    m_impl->latency_target_ms = target_ms;
    m_impl->resampler.SetLatencyTargetMs(target_ms);
    CORE_TRACE_EVENT("audio_param", "latency_ms={} target_fill_ms={:.2f}", target_ms,
                     m_impl->resampler.Stats().target_fill_ms);
}

void AudioOut::SetMuted(bool muted)
{
    if (m_impl->muted.exchange(muted, std::memory_order_acq_rel) != muted)
    {
        CORE_TRACE_EVENT("audio_param", "muted={}", muted ? 1 : 0);
    }
}

void AudioOut::SetOutputMuted(bool muted)
{
    if (m_impl->output_muted.exchange(muted, std::memory_order_acq_rel) != muted)
    {
        CORE_TRACE_EVENT("audio_param", "output_muted={}", muted ? 1 : 0);
    }
}

bool AudioOut::IsOutputMuted() const
{
    return m_impl->output_muted.load(std::memory_order_acquire);
}

void AudioOut::SetPaused(bool paused)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    const bool prev = m_impl->paused.exchange(paused, std::memory_order_acq_rel);
    if (prev == paused)
    {
        return;
    }
    CORE_TRACE_EVENT("audio_param", "paused={}", paused ? 1 : 0);
    if (!m_impl->stream)
    {
        return;
    }
    if (paused)
    {
        (void)SDL_PauseAudioStreamDevice(static_cast<SDL_AudioStream*>(m_impl->stream.get()));
        return;
    }
    m_impl->resampler.RequestRefill();
    (void)SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_impl->stream.get()));
}

bool AudioOut::IsPaused() const
{
    return m_impl->paused.load(std::memory_order_acquire);
}

void AudioOut::SetLowPassEnabled(bool enabled)
{
    m_impl->low_pass.store(enabled, std::memory_order_relaxed);
}

void AudioOut::SetCharacter(int mode) noexcept
{
    m_impl->character.store(mode, std::memory_order_relaxed);
}

bool AudioOut::IsLowPassEnabled() const noexcept
{
    return m_impl->low_pass.load(std::memory_order_relaxed);
}

void AudioOut::SetDeviceName(std::string_view name)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    if (m_impl->device_name == name)
    {
        return;
    }
    m_impl->device_name.assign(name);
    CORE_TRACE_EVENT("audio_param", "device={}", name);
    if (m_impl->initialized && !m_impl->output_muted.load(std::memory_order_acquire))
    {
        m_impl->stream.reset();
        (void)m_impl->OpenStream(this);
    }
}

const std::string& AudioOut::DeviceName() const noexcept
{
    return m_impl->device_name;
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
    const core::memory::ScopeExit quit_audio(
        [initialized_here]() noexcept
        {
            if (initialized_here)
            {
                SDL_QuitSubSystem(SDL_INIT_AUDIO);
            }
        });
    int count = 0;
    const UniqueDeviceList devices(SDL_GetAudioPlaybackDevices(&count));
    if (!devices)
    {
        return out;
    }
    out.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i)
    {
        if (const char* name = SDL_GetAudioDeviceName(devices.get()[i]);
            name != nullptr && *name != '\0')
        {
            out.emplace_back(name);
        }
    }
    return out;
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
    m_impl->resampler.ArmSmoothRamp();
}

void AudioOut::RequestRefill() noexcept
{
    m_impl->resampler.RequestRefill();
}

void AudioOut::Flush()
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    m_impl->resampler.Flush();
    if (m_impl->stream)
    {
        (void)SDL_ClearAudioStream(static_cast<SDL_AudioStream*>(m_impl->stream.get()));
    }
}

void AudioOut::SetStepStats(float step_us, std::uint32_t active_voices)
{
    m_impl->last_step_us.store(step_us, std::memory_order_release);
    m_impl->active_voices.store(active_voices, std::memory_order_release);
}

psx::AudioStats AudioOut::Stats() const
{
    const psx::ResamplerStats rs = m_impl->resampler.Stats();
    return psx::AudioStats{
        .ring_fill_ms = rs.ring_fill_ms,
        .ring_fill_pct = rs.ring_fill_pct,
        .hardware_period_ms = rs.hardware_period_ms,
        .total_latency_ms = rs.total_latency_ms,
        .target_fill_ms = rs.target_fill_ms,
        .drc_ratio = rs.drc_ratio,
        .spu_pull_us = m_impl->last_step_us.load(std::memory_order_acquire),
        .device_sample_rate = m_impl->resampler.DeviceFreq(),
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .dropped_frames = rs.dropped_frames,
        .active_voices = m_impl->active_voices.load(std::memory_order_acquire),
    };
}

} // namespace platform::audio
