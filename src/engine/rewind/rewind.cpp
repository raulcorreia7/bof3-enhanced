#include "engine/rewind/rewind.h"

#include "engine/core/feature_flags.h"
#include "engine/core/memory/arena.h"
#include "engine/rewind/snapshot_codec.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kMinWorkerScratchBytes = 256UZ * 1024UZ;
constexpr std::size_t kMaxWorkerScratchBytes = 7UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxFreeStagingBuffers = 1U;
constexpr std::size_t kWorkerScratchMultiplier = 2U;

struct DeltaFrame
{
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> delta;
};

struct Gop
{
    std::uint64_t keyframe_vsync = 0;
    std::size_t keyframe_raw_size = 0;
    bool keyframe_compressed = false;
    std::vector<std::uint8_t> keyframe;
    std::vector<DeltaFrame> deltas;
    std::size_t total_bytes = 0;
};

struct PendingSnapshot
{
    std::uint64_t vsync = 0;
    RewindBuffer::CaptureBuffer buffer;
};
} // namespace

struct RewindBuffer::Impl
{
    RewindConfig config{};
    std::atomic<std::size_t> max_memory_bytes_atomic{0U};
    std::atomic<bool> async_compress_atomic{false};
    runtime::Lz4DeltaCodec codec;
    std::deque<Gop> gops;
    std::vector<std::uint8_t> active_keyframe;
    std::size_t frame_count = 0;
    std::size_t stored_bytes = 0;
    std::atomic<std::size_t> stored_bytes_atomic{0U};
    std::atomic<std::size_t> active_keyframe_bytes_atomic{0U};
    std::atomic<std::size_t> staging_bytes_atomic{0U};
    std::atomic<std::size_t> worker_scratch_bytes_atomic{0U};
    std::atomic<std::size_t> codec_state_bytes_atomic{0U};

    mutable std::mutex stats_mutex;
    RewindStats stats_cache{};

    mutable std::mutex async_mutex;
    mutable std::condition_variable async_cv;
    mutable std::condition_variable space_cv;
    mutable std::condition_variable idle_cv;
    std::deque<PendingSnapshot> pending;
    std::vector<RewindBuffer::CaptureBuffer> free_staging;
    std::size_t in_flight_bytes = 0U;
    core::memory::VirtualArena worker_scratch;
    bool worker_running = false;
    bool stop_requested = false;
    bool in_flight = false;
    std::thread worker;

    explicit Impl(RewindConfig cfg)
        : config(cfg), max_memory_bytes_atomic(cfg.max_memory_bytes),
          async_compress_atomic(cfg.async_compress)
    {
        if (config.keyframe_interval == 0U)
        {
            config.keyframe_interval = 1U;
        }
        if (config.async_compress)
        {
            StartWorker();
        }
    }

    ~Impl() { StopWorker(); }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void StartWorker()
    {
        if constexpr (!core::kSupportsBackgroundThreads)
        {
            async_compress_atomic.store(false, std::memory_order_release);
            return;
        }
        const std::scoped_lock lock(async_mutex);
        if (worker_running)
        {
            return;
        }
        stop_requested = false;
        worker_running = true;
        worker = std::thread([this] { WorkerLoop(); });
    }

    void UpdateStagingAccountingLocked() noexcept
    {
        std::size_t total = in_flight_bytes;
        for (const PendingSnapshot& item : pending)
        {
            total += item.buffer.capacity;
        }
        for (const CaptureBuffer& buf : free_staging)
        {
            total += buf.capacity;
        }
        staging_bytes_atomic.store(total, std::memory_order_relaxed);
    }

    void RecycleStagingLocked(CaptureBuffer&& buf) noexcept
    {
        buf.size = 0U;
        if (buf.data && free_staging.size() < kMaxFreeStagingBuffers)
        {
            free_staging.push_back(std::move(buf));
        }
        UpdateStagingAccountingLocked();
    }

