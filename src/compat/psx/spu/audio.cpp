#include "compat/psx/spu/audio.h"

#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd_xa.h"
#include "compat/psx/kernel/backend.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/spu/spu.h"
#include "engine/core/log/profile.h"
#include "engine/core/memory/memory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <libspu.h>
#include <span>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  #include <immintrin.h>
#endif

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    long GetVideoMode(void);
    void PsxBackend_SpuSetVoiceAttr(SpuVoiceAttr* arg);
    void PsxBackend_SpuGetVoiceAttr(SpuVoiceAttr* arg);
    void PsxBackend_SpuSetCommonAttr(SpuCommonAttr* attr);
    long PsxBackend_SpuSetReverbModeParam(SpuReverbAttr* attr);
    void PsxBackend_SpuGetReverbModeParam(SpuReverbAttr* attr);
    long PsxBackend_SpuSetReverbDepth(SpuReverbAttr* attr);
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
void PullStudioSamples(SPU& spu, std::span<std::int16_t> out, SPUCdPullFn cd_pull,
                       float music_volume, float& depth, int& hold, bool& armed);
}

namespace
{
constexpr std::size_t kChannels = 2U;
constexpr std::uint64_t kSampleRate = psx::kSPUSampleRate;

struct MusicDuck
{
    // A short hold bridges successive hits. Hysteresis prevents sustained or
    // fluttering effects from repeatedly restarting the attack.
    float depth = 0.0F;
    int hold = 0;
    bool armed = true;
};

struct AudioState
{
    psx::SndSnapshotSizeFn snd_snap_size = nullptr;
    psx::SndCaptureSnapshotFn snd_snap_capture = nullptr;
    psx::SndValidateSnapshotFn snd_snap_validate = nullptr;
    psx::SndRestoreSnapshotFn snd_snap_restore = nullptr;
    std::uint64_t rate_remainder = 0;
    float music_volume = 1.0F;
    MusicDuck duck;
};

AudioState s_audio;

void RenderVBlank(std::int16_t* out, int frames)
{
    auto& spu = psx::GlobalSPU();
    if (spu.GetMixQuality() != psx::MixQuality::StudioFloat32)
    {
        spu.PullSamples(out, frames, psx::XaPullSamples);
        return;
    }
    auto& duck = s_audio.duck;
    psx::PullStudioSamples(spu, {out, static_cast<std::size_t>(frames) * kChannels},
                           psx::XaPullSamples, s_audio.music_volume, duck.depth, duck.hold,
                           duck.armed);
}

void DrainActiveWorker() noexcept;

inline void CpuRelax() noexcept
{
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#else
    std::this_thread::yield();
#endif
}

// Lock-free single-producer / single-consumer ring queue for async SPU VBlank jobs.
// Eliminates double-mutex and condition_variable contention between emulation and SPU threads.
class AsyncSPUWorker
{
public:
    static constexpr std::size_t kRingCapacity = 8U;
    static constexpr std::size_t kRingMask = kRingCapacity - 1U;
    static constexpr std::size_t kCacheLine = 64U;
    static constexpr std::uint32_t kWorkerSpinIters = 128U;
    static constexpr std::uint32_t kDrainSpinIters = 256U;

    struct Job
    {
        std::vector<std::int16_t>* out = nullptr;
        int frames = 0;
        psx::SPUAudioReadyFn on_ready = nullptr;
        void* user = nullptr;
        double factor = 1.0;
    };

    AsyncSPUWorker() = default;

    ~AsyncSPUWorker() { Shutdown(); }

    AsyncSPUWorker(const AsyncSPUWorker&) = delete;
    AsyncSPUWorker& operator=(const AsyncSPUWorker&) = delete;

    void Dispatch(std::vector<std::int16_t>* out, int frames, psx::SPUAudioReadyFn on_ready,
                  void* user, double factor)
    {
        Drain();
        EnsureStarted();
        out->resize(static_cast<std::size_t>(frames) * kChannels);
        const std::uint32_t head = m_head.load(std::memory_order_relaxed);
        m_slots[head & kRingMask] = Job{out, frames, on_ready, user, factor};
        m_head.store(head + 1U, std::memory_order_seq_cst);
        if (m_worker_parked.load(std::memory_order_seq_cst))
        {
            m_head.notify_one();
        }
    }

