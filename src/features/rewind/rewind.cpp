#include "features/rewind/rewind.h"

#include "base/memory/arena.h"
#include "base/memory/scratch_arena.h"
#include "base/snapshot_codec.h"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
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
constexpr std::size_t kWorkerScratchOverheadBytes = 64UZ * 1024UZ;
constexpr std::size_t kWorkerScratchMultiplier = 3U;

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
    std::vector<std::uint8_t> raw;
};
} // namespace

struct RewindBuffer::Impl
{
    RewindConfig config{};
    core::Lz4DeltaCodec codec;
    std::deque<Gop> gops;
    std::vector<std::uint8_t> active_keyframe;
    core::memory::ScratchLease scratch_lease;
    std::size_t frame_count = 0;
    std::size_t stored_bytes = 0;

    mutable std::mutex stats_mutex;
    RewindStats stats_cache{};

    mutable std::mutex async_mutex;
    mutable std::condition_variable async_cv;
    mutable std::condition_variable space_cv;
    mutable std::condition_variable idle_cv;
    std::deque<PendingSnapshot> pending;
    std::vector<std::vector<std::uint8_t>> free_staging;
    std::unique_ptr<core::memory::HeapArena> worker_scratch;
    bool worker_running = false;
    bool stop_requested = false;
    bool in_flight = false;
    std::thread worker;

    explicit Impl(RewindConfig cfg) : config(cfg)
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
        const std::scoped_lock lock(async_mutex);
        if (worker_running)
        {
            return;
        }
        stop_requested = false;
        worker_running = true;
        worker = std::thread([this] { WorkerLoop(); });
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
        free_staging.clear();
        worker_scratch.reset();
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
        const std::size_t needed =
            std::max(kMinWorkerScratchBytes,
                     (raw_bytes * kWorkerScratchMultiplier) + kWorkerScratchOverheadBytes);
        if (!worker_scratch || worker_scratch->Get().Capacity() < needed)
        {
            worker_scratch = std::make_unique<core::memory::HeapArena>(needed);
        }
        worker_scratch->Reset();
        return worker_scratch->Get();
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
            lock.unlock();
            space_cv.notify_one();

            core::memory::Arena& scratch = EnsureWorkerScratch(job.raw.size());
            (void)PushSync(job.vsync, job.raw, &scratch);

            lock.lock();
            if (free_staging.size() < RewindBuffer::kMaxPendingAsyncSnapshots)
            {
                free_staging.push_back(std::move(job.raw));
            }
            in_flight = false;
            if (pending.empty())
            {
                idle_cv.notify_all();
            }
        }
    }

    void RefreshStatsCache() noexcept
    {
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
        return core::Lz4DeltaCodec::Decompress(gop.keyframe, out_bytes);
    }

    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                      core::memory::Arena* arena)
    {
        Gop gop;
        gop.keyframe_vsync = vsync;
        gop.keyframe_raw_size = raw_bytes.size();
        const bool compressed = arena != nullptr ? codec.Compress(raw_bytes, gop.keyframe, *arena)
                                                 : codec.Compress(raw_bytes, gop.keyframe);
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
                       core::memory::Arena* arena)
    {
        while (gops.size() > 1U && stored_bytes > config.max_memory_bytes)
        {
            const Gop& oldest = gops.front();
            stored_bytes -= oldest.total_bytes;
            frame_count -= 1U + oldest.deltas.size();
            gops.pop_front();
        }
        if (stored_bytes > config.max_memory_bytes)
        {
            std::deque<Gop>().swap(gops);
            std::vector<std::uint8_t>().swap(active_keyframe);
            frame_count = 0;
            stored_bytes = 0;
            PushKeyframe(latest_vsync, latest_bytes, arena);
        }
    }

    bool PushSync(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                  core::memory::Arena* arena)
    {
        if (config.max_memory_bytes == 0U || raw_bytes.size() > config.max_memory_bytes)
        {
            return false;
        }
        if (arena == nullptr)
        {
            scratch_lease.Acquire();
        }
        const bool within_gop_budget =
            !gops.empty() && gops.back().total_bytes < (config.max_memory_bytes / 2U);
        const bool can_delta = !gops.empty() && within_gop_budget &&
                               (1U + gops.back().deltas.size() < config.keyframe_interval) &&
                               (raw_bytes.size() == gops.back().keyframe_raw_size) &&
                               (active_keyframe.size() == raw_bytes.size());
        if (can_delta)
        {
            std::vector<std::uint8_t> delta;
            const bool encoded = arena != nullptr
                                     ? codec.Encode(active_keyframe, raw_bytes, delta, *arena)
                                     : codec.Encode(active_keyframe, raw_bytes, delta);
            if (encoded && delta.size() <= raw_bytes.size())
            {
                const std::size_t delta_bytes = delta.size();
                gops.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(delta)});
                gops.back().total_bytes += delta_bytes;
                stored_bytes += delta_bytes;
                ++frame_count;
                EvictToBudget(vsync, raw_bytes, arena);
                RefreshStatsCache();
                return true;
            }
        }
        PushKeyframe(vsync, raw_bytes, arena);
        EvictToBudget(vsync, raw_bytes, arena);
        RefreshStatsCache();
        return true;
    }

    bool PushImpl(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes, bool wait_for_space)
    {
        if (config.max_memory_bytes == 0U || raw_bytes.size() > config.max_memory_bytes)
        {
            return false;
        }
        if (!config.async_compress)
        {
            return PushSync(vsync, raw_bytes, nullptr);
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
                return false;
            }
            if (!worker_running || stop_requested)
            {
                lock.unlock();
                return PushSync(vsync, raw_bytes, nullptr);
            }
            std::vector<std::uint8_t> staging;
            if (!free_staging.empty())
            {
                staging = std::move(free_staging.back());
                free_staging.pop_back();
            }
            staging.assign(raw_bytes.begin(), raw_bytes.end());
            pending.push_back(PendingSnapshot{.vsync = vsync, .raw = std::move(staging)});
        }
        async_cv.notify_one();
        return true;
    }

    void Clear()
    {
        FlushAsync();
        {
            const std::scoped_lock lock(async_mutex);
            std::vector<std::vector<std::uint8_t>>().swap(free_staging);
        }
        std::deque<Gop>().swap(gops);
        std::vector<std::uint8_t>().swap(active_keyframe);
        codec.ReleaseState();
        scratch_lease.Release();
        worker_scratch.reset();
        frame_count = 0;
        stored_bytes = 0;
        RefreshStatsCache();
    }
};