    void StopWorker()
    {
        FlushAsync();
        {
            const std::scoped_lock lock(async_mutex);
            if (!worker_running)
            {
                return;
            }
            stop_requested = true;
            worker_running = false;
        }
        async_cv.notify_all();
        space_cv.notify_all();
        if (worker.joinable())
        {
            worker.join();
        }
        {
            const std::scoped_lock lock(async_mutex);
            free_staging.clear();
            UpdateStagingAccountingLocked();
        }
        worker_scratch = core::memory::VirtualArena{};
        worker_scratch_bytes_atomic.store(0U, std::memory_order_relaxed);
    }

    void FlushAsync() const
    {
        std::unique_lock lock(async_mutex);
        if (!worker_running && pending.empty() && !in_flight)
        {
            return;
        }
        idle_cv.wait(lock, [this] { return pending.empty() && !in_flight; });
    }

    core::memory::Arena& EnsureWorkerScratch(std::size_t raw_bytes)
    {
        const std::size_t desired = raw_bytes <= (kMaxWorkerScratchBytes / kWorkerScratchMultiplier)
                                        ? raw_bytes * kWorkerScratchMultiplier
                                        : kMaxWorkerScratchBytes;
        const std::size_t target =
            std::clamp(desired, kMinWorkerScratchBytes, kMaxWorkerScratchBytes);
        if (worker_scratch.Capacity() < target)
        {
            worker_scratch = core::memory::VirtualArena(kMaxWorkerScratchBytes);
        }
        worker_scratch.Reset();
        worker_scratch_bytes_atomic.store(worker_scratch.Committed(), std::memory_order_relaxed);
        return worker_scratch.Get();
    }

    void WorkerLoop()
    {
        std::unique_lock lock(async_mutex);
        for (;;)
        {
            async_cv.wait(lock, [this] { return !pending.empty() || stop_requested; });
            if (pending.empty() && stop_requested)
            {
                break;
            }
            PendingSnapshot job = std::move(pending.front());
            pending.pop_front();
            in_flight = true;
            in_flight_bytes = job.buffer.capacity;
            UpdateStagingAccountingLocked();
            lock.unlock();
            space_cv.notify_one();

            core::memory::Arena& scratch = EnsureWorkerScratch(job.buffer.size);
            (void)PushSync(job.vsync, job.buffer.View(), &scratch);

            lock.lock();
            in_flight = false;
            in_flight_bytes = 0U;
            RecycleStagingLocked(std::move(job.buffer));
            if (pending.empty())
            {
                idle_cv.notify_all();
            }
        }
    }

    void RefreshStatsCache() noexcept
    {
        stored_bytes_atomic.store(stored_bytes, std::memory_order_relaxed);
        active_keyframe_bytes_atomic.store(active_keyframe.capacity(), std::memory_order_relaxed);
        codec_state_bytes_atomic.store(codec.StateBytes(), std::memory_order_relaxed);
        RewindStats next{};
        next.frame_count = frame_count;
        next.memory_bytes = stored_bytes;
        if (!gops.empty())
        {
            next.oldest_vsync = gops.front().keyframe_vsync;
            const Gop& back = gops.back();
            next.newest_vsync =
                back.deltas.empty() ? back.keyframe_vsync : back.deltas.back().vsync;
        }
        const std::scoped_lock lock(stats_mutex);
        stats_cache = next;
    }

