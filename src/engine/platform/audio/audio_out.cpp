#include "engine/platform/audio/audio_out.h"

#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/resampler.h"
#include "engine/core/feature_flags.h"
#include "engine/core/log/log.h"
#include "engine/core/log/trace.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/audio/audio_platform_hooks.h"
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

// The device side only needs the selected mode and the stereo mastering pass.
[[nodiscard]] bool StudioMixActive() noexcept;
void MasterStudioOutput(std::span<float> stereo, std::span<float, 192U> history,
                        std::uint32_t rate) noexcept;

namespace platform::audio
{
namespace
{
constexpr std::size_t kStudioLookahead = 64U;
constexpr std::uint32_t kSampleRate = psx::kAudioSampleRate;
constexpr std::uint16_t kChannels = 2;
constexpr int kChannelsInt = 2;
constexpr int kBytesPerS16Frame = kChannelsInt * static_cast<int>(sizeof(std::int16_t));
constexpr int kBytesPerF32Frame = kChannelsInt * static_cast<int>(sizeof(float));
constexpr int kPullChunkFrames = 512;
constexpr std::uint32_t kDefaultDevFrames = 512U;
constexpr std::uint32_t kWebWorkletQuantumFrames = 128U;
constexpr int kWebWorkletResamplerLatencyMs = 35;
constexpr float kAndroidDuckGain = 0.25F;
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
static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
              "audio callback requires lock-free uint32 atomics");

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

constexpr std::size_t kMaxUISfxSamples = 65536U;
constexpr std::size_t kUISfxSlotCount = 16U;
constexpr std::uint32_t kUISfxQueueCapacity = 8U;
static_assert((kUISfxQueueCapacity & (kUISfxQueueCapacity - 1U)) == 0U,
              "SPSC trigger ring capacity must be a power of two");

struct UISfxWaveformSlot
{
    std::array<std::int16_t, kMaxUISfxSamples> pcm{};
    std::uint32_t sample_count = 0U;
    std::atomic<bool> in_use{false};
};

struct UISfxTrigger
{
    std::uint8_t slot = 0U;
    double step = 1.0;
    float gain = 1.0F;
};

struct UISfxVoice
{
    std::uint8_t slot = 0U;
    double pos = 0.0;
    double step = 1.0;
    float gain = 1.0F;
    bool active = false;
};

template <typename Sample> Sample LowPassSample(float blended) noexcept
{
    if constexpr (std::is_same_v<Sample, std::int16_t>)
    {
        return static_cast<Sample>(core::math::Clamp(blended, kMinS16Float, kMaxS16Float));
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
        mix = core::math::MoveTowards(mix, target_mix, kLowPassMixStep);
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

SDL_AudioSpec ResolvePreferredStreamSpec(SDL_AudioDeviceID dev_id) noexcept
{
    SDL_AudioSpec preferred{};
    if (!SDL_GetAudioDeviceFormat(dev_id, &preferred, nullptr) || preferred.freq <= 0)
    {
        return {.format = SDL_AUDIO_F32,
                .channels = kChannelsInt,
                .freq = static_cast<int>(kSampleRate)};
    }
    const bool pref_float =
        SDL_AUDIO_ISFLOAT(preferred.format) || preferred.format == SDL_AUDIO_UNKNOWN;
    return {
        .format = pref_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = preferred.freq,
    };
}

std::uint32_t StreamPeriodFrames(SDL_AudioStream* stream, std::uint32_t rate)
{
    SDL_AudioSpec device{};
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &frames) ||
        device.freq <= 0 || frames <= 0)
    {
        return kDefaultDevFrames;
    }
    // A different negotiated device rate changes the period measured in source frames.
    const auto hz = static_cast<std::uint32_t>(device.freq);
    const auto samples = static_cast<std::uint64_t>(frames) * rate;
    return static_cast<std::uint32_t>((samples + hz - 1U) / hz);
}

template <typename Voice, typename MixSampleFn>
void MixSingleUISfxVoice(Voice& v, std::span<const std::int16_t> pcm, std::size_t dst_frames,
                         std::size_t channels, bool muted, MixSampleFn&& mix_sample) noexcept
{
    if (!v.active)
    {
        return;
    }
    const std::size_t src_frames = pcm.size() / channels;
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
                const auto s0 = static_cast<float>(pcm[(idx * channels) + ch]);
                const auto s1 = static_cast<float>(pcm[(next * channels) + ch]);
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

struct PullSnapshot
{
    bool frozen = false;
    bool is_muted = false;
    bool lp_enabled = false;
    bool mastered = false;
    float target_gain = 0.0F;
};

void PutFloatChunkToStream(void* sdl_stream, std::span<const float> chunk, int batch,
                           bool use_float, int frame_bytes) noexcept
{
    auto* stream = static_cast<SDL_AudioStream*>(sdl_stream);
    if (use_float)
    {
        SDL_PutAudioStreamData(stream, chunk.data(), batch * frame_bytes);
        return;
    }
    std::array<std::int16_t, static_cast<std::size_t>(kPullChunkFrames) * kChannels> pcm{};
    std::ranges::transform(chunk, pcm.begin(),
                           [](float sample) noexcept
                           {
                               if (!std::isfinite(sample))
                               {
                                   return static_cast<std::int16_t>(0);
                               }
                               const float clamped = std::clamp(sample, -1.0F, 1.0F);
                               const long scaled = std::lround(clamped * -kMinS16Float);
                               return static_cast<std::int16_t>(
                                   std::clamp(scaled, -32768L, 32767L));
                           });
    SDL_PutAudioStreamData(stream, pcm.data(), batch * frame_bytes);
}

} // namespace

struct AudioOut::Impl
{
    struct Bridge;
    static constexpr std::size_t kMaxUISfxVoices = 4U;

