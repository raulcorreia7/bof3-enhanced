#include "console/spu/audio.h"

#include "console/backend.h"
#include "console/bus/console.h"
#include "console/cdrom/cd_xa.h"
#include "console/kernel/vsync.h"
#include "console/spu/spu.h"

#include "base/memory.h"
#include "base/profile.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <libspu.h>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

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

namespace
{
constexpr std::size_t kChannels = 2U;
constexpr std::uint64_t kSampleRate = psx::kSpuSampleRate;

struct AudioState
{
    psx::SndSnapshotSizeFn snd_snap_size = nullptr;
    psx::SndCaptureSnapshotFn snd_snap_capture = nullptr;
    psx::SndValidateSnapshotFn snd_snap_validate = nullptr;
    psx::SndRestoreSnapshotFn snd_snap_restore = nullptr;
    std::uint64_t rate_remainder = 0;
};

AudioState s_audio;

void DrainActiveWorker() noexcept;

class AsyncSpuWorker
{
public:
    AsyncSpuWorker() = default;

    ~AsyncSpuWorker() { Shutdown(); }

    AsyncSpuWorker(const AsyncSpuWorker&) = delete;
    AsyncSpuWorker& operator=(const AsyncSpuWorker&) = delete;

    void Dispatch(std::vector<std::int16_t>* out, int frames, psx::SpuAudioReadyFn on_ready,
                  void* user, double factor)
    {
        Drain();
        EnsureStarted();
        out->resize(static_cast<std::size_t>(frames) * kChannels);
        {
            const std::scoped_lock lock(m_mutex);
            m_out = out;
            m_frames = frames;
            m_on_ready = on_ready;
            m_user = user;
            m_factor = factor;
            m_has_job = true;
            m_busy.store(true, std::memory_order_release);
        }
        m_cv.notify_one();
    }

    void Drain() noexcept
    {
        if (!m_busy.load(std::memory_order_acquire))
        {
            return;
        }
        std::unique_lock lock(m_mutex);
        m_done_cv.wait(lock, [this] { return !m_has_job; });
    }

private:
    void EnsureStarted()
    {
        if (m_thread.joinable())
        {
            return;
        }
        m_stop = false;
        m_thread = std::thread([this] { Run(); });
        psx::SetSpuWorkerDrainFn(&DrainActiveWorker);
    }