    [[nodiscard]] static bool DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes)
    {
        if (!gop.keyframe_compressed)
        {
            out_bytes = gop.keyframe;
            return true;
        }
        return runtime::Lz4DeltaCodec::Decompress(gop.keyframe, out_bytes);
    }

    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                      core::memory::Arena& arena)
    {
        Gop gop;
        gop.keyframe_vsync = vsync;
        gop.keyframe_raw_size = raw_bytes.size();
        const bool compressed = codec.Compress(raw_bytes, gop.keyframe, arena);
        if (compressed && gop.keyframe.size() < raw_bytes.size())
        {
            gop.keyframe_compressed = true;
        }
        else
        {
            gop.keyframe_compressed = false;
            gop.keyframe.assign(raw_bytes.begin(), raw_bytes.end());
        }
        gop.total_bytes = gop.keyframe.size();
        stored_bytes += gop.total_bytes;
        ++frame_count;
        gops.push_back(std::move(gop));
        active_keyframe.assign(raw_bytes.begin(), raw_bytes.end());
    }

    void EvictToBudget(std::uint64_t latest_vsync, std::span<const std::uint8_t> latest_bytes,
                       core::memory::Arena& arena)
    {
        const std::size_t budget = max_memory_bytes_atomic.load(std::memory_order_acquire);
        while (gops.size() > 1U && stored_bytes > budget)
        {
            const Gop& oldest = gops.front();
            stored_bytes -= oldest.total_bytes;
            frame_count -= 1U + oldest.deltas.size();
            gops.pop_front();
        }
        if (stored_bytes > budget)
        {
            std::deque<Gop>().swap(gops);
            frame_count = 0;
            stored_bytes = 0;
            PushKeyframe(latest_vsync, latest_bytes, arena);
            if (stored_bytes > budget)
            {
                std::deque<Gop>().swap(gops);
                std::vector<std::uint8_t>().swap(active_keyframe);
                frame_count = 0;
                stored_bytes = 0;
            }
        }
    }

    bool PushSync(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                  core::memory::Arena* arena)
    {
        const std::size_t budget = max_memory_bytes_atomic.load(std::memory_order_acquire);
        if (budget == 0U || raw_bytes.size() > budget)
        {
            return false;
        }
        core::memory::Arena& scratch =
            arena != nullptr ? *arena : EnsureWorkerScratch(raw_bytes.size());
        const bool within_gop_budget = !gops.empty() && gops.back().total_bytes < (budget / 2U);
        const bool can_delta = !gops.empty() && within_gop_budget &&
                               (1U + gops.back().deltas.size() < config.keyframe_interval) &&
                               (raw_bytes.size() == gops.back().keyframe_raw_size) &&
                               (active_keyframe.size() == raw_bytes.size());
        if (can_delta)
        {
            std::vector<std::uint8_t> delta;
            if (codec.Encode(active_keyframe, raw_bytes, delta, scratch) &&
                delta.size() <= raw_bytes.size())
            {
                const std::size_t delta_bytes = delta.size();
                gops.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(delta)});
                gops.back().total_bytes += delta_bytes;
                stored_bytes += delta_bytes;
                ++frame_count;
                EvictToBudget(vsync, raw_bytes, scratch);
                RefreshStatsCache();
                return true;
            }
        }
        PushKeyframe(vsync, raw_bytes, scratch);
        EvictToBudget(vsync, raw_bytes, scratch);
        RefreshStatsCache();
        return true;
    }

    CaptureBuffer AcquireCaptureBuffer(std::size_t min_bytes)
    {
        if (min_bytes == 0U)
        {
            return {};
        }
        {
            const std::scoped_lock lock(async_mutex);
            for (std::size_t i = free_staging.size(); i > 0U; --i)
            {
                CaptureBuffer& candidate = free_staging[i - 1U];
                if (candidate.capacity >= min_bytes)
                {
                    CaptureBuffer out = std::move(candidate);
                    free_staging.erase(free_staging.begin() + static_cast<std::ptrdiff_t>(i - 1U));
                    out.size = 0U;
                    UpdateStagingAccountingLocked();
                    return out;
                }
            }
        }
        return CaptureBuffer{.data = std::make_unique_for_overwrite<std::uint8_t[]>(min_bytes),
                             .capacity = min_bytes,
                             .size = 0U};
    }

    void ReleaseCaptureBuffer(CaptureBuffer&& buffer) noexcept
    {
        const std::scoped_lock lock(async_mutex);
        RecycleStagingLocked(std::move(buffer));
    }

    bool PushOwnedImpl(std::uint64_t vsync, CaptureBuffer&& buffer, bool wait_for_space)
    {
        const std::size_t budget = max_memory_bytes_atomic.load(std::memory_order_acquire);
        if (budget == 0U || buffer.size > budget ||
            (buffer.size > 0U && (!buffer.data || buffer.size > buffer.capacity)))
        {
            ReleaseCaptureBuffer(std::move(buffer));
            return false;
        }
        if (!async_compress_atomic.load(std::memory_order_acquire))
        {
            const bool ok = PushSync(vsync, buffer.View(), nullptr);
            ReleaseCaptureBuffer(std::move(buffer));
            return ok;
        }
        {
            std::unique_lock lock(async_mutex);
            if (wait_for_space)
            {
                space_cv.wait(lock,
                              [this]
                              {
                                  return pending.size() < RewindBuffer::kMaxPendingAsyncSnapshots ||
                                         !worker_running || stop_requested;
                              });
            }
            else if (pending.size() >= RewindBuffer::kMaxPendingAsyncSnapshots && worker_running &&
                     !stop_requested)
            {
                RecycleStagingLocked(std::move(buffer));
                return false;
            }
            if (!worker_running || stop_requested)
            {
                lock.unlock();
                const bool ok = PushSync(vsync, buffer.View(), nullptr);
                ReleaseCaptureBuffer(std::move(buffer));
                return ok;
            }
            pending.push_back(PendingSnapshot{.vsync = vsync, .buffer = std::move(buffer)});
            UpdateStagingAccountingLocked();
        }
        async_cv.notify_one();
        return true;
    }

    bool PushImpl(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes, bool wait_for_space)
    {
        const std::size_t budget = max_memory_bytes_atomic.load(std::memory_order_acquire);
        if (budget == 0U || raw_bytes.size() > budget)
        {
            return false;
        }
        if (!async_compress_atomic.load(std::memory_order_acquire))
        {
            return PushSync(vsync, raw_bytes, nullptr);
        }
        CaptureBuffer staging = AcquireCaptureBuffer(raw_bytes.size());
        if (!raw_bytes.empty())
        {
            std::memcpy(staging.data.get(), raw_bytes.data(), raw_bytes.size());
        }
        staging.size = raw_bytes.size();
        return PushOwnedImpl(vsync, std::move(staging), wait_for_space);
    }

    void Clear()
    {
        FlushAsync();
        {
            const std::scoped_lock lock(async_mutex);
            std::vector<CaptureBuffer>().swap(free_staging);
            UpdateStagingAccountingLocked();
        }
        std::deque<Gop>().swap(gops);
        std::vector<std::uint8_t>().swap(active_keyframe);
        codec.ReleaseState();
        worker_scratch = core::memory::VirtualArena{};
        worker_scratch_bytes_atomic.store(0U, std::memory_order_relaxed);
        frame_count = 0;
        stored_bytes = 0;
        RefreshStatsCache();
    }
};