    std::mutex stream_mutex;
    std::string device_name;
    SDL_AudioDeviceID opened_device_id = 0U;
    bool using_fallback_default = false;
    bool sdl_audio_initialized = false;
    std::atomic<bool> worklet_active{false};
    std::array<float, 2> lp_state{0.0F, 0.0F};
    float lp_alpha = 1.0F;
    float lp_mix = 0.0F;
    std::optional<int> latency_target_ms;
    std::uint32_t out_rate = psx::kAudioSampleRate;
    bool use_float = false;
    std::atomic<bool> studio{false};
    std::atomic<bool> reset_master{false};
    bool was_studio = false;
    std::array<float, 3U * kStudioLookahead> peak_history{};
    bool event_watch_installed = false;
    enum class Playback
    {
        Closed,
        Deferred,
        Open,
    };
    Playback playback = Playback::Closed;

    // Lock-free UI SFX handoff: producer fills a free waveform slot and enqueues a trigger
    // into the SPSC ring; the RT audio callback owns rt_voices exclusively and releases slots.
    std::array<UISfxWaveformSlot, kUISfxSlotCount> ui_sfx_slots{};
    std::array<UISfxTrigger, kUISfxQueueCapacity> ui_sfx_ring{};
    std::atomic<std::uint32_t> ui_sfx_ring_head{0U};
    std::atomic<std::uint32_t> ui_sfx_ring_tail{0U};
    std::size_t ui_sfx_slot_cursor = 0U;
    std::array<UISfxVoice, kMaxUISfxVoices> rt_ui_sfx_voices{};
    std::size_t rt_ui_sfx_next = 0U;