RewindBuffer::RewindBuffer(RewindConfig config) : m_impl(std::make_unique<Impl>(config)) {}

RewindBuffer::~RewindBuffer() = default;

void RewindBuffer::SetAsyncCompress(bool enabled)
{
    if (m_impl->config.async_compress == enabled)
    {
        return;
    }
    if (enabled)
    {
        m_impl->config.async_compress = true;
        m_impl->StartWorker();
    }
    else
    {
        m_impl->StopWorker();
        m_impl->config.async_compress = false;
    }
}

bool RewindBuffer::AsyncCompressEnabled() const noexcept
{
    return m_impl->config.async_compress;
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
    if (bytes == 0U || m_impl->frame_count == 0U)
    {
        m_impl->Clear();
        return;
    }
    if (m_impl->stored_bytes <= bytes)
    {
        return;
    }
    std::uint64_t latest_vsync = 0;
    std::vector<std::uint8_t> latest_bytes;
    if (!PeekAt(m_impl->frame_count - 1U, latest_vsync, latest_bytes))
    {
        m_impl->Clear();
        return;
    }
    m_impl->EvictToBudget(latest_vsync, latest_bytes, nullptr);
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
    return m_impl->config.max_memory_bytes;
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return m_impl->PushImpl(vsync, raw_bytes, true);
}

bool RewindBuffer::TryPush(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return m_impl->PushImpl(vsync, raw_bytes, false);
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
            m_impl->active_keyframe.clear();
        }
        else
        {
            (void)Impl::DecodeKeyframe(m_impl->gops.back(), m_impl->active_keyframe);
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
    m_impl->RefreshStatsCache();
    return core::Lz4DeltaCodec::Decode(m_impl->active_keyframe, popped.delta, out_bytes);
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
        return core::Lz4DeltaCodec::Decode(m_impl->active_keyframe, frame.delta, out_bytes);
    }
    std::vector<std::uint8_t> base;
    if (!Impl::DecodeKeyframe(*target_gop, base))
    {
        return false;
    }
    return core::Lz4DeltaCodec::Decode(base, frame.delta, out_bytes);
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
        if (back_gop_dropped)
        {
            (void)Impl::DecodeKeyframe(m_impl->gops.back(), m_impl->active_keyframe);
        }
        m_impl->RefreshStatsCache();
    }
}

} // namespace runtime