    void Shutdown()
    {
        if (!m_thread.joinable())
        {
            return;
        }
        {
            const std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_one();
        m_thread.join();
    }

    void Run()
    {
        for (;;)
        {
            std::vector<std::int16_t>* out = nullptr;
            int frames = 0;
            psx::SpuAudioReadyFn on_ready = nullptr;
            void* user = nullptr;
            double factor = 1.0;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this] { return m_has_job || m_stop; });
                if (m_stop && !m_has_job)
                {
                    return;
                }
                out = m_out;
                frames = m_frames;
                on_ready = m_on_ready;
                user = m_user;
                factor = m_factor;
            }
            if (out != nullptr && frames > 0)
            {
                CORE_ZONE_SCOPED_N("SPU::WorkerPull");
                psx::GlobalSpu().PullSamples(out->data(), frames, psx::XaPullSamples);
                if (on_ready != nullptr)
                {
                    on_ready(*out, factor, user);
                }
            }
            {
                const std::scoped_lock lock(m_mutex);
                m_has_job = false;
                m_busy.store(false, std::memory_order_release);
            }
            m_done_cv.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::condition_variable m_done_cv;
    std::thread m_thread;
    std::atomic<bool> m_busy{false};
    std::vector<std::int16_t>* m_out = nullptr;
    int m_frames = 0;
    psx::SpuAudioReadyFn m_on_ready = nullptr;
    void* m_user = nullptr;
    double m_factor = 1.0;
    bool m_has_job = false;
    bool m_stop = false;
};

AsyncSpuWorker& SpuWorker()
{
    static AsyncSpuWorker s_worker;
    return s_worker;
}

void DrainActiveWorker() noexcept
{
    SpuWorker().Drain();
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

void InitSpu()
{
    DrainSpuWorker();
    ActiveConsole()->events.SetVideoModeSource(
        []() -> std::int32_t { return static_cast<std::int32_t>(GetVideoMode()); });
    GlobalSpu().Init();
}

void ResetAudioClock() noexcept
{
    DrainSpuWorker();
    s_audio.rate_remainder = 0;
}

void PullSpuSamples(std::int16_t* dst, int frames)
{
    DrainSpuWorker();
    GlobalSpu().PullSamples(dst, frames, XaPullSamples);
}

void PullSpuSamplesFloat(float* dst, int frames)
{
    DrainSpuWorker();
    GlobalSpu().PullSamplesFloat(dst, frames, XaPullSamples);
}

void PumpAudioVBlank(std::vector<std::int16_t>& out)
{
    CORE_ZONE_SCOPED_N("SPU::PumpVBlank");
    DrainSpuWorker();
    const int frames = FramesForOneVBlank();
    out.resize(static_cast<std::size_t>(frames) * kChannels);
    GlobalSpu().PullSamples(out.data(), frames, XaPullSamples);
}

void PumpAudioVBlankAsync(std::vector<std::int16_t>& out, SpuAudioReadyFn on_ready, void* user,
                          double factor)
{
    CORE_ZONE_SCOPED_N("SPU::PumpVBlankAsync");
    const int frames = FramesForOneVBlank();
    SpuWorker().Dispatch(&out, frames, on_ready, user, factor);
}

void SetAudioMusicVolume(float volume)
{
    DrainSpuWorker();
    GlobalSpu().SetMusicVolume(volume);
}

void SetAudioSfxVolume(float volume)
{
    DrainSpuWorker();
    GlobalSpu().SetSfxVolume(volume);
}

void SetAudioVoiceInterpolation(VoiceInterpolation mode) noexcept
{
    DrainSpuWorker();
    GlobalSpu().SetVoiceInterpolation(mode);
}

void SetAudioMixQuality(MixQuality quality) noexcept
{
    DrainSpuWorker();
    GlobalSpu().SetMixQuality(quality);
}

void SetAudioStereoWidth(float width) noexcept
{
    DrainSpuWorker();
    GlobalSpu().SetStereoWidth(width);
}

std::uint32_t ActiveSpuVoices() noexcept
{
    DrainSpuWorker();
    return GlobalSpu().ActiveVoiceCount();
}

bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out)
{
    DrainSpuWorker();
    spu_out.assign(Spu::SnapshotSize(), 0U);
    if (!GlobalSpu().CaptureSnapshot(spu_out.data(), spu_out.size()))
    {
        spu_out.clear();
        return false;
    }
    return true;
}

bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in)
{
    DrainSpuWorker();
    return GlobalSpu().RestoreSnapshot(spu_in.data(), spu_in.size());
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
    core::MemoryCopy(out.data(), &rem, sizeof(rem));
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
    core::MemoryCopy(&rem, in.data(), sizeof(rem));
    s_audio.rate_remainder = rem;
    const std::size_t libsnd_bytes = in.size() - sizeof(rem);
    if (libsnd_bytes > 0U && s_audio.snd_snap_restore != nullptr)
    {
        return s_audio.snd_snap_restore(in.data() + sizeof(rem), libsnd_bytes) != 0;
    }
    return true;
}

void SetSpuWriteObserver(SpuWriteObserverFn observer, void* user)
{
    SetGlobalSpuWriteObserver(observer, user);
}

} // namespace psx

namespace
{
struct PsyqSpuVoiceAttr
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

struct PsyqSpuCommonAttr
{
    std::uint32_t mask;
    SpuVolume mvol;
    SpuVolume mvolmode;
    SpuVolume mvolx;
    SpuExtAttr cd;
    SpuExtAttr ext;
};

struct PsyqSpuReverbAttr
{
    std::uint32_t mask;
    std::int32_t mode;
    SpuVolume depth;
    std::int32_t delay;
    std::int32_t feedback;
};

constexpr std::size_t kPsyqSpuVoiceAttrSize = 64U;
constexpr std::size_t kPsyqSpuCommonAttrSize = 40U;
constexpr std::size_t kPsyqSpuReverbAttrSize = 20U;

static_assert(sizeof(PsyqSpuVoiceAttr) == kPsyqSpuVoiceAttrSize);
static_assert(sizeof(PsyqSpuCommonAttr) == kPsyqSpuCommonAttrSize);
static_assert(sizeof(PsyqSpuReverbAttr) == kPsyqSpuReverbAttrSize);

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
    void SpuSetVoiceAttr(PsyqSpuVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{};
        CopyVoiceAttr(*arg, native);
        PsxBackend_SpuSetVoiceAttr(&native);
    }

    void SpuGetVoiceAttr(PsyqSpuVoiceAttr* arg)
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

    void SpuSetCommonAttr(PsyqSpuCommonAttr* attr)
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

    std::int32_t SpuSetReverbModeParam(PsyqSpuReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbModeParam(&native));
    }

    void SpuGetReverbModeParam(PsyqSpuReverbAttr* attr)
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

    std::int32_t SpuSetReverbDepth(PsyqSpuReverbAttr* attr)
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