    std::atomic<float> volume{1.0F};
    std::atomic<float> duck_gain{1.0F};
    std::atomic<float> focus_duck_gain{1.0F};
    std::atomic<bool> muted{false};
    std::atomic<bool> output_muted{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> speed_muted{false};
    std::atomic<int> ff_audio_mode{0};
    std::atomic<bool> low_pass{false};
    std::atomic<int> character{0};
    ToneFilter tone;
    bool in_background = false;
    bool pause_requested = false;
    bool focus_paused = false;
    std::atomic<float> last_step_us{0.0F};
    std::atomic<std::uint32_t> active_voices{0U};
    std::unique_ptr<detail::PlatformAudioBridge> platform_bridge;

    psx::AudioRingResampler resampler;
    // Declared last so reverse destruction order always tears down the SDL callback stream
    // before any mutex, resampler, tone filter, or atomic accessed by the audio thread.
    UniqueAudioStream stream;

    [[nodiscard]] bool IsOutputActive() const noexcept
    {
        return static_cast<bool>(stream) || worklet_active.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool HasPendingUISfx() const noexcept;
    void RenderFloatChunk(std::span<float> chunk, const PullSnapshot& snap) noexcept;
    [[nodiscard]] PullSnapshot CapturePullSnapshot() noexcept;
    void HandleDeviceRemoved(const SDL_Event& event);
    void HandleDeviceAdded(const SDL_Event& event);
    void ReopenIfStale();
    void ConfigureWorkletLocked(std::uint32_t sample_rate);

    template <typename Sample, typename PullFn, typename MixFn>
    void PullTypedIntoStream(void* sdl_stream, int additional_amount, int frame_bytes, PullFn pull,
                             MixFn mix_sfx_fn, bool lp_enabled)
    {
        int frames_needed = core::math::CeilDiv(additional_amount, frame_bytes);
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

    void DrainUISfxTriggers() noexcept
    {
        const std::uint32_t head = ui_sfx_ring_head.load(std::memory_order_acquire);
        std::uint32_t tail = ui_sfx_ring_tail.load(std::memory_order_relaxed);
        while (tail != head)
        {
            const UISfxTrigger trig = ui_sfx_ring[tail & (kUISfxQueueCapacity - 1U)];
            ++tail;
            ui_sfx_ring_tail.store(tail, std::memory_order_release);
            if (trig.slot >= ui_sfx_slots.size())
            {
                continue;
            }
            std::size_t voice_idx = rt_ui_sfx_next;
            for (std::size_t i = 0U; i < rt_ui_sfx_voices.size(); ++i)
            {
                if (!rt_ui_sfx_voices[i].active)
                {
                    voice_idx = i;
                    break;
                }
            }
            UISfxVoice& v = rt_ui_sfx_voices[voice_idx];
            if (v.active && v.slot < ui_sfx_slots.size())
            {
                ui_sfx_slots[v.slot].in_use.store(false, std::memory_order_release);
            }
            v.slot = trig.slot;
            v.pos = 0.0;
            v.step = trig.step;
            v.gain = trig.gain;
            v.active = true;
            rt_ui_sfx_next = (voice_idx + 1U) % rt_ui_sfx_voices.size();
        }
    }

    void MixUISfxFloat(std::span<float> stereo, bool is_muted, bool mastered) noexcept
    {
        DrainUISfxTriggers();
        constexpr float kInvS16Scale = 1.0F / 32768.0F;
        const std::size_t dst_frames = stereo.size() / kChannels;
        for (UISfxVoice& v : rt_ui_sfx_voices)
        {
            if (!v.active)
            {
                continue;
            }
            const UISfxWaveformSlot& slot = ui_sfx_slots[v.slot];
            const std::span<const std::int16_t> pcm(slot.pcm.data(), slot.sample_count);
            const float scale = v.gain * kInvS16Scale;
            MixSingleUISfxVoice(
                v, pcm, dst_frames, kChannels, is_muted,
                [stereo, scale, mastered](std::size_t dst_idx, float sample) noexcept
                {
                    const float mixed = stereo[dst_idx] + sample * scale;
                    stereo[dst_idx] = mastered ? mixed : std::clamp(mixed, -1.0F, 1.0F);
                });
            if (!v.active)
            {
                ui_sfx_slots[v.slot].in_use.store(false, std::memory_order_release);
            }
        }
    }

    void MixUISfxS16(std::span<std::int16_t> stereo, bool is_muted) noexcept
    {
        DrainUISfxTriggers();
        const std::size_t dst_frames = stereo.size() / kChannels;
        for (UISfxVoice& v : rt_ui_sfx_voices)
        {
            if (!v.active)
            {
                continue;
            }
            const UISfxWaveformSlot& slot = ui_sfx_slots[v.slot];
            const std::span<const std::int16_t> pcm(slot.pcm.data(), slot.sample_count);
            const float gain = v.gain;
            MixSingleUISfxVoice(v, pcm, dst_frames, kChannels, is_muted,
                                [stereo, gain](std::size_t dst_idx, float sample) noexcept
                                {
                                    constexpr float kMinS16 = -32768.0F;
                                    constexpr float kMaxS16 = 32767.0F;
                                    const float mixed =
                                        static_cast<float>(stereo[dst_idx]) + (sample * gain);
                                    stereo[dst_idx] = static_cast<std::int16_t>(
                                        std::clamp(mixed, kMinS16, kMaxS16));
                                });
            if (!v.active)
            {
                ui_sfx_slots[v.slot].in_use.store(false, std::memory_order_release);
            }
        }
    }

    void PullIntoStream(void* sdl_stream, int additional_amount)
    {
        if (additional_amount <= 0)
        {
            return;
        }
        const PullSnapshot snap = CapturePullSnapshot();
        if (use_float || snap.mastered)
        {
            const int frame_bytes = use_float ? kBytesPerF32Frame : kBytesPerS16Frame;
            int frames_needed = core::math::CeilDiv(additional_amount, frame_bytes);
            resampler.ReserveCallbackFrames(static_cast<std::uint32_t>(frames_needed));
            std::array<float, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
            while (frames_needed > 0)
            {
                const int batch = std::min(frames_needed, kPullChunkFrames);
                const std::span<float> chunk(out.data(),
                                             static_cast<std::size_t>(batch) * kChannels);
                RenderFloatChunk(chunk, snap);
                PutFloatChunkToStream(sdl_stream, chunk, batch, use_float, frame_bytes);
                frames_needed -= batch;
            }
            return;
        }
        PullTypedIntoStream<std::int16_t>(
            sdl_stream, additional_amount, kBytesPerS16Frame, [&](std::int16_t* p, std::uint32_t n)
            { resampler.Pull(p, n, snap.frozen, snap.target_gain); },
            [&](std::span<std::int16_t> s) { MixUISfxS16(s, snap.is_muted); }, snap.lp_enabled);
    }

    static void SDLCALL OnPullCallback(void* userdata, SDL_AudioStream* sdl_stream,
                                       int additional_amount, [[maybe_unused]] int total_amount)
    {
        if (auto* impl = static_cast<Impl*>(userdata))
        {
            impl->PullIntoStream(sdl_stream, additional_amount);
        }
    }

    static bool SDLCALL OnAppEventWatch(void* userdata, SDL_Event* event)
    {
        if (auto* impl = static_cast<Impl*>(userdata); impl != nullptr && event != nullptr)
        {
            return impl->HandleAppEvent(*event);
        }
        return true;
    }

    // Foregrounding must honor pause changes made while the app was suspended.
    void ApplyPauseLocked()
    {
        const bool should_pause = in_background || pause_requested || focus_paused;
        const bool prev = paused.exchange(should_pause, std::memory_order_acq_rel);
        // UI sound effects can resume the device while gameplay stays paused.
        if (prev == should_pause && !in_background && !focus_paused)
        {
            return;
        }
        CORE_TRACE_EVENT("audio_param", "paused={}", should_pause ? 1 : 0);
        if (worklet_active.load(std::memory_order_acquire))
        {
            if (!should_pause)
            {
                resampler.RequestRefill();
            }
            return;
        }
        if (!stream)
        {
            if (!should_pause && playback == Playback::Open)
            {
                (void)OpenStream();
            }
            return;
        }
        if (should_pause)
        {
            (void)SDL_PauseAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get()));
            return;
        }
        resampler.RequestRefill();
        auto* sdl_stream = static_cast<SDL_AudioStream*>(stream.get());
        if (SDL_GetAudioStreamDevice(sdl_stream) == 0U || !SDL_ResumeAudioStreamDevice(sdl_stream))
        {
            stream.reset();
            opened_device_id = 0U;
            (void)OpenStream();
        }
    }

    bool OpenStream()
    {
        const SDL_AudioDeviceID dev_id = ResolvePlaybackDeviceID(device_name);
        using_fallback_default =
            !device_name.empty() && dev_id == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        // The device thread reads the source format even while playback is paused.
        const auto desired = ResolvePreferredStreamSpec(dev_id);
        stream.reset(SDL_OpenAudioDeviceStream(dev_id, &desired, &Impl::OnPullCallback, this));
        if (!stream && dev_id != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
        {
            core::Log::Warn("audio", "failed to open selected device; retrying system default");
            using_fallback_default = true;
            const auto fallback_spec =
                ResolvePreferredStreamSpec(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
            stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                                   &fallback_spec, &Impl::OnPullCallback, this));
        }
        if (!stream)
        {
            opened_device_id = 0U;
            core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
            return false;
        }
        opened_device_id = SDL_GetAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get()));
        const auto out_freq = static_cast<std::uint32_t>(desired.freq);
        const auto out_frames =
            StreamPeriodFrames(static_cast<SDL_AudioStream*>(stream.get()), out_freq);
        out_rate = out_freq;
        reset_master.store(true, std::memory_order_release);
        resampler.Configure(out_freq, out_frames);
        if (latency_target_ms)
        {
            resampler.SetLatencyTargetMs(*latency_target_ms);
        }
        else if constexpr (core::kPlatformWasm)
        {
            // Browser main-thread GC, WebGL, and disc I/O spikes can stall 20-50 ms;
            // buffer 130 ms by default on Emscripten so the ring never drains into underruns.
            constexpr int kWasmDefaultLatencyMs = 130;
            resampler.SetLatencyTargetMs(kWasmDefaultLatencyMs);
        }
        lp_alpha = LowPassAlphaForRate(out_freq);
        tone.Configure(out_freq);
        lp_state = {0.0F, 0.0F};
        lp_mix = 0.0F;
        use_float = SDL_AUDIO_ISFLOAT(desired.format);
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