RewindBuffer::RewindBuffer(RewindConfig config) : m_impl(std::make_unique<Impl>(config)) {}

RewindBuffer::~RewindBuffer() = default;

void RewindBuffer::SetAsyncCompress(bool enabled)
{
    if (m_impl->async_compress_atomic.load(std::memory_order_acquire) == enabled)
    {
        return;
    }
    if (enabled)
    {
        m_impl->config.async_compress = true;
        m_impl->async_compress_atomic.store(true, std::memory_order_release);
        m_impl->StartWorker();
    }
    else
    {
        m_impl->StopWorker();
        m_impl->config.async_compress = false;
        m_impl->async_compress_atomic.store(false, std::memory_order_release);
    }
}

bool RewindBuffer::AsyncCompressEnabled() const noexcept
{
    return m_impl->async_compress_atomic.load(std::memory_order_acquire);
}

void RewindBuffer::FlushAsync() const
{
    m_impl->FlushAsync();
}

void RewindBuffer::Clear()
{
    m_impl->Clear();
}

RewindStats RewindBuffer::SnapshotStatsNonBlocking() const noexcept
{
    const std::scoped_lock lock(m_impl->stats_mutex);
    return m_impl->stats_cache;
}

void RewindBuffer::SetMemoryBudget(std::size_t bytes)
{
    m_impl->FlushAsync();
    m_impl->config.max_memory_bytes = bytes;
    m_impl->max_memory_bytes_atomic.store(bytes, std::memory_order_release);
    if (bytes == 0U || m_impl->frame_count == 0U)
    {
        m_impl->Clear();
        return;
    }
    if (m_impl->stored_bytes <= bytes)
    {
        m_impl->RefreshStatsCache();
        return;
    }
    std::uint64_t latest_vsync = 0;
    std::vector<std::uint8_t> latest_bytes;
    if (!PeekAt(m_impl->frame_count - 1U, latest_vsync, latest_bytes))
    {
        m_impl->Clear();
        return;
    }
    m_impl->EvictToBudget(latest_vsync, latest_bytes,
                          m_impl->EnsureWorkerScratch(latest_bytes.size()));
    if (m_impl->stored_bytes > bytes)
    {
        m_impl->Clear();
    }
    else
    {
        m_impl->RefreshStatsCache();
    }
}