    void Drain() noexcept
    {
        const std::uint32_t target = m_head.load(std::memory_order_relaxed);
        if (m_tail.load(std::memory_order_acquire) == target)
        {
            return;
        }
        for (std::uint32_t i = 0U; i < kDrainSpinIters; ++i)
        {
            if (m_tail.load(std::memory_order_acquire) == target)
            {
                return;
            }
            CpuRelax();
        }
        for (;;)
        {
            const std::uint32_t cur = m_tail.load(std::memory_order_acquire);
            if (cur == target)
            {
                return;
            }
            m_drain_parked.store(true, std::memory_order_seq_cst);
            const std::uint32_t recheck = m_tail.load(std::memory_order_seq_cst);
            if (recheck == target)
            {
                m_drain_parked.store(false, std::memory_order_relaxed);
                return;
            }
            m_tail.wait(recheck, std::memory_order_acquire);
            m_drain_parked.store(false, std::memory_order_relaxed);
        }
    }

private:
    void EnsureStarted()
    {
        if (m_thread.joinable())
        {
            return;
        }
        m_stop.store(false, std::memory_order_relaxed);
        m_thread = std::thread([this] { Run(); });
        psx::SetSPUWorkerDrainFn(&DrainActiveWorker);
    }

    void Shutdown()
    {
        if (!m_thread.joinable())
        {
            return;
        }
        Drain();
        m_stop.store(true, std::memory_order_release);
        const std::uint32_t wake_head = m_head.load(std::memory_order_relaxed) + 1U;
        m_head.store(wake_head, std::memory_order_seq_cst);
        m_head.notify_one();
        m_thread.join();
        m_tail.store(wake_head, std::memory_order_relaxed);
    }

    bool WaitForJob(std::uint32_t tail) noexcept
    {
        for (std::uint32_t i = 0U; i < kWorkerSpinIters; ++i)
        {
            if (m_stop.load(std::memory_order_acquire))
            {
                return false;
            }
            if (m_head.load(std::memory_order_acquire) != tail)
            {
                return true;
            }
            CpuRelax();
        }
        for (;;)
        {
            if (m_stop.load(std::memory_order_acquire))
            {
                return false;
            }
            if (m_head.load(std::memory_order_acquire) != tail)
            {
                return true;
            }
            m_worker_parked.store(true, std::memory_order_seq_cst);
            if (m_stop.load(std::memory_order_acquire))
            {
                m_worker_parked.store(false, std::memory_order_relaxed);
                return false;
            }
            if (m_head.load(std::memory_order_seq_cst) != tail)
            {
                m_worker_parked.store(false, std::memory_order_relaxed);
                return true;
            }
            m_head.wait(tail, std::memory_order_acquire);
            m_worker_parked.store(false, std::memory_order_relaxed);
        }
    }

    void Run()
    {
        std::uint32_t tail = m_tail.load(std::memory_order_relaxed);
        while (WaitForJob(tail))
        {
            const Job job = m_slots[tail & kRingMask];
            if (job.out != nullptr && job.frames > 0)
            {
                CORE_ZONE_SCOPED_N("SPU::WorkerPull");
                RenderVBlank(job.out->data(), job.frames);
                if (job.on_ready != nullptr)
                {
                    job.on_ready(*job.out, job.factor, job.user);
                }
            }
            ++tail;
            m_tail.store(tail, std::memory_order_seq_cst);
            if (m_drain_parked.load(std::memory_order_seq_cst))
            {
                m_tail.notify_one();
            }
        }
    }

    alignas(kCacheLine) std::atomic<std::uint32_t> m_head{0U};
    alignas(kCacheLine) std::atomic<std::uint32_t> m_tail{0U};
    alignas(kCacheLine) std::atomic<bool> m_worker_parked{false};
    alignas(kCacheLine) std::atomic<bool> m_drain_parked{false};
    std::atomic<bool> m_stop{false};
    std::array<Job, kRingCapacity> m_slots{};
    std::thread m_thread;
};

AsyncSPUWorker& SPUWorker()
{
    static AsyncSPUWorker s_worker;
    return s_worker;
}

void DrainActiveWorker() noexcept
{
    SPUWorker().Drain();
}

int FramesForOneVBlank()
{
    const bool pal = GetVideoMode() != 0;
    const std::uint64_t rate_num = pal ? psx::kPalRateNum : psx::kNtscRateNum;
    const auto ntsc_cycles = psx::VSyncCount() == 0 ? psx::kNtscFirstVBlank : psx::kNtscRateDen;
    const std::uint64_t rate_den = pal ? psx::kPalRateDen : ntsc_cycles;
    const std::uint64_t total = (kSampleRate * rate_den) + s_audio.rate_remainder;
    const std::uint64_t frames = total / rate_num;
    s_audio.rate_remainder = total % rate_num;
    return static_cast<int>(frames);
}

} // namespace