    bool HandleAppEvent(const SDL_Event& event)
    {
        switch (event.type)
        {
        case SDL_EVENT_TERMINATING:
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_FOREGROUND:
        {
            const std::scoped_lock lock(stream_mutex);
            in_background = event.type != SDL_EVENT_DID_ENTER_FOREGROUND;
            ApplyPauseLocked();
            break;
        }
        case SDL_EVENT_AUDIO_DEVICE_REMOVED:
            HandleDeviceRemoved(event);
            break;
        case SDL_EVENT_AUDIO_DEVICE_ADDED:
            HandleDeviceAdded(event);
            break;
        default:
            break;
        }
        return true;
    }
};

bool AudioOut::Impl::HasPendingUISfx() const noexcept
{
    if (ui_sfx_ring_head.load(std::memory_order_acquire) !=
        ui_sfx_ring_tail.load(std::memory_order_acquire))
    {
        return true;
    }
    return std::ranges::any_of(rt_ui_sfx_voices,
                               [](const UISfxVoice& voice) noexcept { return voice.active; });
}

void AudioOut::Impl::RenderFloatChunk(std::span<float> chunk, const PullSnapshot& snap) noexcept
{
    const auto frames = static_cast<std::uint32_t>(chunk.size() / kChannels);
    if (frames == 0U)
    {
        return;
    }
    resampler.PullFloat(chunk.data(), frames, snap.frozen, snap.target_gain);
    if (!snap.mastered)
    {
        for (float& sample : chunk)
        {
            sample = core::math::Clamp(sample, -1.0F, 1.0F);
        }
    }
    ApplyLowPass(chunk, lp_alpha, lp_state, snap.lp_enabled ? 1.0F : 0.0F, lp_mix);
    tone.Apply(chunk, character.load(std::memory_order_relaxed));
    MixUISfxFloat(chunk, snap.is_muted, snap.mastered);
    if (snap.mastered)
    {
        // Only catch new peaks introduced by resampling, EQ and UI voices.
        MasterStudioOutput(chunk, peak_history, out_rate);
    }
}

PullSnapshot AudioOut::Impl::CapturePullSnapshot() noexcept
{
    const bool is_paused = paused.load(std::memory_order_acquire);
    const bool is_speed_muted = speed_muted.load(std::memory_order_acquire);
    const bool is_muted =
        muted.load(std::memory_order_acquire) || output_muted.load(std::memory_order_acquire);
    const bool frozen = is_paused || is_speed_muted;
    const float target_gain =
        (frozen || is_muted)
            ? 0.0F
            : (volume.load(std::memory_order_acquire) * duck_gain.load(std::memory_order_acquire) *
               focus_duck_gain.load(std::memory_order_acquire));
    const bool mastered = studio.load(std::memory_order_acquire);
    if (reset_master.exchange(false, std::memory_order_acq_rel) || mastered != was_studio)
    {
        peak_history = {};
        was_studio = mastered;
    }
    return PullSnapshot{
        .frozen = frozen,
        .is_muted = is_muted,
        .lp_enabled = low_pass.load(std::memory_order_relaxed),
        .mastered = mastered,
        .target_gain = target_gain,
    };
}

void AudioOut::Impl::HandleDeviceRemoved(const SDL_Event& event)
{
    if (event.adevice.recording)
    {
        return;
    }
    const std::scoped_lock lock(stream_mutex);
    if (worklet_active.load(std::memory_order_acquire) || playback != Playback::Open)
    {
        return;
    }
    const SDL_AudioDeviceID current_dev =
        stream ? SDL_GetAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get())) : 0U;
    if (!stream || event.adevice.which == opened_device_id || event.adevice.which == current_dev ||
        current_dev == 0U)
    {
        stream.reset();
        opened_device_id = 0U;
        if (!in_background && !output_muted.load(std::memory_order_acquire))
        {
            (void)OpenStream();
        }
    }
}