std::size_t RewindBuffer::MemoryBudgetBytes() const noexcept
{
    return m_impl->max_memory_bytes_atomic.load(std::memory_order_acquire);
}

RewindBuffer::CaptureBuffer RewindBuffer::AcquireCaptureBuffer(std::size_t min_bytes)
{
    return m_impl->AcquireCaptureBuffer(min_bytes);
}

void RewindBuffer::ReleaseCaptureBuffer(CaptureBuffer&& buffer) noexcept
{
    m_impl->ReleaseCaptureBuffer(std::move(buffer));
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return m_impl->PushImpl(vsync, raw_bytes, true);
}

bool RewindBuffer::TryPush(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return m_impl->PushImpl(vsync, raw_bytes, false);
}

bool RewindBuffer::TryPushOwned(std::uint64_t vsync, CaptureBuffer&& buffer)
{
    return m_impl->PushOwnedImpl(vsync, std::move(buffer), false);
}

bool RewindBuffer::CanRewind() const
{
    m_impl->FlushAsync();
    return m_impl->frame_count > 0;
}

std::size_t RewindBuffer::Size() const
{
    m_impl->FlushAsync();
    return m_impl->frame_count;
}

std::size_t RewindBuffer::MemoryBytes() const
{
    m_impl->FlushAsync();
    return m_impl->stored_bytes;
}

std::size_t RewindBuffer::AllocatedBytes() const noexcept
{
    return m_impl->stored_bytes_atomic.load(std::memory_order_relaxed) +
           m_impl->active_keyframe_bytes_atomic.load(std::memory_order_relaxed) +
           m_impl->staging_bytes_atomic.load(std::memory_order_relaxed) +
           m_impl->worker_scratch_bytes_atomic.load(std::memory_order_relaxed) +
           m_impl->codec_state_bytes_atomic.load(std::memory_order_relaxed);
}

std::size_t RewindBuffer::GopCount() const
{
    m_impl->FlushAsync();
    return m_impl->gops.size();
}

bool RewindBuffer::Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes)
{
    m_impl->FlushAsync();
    if (m_impl->gops.empty())
    {
        return false;
    }
    Gop& top = m_impl->gops.back();
    if (top.deltas.empty())
    {
        out_vsync = top.keyframe_vsync;
        const bool ok = Impl::DecodeKeyframe(top, out_bytes);
        m_impl->stored_bytes -= top.total_bytes;
        --m_impl->frame_count;
        m_impl->gops.pop_back();
        if (m_impl->gops.empty())
        {
            std::vector<std::uint8_t>().swap(m_impl->active_keyframe);
        }
        else if (!Impl::DecodeKeyframe(m_impl->gops.back(), m_impl->active_keyframe))
        {
            std::vector<std::uint8_t>().swap(m_impl->active_keyframe);
        }
        m_impl->RefreshStatsCache();
        return ok;
    }

    const DeltaFrame popped = std::move(top.deltas.back());
    top.deltas.pop_back();
    out_vsync = popped.vsync;
    top.total_bytes -= popped.delta.size();
    m_impl->stored_bytes -= popped.delta.size();
    --m_impl->frame_count;
    if (m_impl->active_keyframe.size() != top.keyframe_raw_size &&
        !Impl::DecodeKeyframe(top, m_impl->active_keyframe))
    {
        std::vector<std::uint8_t>().swap(m_impl->active_keyframe);
        m_impl->RefreshStatsCache();
        return false;
    }
    m_impl->RefreshStatsCache();
    return runtime::Lz4DeltaCodec::Decode(m_impl->active_keyframe, popped.delta, out_bytes);
}