namespace psx
{

static_assert(static_cast<int>(FastForwardAudioMode::TimeStretch) == 0);
static_assert(static_cast<int>(FastForwardAudioMode::PitchShift) == 1);
static_assert(static_cast<int>(FastForwardAudioMode::Mute) == 2);

void InitSPU()
{
    DrainSPUWorker();
    ActiveConsole()->events.SetVideoModeSource(
        []() -> std::int32_t { return static_cast<std::int32_t>(GetVideoMode()); });
    GlobalSPU().Init();
    s_audio.duck = {};
}

void ResetAudioClock() noexcept
{
    DrainSPUWorker();
    s_audio.rate_remainder = 0;
    s_audio.duck = {};
}

void PumpAudioVBlank(std::vector<std::int16_t>& out)
{
    CORE_ZONE_SCOPED_N("SPU::PumpVBlank");
    DrainSPUWorker();
    const int frames = FramesForOneVBlank();
    out.resize(static_cast<std::size_t>(frames) * kChannels);
    RenderVBlank(out.data(), frames);
}

void PumpAudioVBlankAsync(std::vector<std::int16_t>& out, SPUAudioReadyFn on_ready, void* user,
                          double factor)
{
    CORE_ZONE_SCOPED_N("SPU::PumpVBlankAsync");
    const int frames = FramesForOneVBlank();
    SPUWorker().Dispatch(&out, frames, on_ready, user, factor);
}

void SetAudioMusicVolume(float volume)
{
    DrainSPUWorker();
    s_audio.music_volume = std::clamp(volume, 0.0F, 1.0F);
    GlobalSPU().SetMusicVolume(volume);
}

void SetAudioSfxVolume(float volume)
{
    DrainSPUWorker();
    GlobalSPU().SetSfxVolume(volume);
}

void SetAudioVoiceInterpolation(VoiceInterpolation mode) noexcept
{
    DrainSPUWorker();
    GlobalSPU().SetVoiceInterpolation(mode);
}

void SetAudioMixQuality(MixQuality quality) noexcept
{
    DrainSPUWorker();
    auto& spu = GlobalSPU();
    if (quality != spu.GetMixQuality())
    {
        s_audio.duck = {};
        spu.SetReverbQuality(quality == MixQuality::StudioFloat32 ? ReverbQuality::StudioHd
                                                                  : ReverbQuality::Hardware);
        spu.SetMixQuality(quality);
    }
}

void SetAudioStereoWidth(float width) noexcept
{
    DrainSPUWorker();
    GlobalSPU().SetStereoWidth(width);
}

std::uint32_t ActiveSPUVoices() noexcept
{
    DrainSPUWorker();
    return GlobalSPU().ActiveVoiceCount();
}

bool CaptureSPUSnapshot(std::vector<std::uint8_t>& spu_out)
{
    DrainSPUWorker();
    spu_out.assign(SPU::SnapshotSize(), 0U);
    if (!GlobalSPU().CaptureSnapshot(spu_out.data(), spu_out.size()))
    {
        spu_out.clear();
        return false;
    }
    return true;
}

bool RestoreSPUSnapshot(std::span<const std::uint8_t> spu_in)
{
    DrainSPUWorker();
    return GlobalSPU().RestoreSnapshot(spu_in.data(), spu_in.size());
}

void SetSndSnapshotHooks(SndSnapshotSizeFn size_fn, SndCaptureSnapshotFn capture_fn,
                         SndValidateSnapshotFn validate_fn,
                         SndRestoreSnapshotFn restore_fn) noexcept
{
    s_audio.snd_snap_size = size_fn;
    s_audio.snd_snap_capture = capture_fn;
    s_audio.snd_snap_validate = validate_fn;
    s_audio.snd_snap_restore = restore_fn;
}

bool CaptureSndSnapshot(std::vector<std::uint8_t>& out)
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    out.resize(sizeof(std::uint64_t) + libsnd_bytes);
    const std::uint64_t rem = s_audio.rate_remainder;
    core::memory::MemoryCopy(out.data(), &rem, sizeof(rem));
    if (libsnd_bytes > 0U && s_audio.snd_snap_capture != nullptr)
    {
        if (s_audio.snd_snap_capture(out.data() + sizeof(rem), libsnd_bytes) == 0)
        {
            out.clear();
            return false;
        }
    }
    return true;
}

bool ValidateSndSnapshot(std::span<const std::uint8_t> in) noexcept
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    if (in.size() != sizeof(std::uint64_t) + libsnd_bytes)
    {
        return false;
    }
    return libsnd_bytes == 0U ||
           (s_audio.snd_snap_validate != nullptr &&
            s_audio.snd_snap_validate(in.data() + sizeof(std::uint64_t), libsnd_bytes) != 0);
}

bool RestoreSndSnapshot(std::span<const std::uint8_t> in)
{
    if (!ValidateSndSnapshot(in))
    {
        return false;
    }
    std::uint64_t rem = 0U;
    core::memory::MemoryCopy(&rem, in.data(), sizeof(rem));
    s_audio.rate_remainder = rem;
    const std::size_t libsnd_bytes = in.size() - sizeof(rem);
    if (libsnd_bytes > 0U && s_audio.snd_snap_restore != nullptr)
    {
        return s_audio.snd_snap_restore(in.data() + sizeof(rem), libsnd_bytes) != 0;
    }
    return true;
}