void AudioOut::Impl::HandleDeviceAdded(const SDL_Event& event)
{
    if (event.adevice.recording)
    {
        return;
    }
    const std::scoped_lock lock(stream_mutex);
    if (worklet_active.load(std::memory_order_acquire) || in_background ||
        playback != Playback::Open || output_muted.load(std::memory_order_acquire))
    {
        return;
    }
    if (!stream)
    {
        (void)OpenStream();
    }
    else if (using_fallback_default && !device_name.empty() &&
             ResolvePlaybackDeviceID(device_name) != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
    {
        stream.reset();
        opened_device_id = 0U;
        (void)OpenStream();
    }
}

void AudioOut::Impl::ReopenIfStale()
{
    if (worklet_active.load(std::memory_order_acquire) || !stream || in_background ||
        playback != Playback::Open || output_muted.load(std::memory_order_acquire))
    {
        return;
    }
    if (SDL_GetAudioStreamDevice(static_cast<SDL_AudioStream*>(stream.get())) == 0U)
    {
        core::Log::Warn("audio", "active audio stream lost its device; reopening");
        stream.reset();
        opened_device_id = 0U;
        (void)OpenStream();
    }
}

void AudioOut::Impl::ConfigureWorkletLocked(std::uint32_t sample_rate)
{
    const std::uint32_t clamped =
        std::clamp(sample_rate, detail::kWebMinSampleRate, detail::kWebMaxSampleRate);
    stream.reset();
    opened_device_id = 0U;
    using_fallback_default = false;
    if (sdl_audio_initialized)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        sdl_audio_initialized = false;
    }
    out_rate = clamped;
    use_float = true;
    reset_master.store(true, std::memory_order_release);
    resampler.Configure(clamped, kWebWorkletQuantumFrames);
    resampler.SetLatencyTargetMs(latency_target_ms.value_or(kWebWorkletResamplerLatencyMs));
    lp_alpha = LowPassAlphaForRate(clamped);
    tone.Configure(clamped);
    lp_state = {0.0F, 0.0F};
    lp_mix = 0.0F;
    worklet_active.store(true, std::memory_order_release);
    playback = Playback::Open;
}