bool RewindBuffer::PeekAt(std::size_t index, std::uint64_t& out_vsync,
                          std::vector<std::uint8_t>& out_bytes) const
{
    m_impl->FlushAsync();
    if (index >= m_impl->frame_count)
    {
        return false;
    }
    const Gop* target_gop = nullptr;
    std::size_t local = 0;
    std::size_t cursor = 0;
    for (const Gop& gop : m_impl->gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            target_gop = &gop;
            local = index - cursor;
            break;
        }
        cursor += gop_frames;
    }
    if (target_gop == nullptr)
    {
        return false;
    }
    if (local == 0U)
    {
        out_vsync = target_gop->keyframe_vsync;
        return Impl::DecodeKeyframe(*target_gop, out_bytes);
    }
    const DeltaFrame& frame = target_gop->deltas[local - 1U];
    out_vsync = frame.vsync;
    if (target_gop == &m_impl->gops.back() &&
        m_impl->active_keyframe.size() == target_gop->keyframe_raw_size)
    {
        return runtime::Lz4DeltaCodec::Decode(m_impl->active_keyframe, frame.delta, out_bytes);
    }
    std::vector<std::uint8_t> base;
    if (!Impl::DecodeKeyframe(*target_gop, base))
    {
        return false;
    }
    return runtime::Lz4DeltaCodec::Decode(base, frame.delta, out_bytes);
}

std::optional<std::uint64_t> RewindBuffer::VSyncAt(std::size_t index) const
{
    m_impl->FlushAsync();
    if (index >= m_impl->frame_count)
    {
        return std::nullopt;
    }
    std::size_t cursor = 0;
    for (const Gop& gop : m_impl->gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            const std::size_t local = index - cursor;
            return local == 0U ? gop.keyframe_vsync : gop.deltas[local - 1U].vsync;
        }
        cursor += gop_frames;
    }
    return std::nullopt;
}

void RewindBuffer::TruncateTo(std::size_t keep_count)
{
    m_impl->FlushAsync();
    if (keep_count >= m_impl->frame_count)
    {
        return;
    }
    if (keep_count == 0U)
    {
        m_impl->Clear();
        return;
    }
    bool back_gop_dropped = false;
    while (m_impl->frame_count > keep_count && !m_impl->gops.empty())
    {
        Gop& top = m_impl->gops.back();
        const std::size_t gop_frames = 1U + top.deltas.size();
        const std::size_t excess = m_impl->frame_count - keep_count;
        if (excess >= gop_frames)
        {
            m_impl->stored_bytes -= top.total_bytes;
            m_impl->frame_count -= gop_frames;
            m_impl->gops.pop_back();
            back_gop_dropped = true;
            continue;
        }
        const std::size_t keep_deltas = top.deltas.size() - excess;
        for (std::size_t i = keep_deltas; i < top.deltas.size(); ++i)
        {
            const std::size_t delta_bytes = top.deltas[i].delta.size();
            top.total_bytes -= delta_bytes;
            m_impl->stored_bytes -= delta_bytes;
        }
        top.deltas.resize(keep_deltas);
        m_impl->frame_count = keep_count;
    }
    if (m_impl->gops.empty())
    {
        m_impl->Clear();
    }
    else
    {
        if (back_gop_dropped && !Impl::DecodeKeyframe(m_impl->gops.back(), m_impl->active_keyframe))
        {
            std::vector<std::uint8_t>().swap(m_impl->active_keyframe);
        }
        m_impl->RefreshStatsCache();
    }
}

} // namespace runtime