void SetSPUWriteObserver(SPUWriteObserverFn observer, void* user)
{
    SetGlobalSPUWriteObserver(observer, user);
}

} // namespace psx

namespace
{
struct PsyqSPUVoiceAttr
{
    std::uint32_t voice;
    std::uint32_t mask;
    SpuVolume volume;
    SpuVolume volmode;
    SpuVolume volumex;
    std::uint16_t pitch;
    std::uint16_t note;
    std::uint16_t sample_note;
    std::int16_t envx;
    std::uint32_t addr;
    std::uint32_t loop_addr;
    std::int32_t a_mode;
    std::int32_t s_mode;
    std::int32_t r_mode;
    std::uint16_t ar;
    std::uint16_t dr;
    std::uint16_t sr;
    std::uint16_t rr;
    std::uint16_t sl;
    std::uint16_t adsr1;
    std::uint16_t adsr2;
};

struct PsyqSPUCommonAttr
{
    std::uint32_t mask;
    SpuVolume mvol;
    SpuVolume mvolmode;
    SpuVolume mvolx;
    SpuExtAttr cd;
    SpuExtAttr ext;
};

struct PsyqSPUReverbAttr
{
    std::uint32_t mask;
    std::int32_t mode;
    SpuVolume depth;
    std::int32_t delay;
    std::int32_t feedback;
};

constexpr std::size_t kPsyqSPUVoiceAttrSize = 64U;
constexpr std::size_t kPsyqSPUCommonAttrSize = 40U;
constexpr std::size_t kPsyqSPUReverbAttrSize = 20U;

static_assert(sizeof(PsyqSPUVoiceAttr) == kPsyqSPUVoiceAttrSize);
static_assert(sizeof(PsyqSPUCommonAttr) == kPsyqSPUCommonAttrSize);
static_assert(sizeof(PsyqSPUReverbAttr) == kPsyqSPUReverbAttrSize);

template <typename Dst, typename Src> void CopyVoiceAttr(const Src& src, Dst& dst) noexcept
{
    dst.voice = static_cast<decltype(dst.voice)>(src.voice);
    dst.mask = static_cast<decltype(dst.mask)>(src.mask);
    dst.volume = src.volume;
    dst.volmode = src.volmode;
    dst.volumex = src.volumex;
    dst.pitch = src.pitch;
    dst.note = src.note;
    dst.sample_note = src.sample_note;
    dst.envx = src.envx;
    dst.addr = static_cast<decltype(dst.addr)>(src.addr);
    dst.loop_addr = static_cast<decltype(dst.loop_addr)>(src.loop_addr);
    dst.a_mode = src.a_mode;
    dst.s_mode = src.s_mode;
    dst.r_mode = src.r_mode;
    dst.ar = src.ar;
    dst.dr = src.dr;
    dst.sr = src.sr;
    dst.rr = src.rr;
    dst.sl = src.sl;
    dst.adsr1 = src.adsr1;
    dst.adsr2 = src.adsr2;
}

template <typename Dst, typename Src> void CopyReverbAttr(const Src& src, Dst& dst) noexcept
{
    dst.mask = static_cast<decltype(dst.mask)>(src.mask);
    dst.mode = src.mode;
    dst.depth = src.depth;
    dst.delay = src.delay;
    dst.feedback = src.feedback;
}

} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void SpuSetVoiceAttr(PsyqSPUVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{};
        CopyVoiceAttr(*arg, native);
        PsxBackend_SpuSetVoiceAttr(&native);
    }

    void SpuGetVoiceAttr(PsyqSPUVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{};
        CopyVoiceAttr(*arg, native);
        PsxBackend_SpuGetVoiceAttr(&native);
        CopyVoiceAttr(native, *arg);
    }

    void SpuSetCommonAttr(PsyqSPUCommonAttr* attr)
    {
        if (attr == nullptr)
        {
            return;
        }
        SpuCommonAttr native{
            .mask = attr->mask,
            .mvol = attr->mvol,
            .mvolmode = attr->mvolmode,
            .mvolx = attr->mvolx,
            .cd = attr->cd,
            .ext = attr->ext,
        };
        PsxBackend_SpuSetCommonAttr(&native);
    }

    std::int32_t SpuSetReverbModeParam(PsyqSPUReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbModeParam(&native));
    }

    void SpuGetReverbModeParam(PsyqSPUReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        PsxBackend_SpuGetReverbModeParam(&native);
        CopyReverbAttr(native, *attr);
    }

    std::int32_t SpuSetReverbDepth(PsyqSPUReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbDepth(&native));
    }
}
// NOLINTEND(readability-identifier-naming)