struct AudioOut::Impl::Bridge final : public detail::PlatformAudioBridge
{
    explicit Bridge(AudioOut::Impl& impl) noexcept : m_impl(impl) {}

    void ConfigureWorklet(std::uint32_t sample_rate) override
    {
        const std::scoped_lock lock(m_impl.stream_mutex);
        m_impl.ConfigureWorkletLocked(sample_rate);
    }

    [[nodiscard]] bool IsWorkletActive() const noexcept override
    {
        return m_impl.worklet_active.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint32_t OutputSampleRate() const noexcept override
    {
        return m_impl.out_rate;
    }

    [[nodiscard]] std::uint32_t ReadyWorkletFrames() override
    {
        const std::scoped_lock lock(m_impl.stream_mutex);
        if (!m_impl.worklet_active.load(std::memory_order_acquire))
        {
            return 0U;
        }
        if (m_impl.paused.load(std::memory_order_acquire) ||
            m_impl.muted.load(std::memory_order_acquire) ||
            m_impl.output_muted.load(std::memory_order_acquire))
        {
            return m_impl.HasPendingUISfx() ? kWebWorkletQuantumFrames : 0U;
        }
        const std::uint32_t avail = m_impl.resampler.FillFrames();
        const std::uint32_t reserve = m_impl.resampler.TargetFillFrames();
        if (avail > reserve)
        {
            const auto surplus_in = static_cast<std::uint64_t>(avail - reserve);
            const auto ready_out = (surplus_in * m_impl.out_rate) / kSampleRate;
            return static_cast<std::uint32_t>(
                std::min<std::uint64_t>(ready_out, detail::kWebPullMaxFrames));
        }
        return m_impl.HasPendingUISfx() ? kWebWorkletQuantumFrames : 0U;
    }

    [[nodiscard]] std::uint32_t PullWorkletFloat(float* dst, std::uint32_t max_frames) override
    {
        const std::scoped_lock lock(m_impl.stream_mutex);
        if (dst == nullptr || max_frames == 0U ||
            !m_impl.worklet_active.load(std::memory_order_acquire))
        {
            return 0U;
        }
        const std::uint32_t count = std::min(max_frames, detail::kWebPullMaxFrames);
        const PullSnapshot snap = m_impl.CapturePullSnapshot();
        m_impl.resampler.ReserveCallbackFrames(count);
        std::uint32_t produced = 0U;
        while (produced < count)
        {
            const std::uint32_t batch = std::min<std::uint32_t>(
                count - produced, static_cast<std::uint32_t>(kPullChunkFrames));
            const std::span<float> chunk(dst + (static_cast<std::size_t>(produced) * kChannels),
                                         static_cast<std::size_t>(batch) * kChannels);
            m_impl.RenderFloatChunk(chunk, snap);
            produced += batch;
        }
        return count;
    }

    void SetAndroidFocusState(int state) override
    {
        const std::scoped_lock lock(m_impl.stream_mutex);
        if (state == 1)
        {
            m_impl.focus_paused = false;
            m_impl.focus_duck_gain.store(kAndroidDuckGain, std::memory_order_release);
        }
        else if (state >= 2)
        {
            m_impl.focus_paused = true;
            m_impl.focus_duck_gain.store(0.0F, std::memory_order_release);
        }
        else
        {
            m_impl.focus_paused = false;
            m_impl.focus_duck_gain.store(1.0F, std::memory_order_release);
        }
        m_impl.ApplyPauseLocked();
    }

    AudioOut::Impl& m_impl;
};

AudioOut::AudioOut() : m_impl(std::make_unique<Impl>())
{
    m_impl->platform_bridge = std::make_unique<Impl::Bridge>(*m_impl);
    detail::RegisterActiveAudioBridge(m_impl->platform_bridge.get());
}

AudioOut::~AudioOut()
{
    Close();
    if (m_impl)
    {
        detail::UnregisterActiveAudioBridge(m_impl->platform_bridge.get());
    }
}

void AudioOut::PlayUISfx(std::span<const std::int16_t> stereo_pcm, int sample_rate, float gain)
{
    if (stereo_pcm.size() < kChannels || sample_rate <= 0 || gain <= 0.0F)
    {
        return;
    }
    const std::scoped_lock stream_lock(m_impl->stream_mutex);
    if (!m_impl->IsOutputActive() || m_impl->in_background)
    {
        return;
    }
    const std::uint32_t head = m_impl->ui_sfx_ring_head.load(std::memory_order_relaxed);
    const std::uint32_t tail = m_impl->ui_sfx_ring_tail.load(std::memory_order_acquire);
    if ((head - tail) >= kUISfxQueueCapacity)
    {
        return;
    }
    std::optional<std::size_t> free_slot;
    for (std::size_t i = 0U; i < m_impl->ui_sfx_slots.size(); ++i)
    {
        const std::size_t candidate =
            (m_impl->ui_sfx_slot_cursor + i) % m_impl->ui_sfx_slots.size();
        if (!m_impl->ui_sfx_slots[candidate].in_use.load(std::memory_order_acquire))
        {
            free_slot = candidate;
            m_impl->ui_sfx_slot_cursor = (candidate + 1U) % m_impl->ui_sfx_slots.size();
            break;
        }
    }
    if (!free_slot.has_value())
    {
        return;
    }
    UISfxWaveformSlot& slot = m_impl->ui_sfx_slots[*free_slot];
    const std::size_t clamped_samples =
        (std::min(stereo_pcm.size(), kMaxUISfxSamples) / kChannels) * kChannels;
    if (clamped_samples < kChannels)
    {
        return;
    }
    std::copy_n(stereo_pcm.data(), clamped_samples, slot.pcm.data());
    slot.sample_count = static_cast<std::uint32_t>(clamped_samples);
    slot.in_use.store(true, std::memory_order_release);

    const double step = static_cast<double>(sample_rate) /
                        static_cast<double>(m_impl->out_rate > 0U ? m_impl->out_rate : kSampleRate);
    m_impl->ui_sfx_ring[head & (kUISfxQueueCapacity - 1U)] = UISfxTrigger{
        .slot = static_cast<std::uint8_t>(*free_slot),
        .step = step,
        .gain = std::clamp(gain, 0.0F, 1.0F),
    };
    m_impl->ui_sfx_ring_head.store(head + 1U, std::memory_order_release);
    if (m_impl->stream)
    {
        (void)SDL_ResumeAudioStreamDevice(static_cast<SDL_AudioStream*>(m_impl->stream.get()));
    }
}

bool AudioOut::Open()
{
    if (m_impl->playback == Impl::Playback::Open)
    {
        return true;
    }
    if (m_impl->output_muted.load(std::memory_order_acquire))
    {
        m_impl->playback = Impl::Playback::Deferred;
        return true;
    }
    if (const std::optional<std::uint32_t> worklet_rate = detail::PendingWorkletSampleRate())
    {
        const std::scoped_lock lock(m_impl->stream_mutex);
        m_impl->ConfigureWorkletLocked(*worklet_rate);
        return true;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        core::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
        return false;
    }
    m_impl->sdl_audio_initialized = true;
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(kDefaultDevFrames).c_str());
    if (!m_impl->OpenStream())
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_impl->sdl_audio_initialized = false;
        return false;
    }
    m_impl->playback = Impl::Playback::Open;
    m_impl->event_watch_installed = SDL_AddEventWatch(&Impl::OnAppEventWatch, m_impl.get());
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
        SDL_RemoveEventWatch(&Impl::OnAppEventWatch, m_impl.get());
        m_impl->event_watch_installed = false;
    }
    {
        const std::scoped_lock lock(m_impl->stream_mutex);
        m_impl->stream.reset();
        m_impl->opened_device_id = 0U;
        m_impl->using_fallback_default = false;
        m_impl->worklet_active.store(false, std::memory_order_release);
    }
    m_impl->use_float = false;
    m_impl->studio.store(false, std::memory_order_release);
    m_impl->paused.store(false, std::memory_order_release);
    m_impl->speed_muted.store(false, std::memory_order_release);
    m_impl->focus_duck_gain.store(1.0F, std::memory_order_release);
    m_impl->in_background = false;
    m_impl->pause_requested = false;
    m_impl->focus_paused = false;
    m_impl->rt_ui_sfx_voices = {};
    m_impl->rt_ui_sfx_next = 0U;
    m_impl->ui_sfx_ring_head.store(0U, std::memory_order_release);
    m_impl->ui_sfx_ring_tail.store(0U, std::memory_order_release);
    for (UISfxWaveformSlot& slot : m_impl->ui_sfx_slots)
    {
        slot.sample_count = 0U;
        slot.in_use.store(false, std::memory_order_release);
    }
    m_impl->last_step_us.store(0.0F, std::memory_order_release);
    m_impl->active_voices.store(0U, std::memory_order_release);
    if (m_impl->sdl_audio_initialized)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_impl->sdl_audio_initialized = false;
    }
    m_impl->playback = Impl::Playback::Closed;
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, double ff_substeps)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    m_impl->ReopenIfStale();
    if (!m_impl->IsOutputActive() || m_impl->paused.load(std::memory_order_acquire) ||
        stereo_samples.empty())
    {
        return;
    }
    // Read SPU settings on the producer. The device callback never touches
    // console state and owns the entire output delay line.
    m_impl->studio.store(StudioMixActive(), std::memory_order_release);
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
    const int clamped = core::math::Clamp(mode, 0, 2);
    if (m_impl->ff_audio_mode.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "fast_forward_audio={}", clamped);
    }
}

void AudioOut::SetVolume(float volume)
{
    const float clamped = core::math::Clamp(volume, 0.0F, 1.0F);
    if (m_impl->volume.exchange(clamped, std::memory_order_acq_rel) != clamped)
    {
        CORE_TRACE_EVENT("audio_param", "volume={:.3f}", clamped);
    }
}

void AudioOut::SetDuckGain(float gain) noexcept
{
    const float clamped = std::isfinite(gain) ? core::math::Clamp(gain, 0.0F, 1.0F) : 1.0F;
    m_impl->duck_gain.store(clamped, std::memory_order_release);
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
        if (!muted && m_impl->playback == Impl::Playback::Deferred)
        {
            (void)Open();
        }
    }
}

void AudioOut::SetPaused(bool paused)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    m_impl->pause_requested = paused;
    m_impl->ApplyPauseLocked();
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

void AudioOut::SetDeviceName(std::string_view name)
{
    const std::scoped_lock lock(m_impl->stream_mutex);
    if (m_impl->device_name == name)
    {
        return;
    }
    m_impl->device_name.assign(name);
    CORE_TRACE_EVENT("audio_param", "device={}", name);
    if (m_impl->playback == Impl::Playback::Open &&
        !m_impl->worklet_active.load(std::memory_order_acquire))
    {
        m_impl->stream.reset();
        (void)m_impl->OpenStream();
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
        m_low_mix = core::math::MoveTowards(m_low_mix, low_target, kStep);
        m_high_mix = core::math::MoveTowards(m_high_mix, high_target, kStep);
        if (m_low_mix == 0.0F && m_high_mix == 0.0F)
        {
            break;
        }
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
    m_impl->reset_master.store(true, std::memory_order_release);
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
    const auto device_rate = m_impl->resampler.DeviceFreq();
    const float lookahead_ms =
        m_impl->studio.load(std::memory_order_acquire) && device_rate != 0U
            ? 1000.0F * kStudioLookahead *
                  (1.0F / kSampleRate + 1.0F / static_cast<float>(device_rate))
            : 0.0F;
    return psx::AudioStats{
        .ring_fill_ms = rs.ring_fill_ms,
        .ring_fill_pct = rs.ring_fill_pct,
        .hardware_period_ms = rs.hardware_period_ms,
        .total_latency_ms = rs.total_latency_ms + lookahead_ms,
        .target_fill_ms = rs.target_fill_ms,
        .drc_ratio = rs.drc_ratio,
        .spu_pull_us = m_impl->last_step_us.load(std::memory_order_acquire),
        .device_sample_rate = device_rate,
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .dropped_frames = rs.dropped_frames,
        .active_voices = m_impl->active_voices.load(std::memory_order_acquire),
    };
}

} // namespace platform::audio
