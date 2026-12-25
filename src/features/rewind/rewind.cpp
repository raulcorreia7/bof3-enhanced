#include "features/rewind/rewind.h"

#include "base/arena.h"
#include "base/snapshot_codec.h"

#include <algorithm>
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
} // namespace

RewindBuffer::RewindBuffer(RewindConfig config) : m_config(config)
{
    if (m_config.keyframe_interval == 0U)
    {
        m_config.keyframe_interval = 1U;
    }
    if (m_config.async_compress)
    {
        StartWorker();
    }
}

RewindBuffer::~RewindBuffer()
{
    StopWorker();
}

void RewindBuffer::SetAsyncCompress(bool enabled)
{
    if (m_config.async_compress == enabled)
    {
        return;
    }
    if (enabled)
    {
        m_config.async_compress = true;
        StartWorker();
    }
    else
    {
        StopWorker();
        m_config.async_compress = false;
    }
}

void RewindBuffer::StartWorker()
{
    const std::scoped_lock lock(m_async_mutex);
    if (m_worker_running)
    {
        return;
    }
    m_stop_requested = false;
    m_worker_running = true;
    m_worker = std::thread([this] { WorkerLoop(); });
}

void RewindBuffer::StopWorker()
{
    FlushAsync();
    {
        const std::scoped_lock lock(m_async_mutex);
        if (!m_worker_running)
        {
            return;
        }
        m_stop_requested = true;
        m_worker_running = false;
    }
    m_async_cv.notify_all();
    m_space_cv.notify_all();
    if (m_worker.joinable())
    {
        m_worker.join();
    }
    m_free_staging.clear();
    m_worker_scratch.reset();
}

void RewindBuffer::FlushAsync() const
{
    std::unique_lock lock(m_async_mutex);
    if (!m_worker_running && m_pending.empty() && !m_in_flight)
    {
        return;
    }
    m_idle_cv.wait(lock, [this] { return m_pending.empty() && !m_in_flight; });
}

core::Arena& RewindBuffer::EnsureWorkerScratch(std::size_t raw_bytes)
{
    const std::size_t needed =
        std::max(kMinWorkerScratchBytes,
                 (raw_bytes * kWorkerScratchMultiplier) + kWorkerScratchOverheadBytes);
    if (!m_worker_scratch || m_worker_scratch->Get().Capacity() < needed)
    {
        m_worker_scratch = std::make_unique<core::HeapArena>(needed);
    }
    m_worker_scratch->Reset();
    return m_worker_scratch->Get();
}

void RewindBuffer::WorkerLoop()
{
    std::unique_lock lock(m_async_mutex);
    for (;;)
    {
        m_async_cv.wait(lock, [this] { return !m_pending.empty() || m_stop_requested; });
        if (m_pending.empty() && m_stop_requested)
        {
            break;
        }
        PendingSnapshot job = std::move(m_pending.front());
        m_pending.pop_front();
        m_in_flight = true;
        lock.unlock();
        m_space_cv.notify_one();

        core::Arena& scratch = EnsureWorkerScratch(job.raw.size());
        (void)PushSync(job.vsync, job.raw, &scratch);

        lock.lock();
        if (m_free_staging.size() < kMaxPendingAsyncSnapshots)
        {
            m_free_staging.push_back(std::move(job.raw));
        }
        m_in_flight = false;
        if (m_pending.empty())
        {
            m_idle_cv.notify_all();
        }
    }
}

void RewindBuffer::Clear()
{
    FlushAsync();
    {
        const std::scoped_lock lock(m_async_mutex);
        std::vector<std::vector<std::uint8_t>>().swap(m_free_staging);
    }
    std::deque<Gop>().swap(m_gops);
    std::vector<std::uint8_t>().swap(m_active_keyframe);
    m_codec.ReleaseState();
    m_scratch_lease.Release();
    m_worker_scratch.reset();
    m_frame_count = 0;
    m_stored_bytes = 0;
    RefreshStatsCache();
}

void RewindBuffer::RefreshStatsCache() noexcept
{
    RewindStats next{};
    next.frame_count = m_frame_count;
    next.memory_bytes = m_stored_bytes;
    if (!m_gops.empty())
    {
        next.oldest_vsync = m_gops.front().keyframe_vsync;
        const Gop& back = m_gops.back();
        next.newest_vsync = back.deltas.empty() ? back.keyframe_vsync : back.deltas.back().vsync;
    }
    const std::scoped_lock lock(m_stats_mutex);
    m_stats_cache = next;
}

RewindStats RewindBuffer::SnapshotStatsNonBlocking() const noexcept
{
    const std::scoped_lock lock(m_stats_mutex);
    return m_stats_cache;
}

void RewindBuffer::SetMemoryBudget(std::size_t bytes)
{
    FlushAsync();
    m_config.max_memory_bytes = bytes;
    if (bytes == 0U || m_frame_count == 0U)
    {
        Clear();
        return;
    }
    if (m_stored_bytes <= bytes)
    {
        return;
    }
    std::uint64_t latest_vsync = 0;
    std::vector<std::uint8_t> latest_bytes;
    if (!PeekAt(m_frame_count - 1U, latest_vsync, latest_bytes))
    {
        Clear();
        return;
    }
    EvictToBudget(latest_vsync, latest_bytes, nullptr);
    if (m_stored_bytes > bytes)
    {
        Clear();
    }
    else
    {
        RefreshStatsCache();
    }
}

bool RewindBuffer::DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes)
{
    if (!gop.keyframe_compressed)
    {
        out_bytes = gop.keyframe;
        return true;
    }
    return core::Lz4DeltaCodec::Decompress(gop.keyframe, out_bytes);
}

void RewindBuffer::PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                                core::Arena* arena)
{
    Gop gop;
    gop.keyframe_vsync = vsync;
    gop.keyframe_raw_size = raw_bytes.size();
    const bool compressed = arena != nullptr ? m_codec.Compress(raw_bytes, gop.keyframe, *arena)
                                             : m_codec.Compress(raw_bytes, gop.keyframe);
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
    m_stored_bytes += gop.total_bytes;
    ++m_frame_count;
    m_gops.push_back(std::move(gop));
    m_active_keyframe.assign(raw_bytes.begin(), raw_bytes.end());
}

void RewindBuffer::EvictToBudget(std::uint64_t latest_vsync,
                                 std::span<const std::uint8_t> latest_bytes, core::Arena* arena)
{
    while (m_gops.size() > 1U && m_stored_bytes > m_config.max_memory_bytes)
    {
        const Gop& oldest = m_gops.front();
        m_stored_bytes -= oldest.total_bytes;
        m_frame_count -= 1U + oldest.deltas.size();
        m_gops.pop_front();
    }
    if (m_stored_bytes > m_config.max_memory_bytes)
    {
        std::deque<Gop>().swap(m_gops);
        std::vector<std::uint8_t>().swap(m_active_keyframe);
        m_frame_count = 0;
        m_stored_bytes = 0;
        PushKeyframe(latest_vsync, latest_bytes, arena);
    }
}

bool RewindBuffer::PushSync(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                            core::Arena* arena)
{
    if (m_config.max_memory_bytes == 0U || raw_bytes.size() > m_config.max_memory_bytes)
    {
        return false;
    }
    if (arena == nullptr)
    {
        m_scratch_lease.Acquire();
    }
    const bool within_gop_budget =
        !m_gops.empty() && m_gops.back().total_bytes < (m_config.max_memory_bytes / 2U);
    const bool can_delta = !m_gops.empty() && within_gop_budget &&
                           (1U + m_gops.back().deltas.size() < m_config.keyframe_interval) &&
                           (raw_bytes.size() == m_gops.back().keyframe_raw_size) &&
                           (m_active_keyframe.size() == raw_bytes.size());
    if (can_delta)
    {
        std::vector<std::uint8_t> delta;
        const bool encoded = arena != nullptr
                                 ? m_codec.Encode(m_active_keyframe, raw_bytes, delta, *arena)
                                 : m_codec.Encode(m_active_keyframe, raw_bytes, delta);
        if (encoded && delta.size() <= raw_bytes.size())
        {
            const std::size_t delta_bytes = delta.size();
            m_gops.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(delta)});
            m_gops.back().total_bytes += delta_bytes;
            m_stored_bytes += delta_bytes;
            ++m_frame_count;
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

bool RewindBuffer::PushImpl(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                            bool wait_for_space)
{
    if (m_config.max_memory_bytes == 0U || raw_bytes.size() > m_config.max_memory_bytes)
    {
        return false;
    }
    if (!m_config.async_compress)
    {
        return PushSync(vsync, raw_bytes, nullptr);
    }
    {
        std::unique_lock lock(m_async_mutex);
        if (wait_for_space)
        {
            m_space_cv.wait(lock,
                            [this]
                            {
                                return m_pending.size() < kMaxPendingAsyncSnapshots ||
                                       !m_worker_running || m_stop_requested;
                            });
        }
        else if (m_pending.size() >= kMaxPendingAsyncSnapshots && m_worker_running &&
                 !m_stop_requested)
        {
            return false;
        }
        if (!m_worker_running || m_stop_requested)
        {
            lock.unlock();
            return PushSync(vsync, raw_bytes, nullptr);
        }
        std::vector<std::uint8_t> staging;
        if (!m_free_staging.empty())
        {
            staging = std::move(m_free_staging.back());
            m_free_staging.pop_back();
        }
        staging.assign(raw_bytes.begin(), raw_bytes.end());
        m_pending.push_back(PendingSnapshot{.vsync = vsync, .raw = std::move(staging)});
    }
    m_async_cv.notify_one();
    return true;
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return PushImpl(vsync, raw_bytes, true);
}

bool RewindBuffer::TryPush(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    return PushImpl(vsync, raw_bytes, false);
}

bool RewindBuffer::CanRewind() const
{
    FlushAsync();
    return m_frame_count > 0;
}

std::size_t RewindBuffer::Size() const
{
    FlushAsync();
    return m_frame_count;
}

std::size_t RewindBuffer::MemoryBytes() const
{
    FlushAsync();
    return m_stored_bytes;
}

std::size_t RewindBuffer::GopCount() const
{
    FlushAsync();
    return m_gops.size();
}

bool RewindBuffer::Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes)
{
    FlushAsync();
    if (m_gops.empty())
    {
        return false;
    }
    Gop& top = m_gops.back();
    if (top.deltas.empty())
    {
        out_vsync = top.keyframe_vsync;
        const bool ok = DecodeKeyframe(top, out_bytes);
        m_stored_bytes -= top.total_bytes;
        --m_frame_count;
        m_gops.pop_back();
        if (m_gops.empty())
        {
            m_active_keyframe.clear();
        }
        else
        {
            (void)DecodeKeyframe(m_gops.back(), m_active_keyframe);
        }
        RefreshStatsCache();
        return ok;
    }

    const DeltaFrame popped = std::move(top.deltas.back());
    top.deltas.pop_back();
    out_vsync = popped.vsync;
    top.total_bytes -= popped.delta.size();
    m_stored_bytes -= popped.delta.size();
    --m_frame_count;
    RefreshStatsCache();
    return core::Lz4DeltaCodec::Decode(m_active_keyframe, popped.delta, out_bytes);
}

bool RewindBuffer::PeekAt(std::size_t index, std::uint64_t& out_vsync,
                          std::vector<std::uint8_t>& out_bytes) const
{
    FlushAsync();
    if (index >= m_frame_count)
    {
        return false;
    }
    const Gop* target_gop = nullptr;
    std::size_t local = 0;
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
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
        return DecodeKeyframe(*target_gop, out_bytes);
    }
    const DeltaFrame& frame = target_gop->deltas[local - 1U];
    out_vsync = frame.vsync;
    if (target_gop == &m_gops.back() && m_active_keyframe.size() == target_gop->keyframe_raw_size)
    {
        return core::Lz4DeltaCodec::Decode(m_active_keyframe, frame.delta, out_bytes);
    }
    std::vector<std::uint8_t> base;
    if (!DecodeKeyframe(*target_gop, base))
    {
        return false;
    }
    return core::Lz4DeltaCodec::Decode(base, frame.delta, out_bytes);
}

std::optional<std::uint64_t> RewindBuffer::VSyncAt(std::size_t index) const
{
    FlushAsync();
    if (index >= m_frame_count)
    {
        return std::nullopt;
    }
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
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
    FlushAsync();
    if (keep_count >= m_frame_count)
    {
        return;
    }
    if (keep_count == 0U)
    {
        Clear();
        return;
    }
    bool back_gop_dropped = false;
    while (m_frame_count > keep_count && !m_gops.empty())
    {
        Gop& top = m_gops.back();
        const std::size_t gop_frames = 1U + top.deltas.size();
        const std::size_t excess = m_frame_count - keep_count;
        if (excess >= gop_frames)
        {
            m_stored_bytes -= top.total_bytes;
            m_frame_count -= gop_frames;
            m_gops.pop_back();
            back_gop_dropped = true;
            continue;
        }
        const std::size_t keep_deltas = top.deltas.size() - excess;
        for (std::size_t i = keep_deltas; i < top.deltas.size(); ++i)
        {
            const std::size_t delta_bytes = top.deltas[i].delta.size();
            top.total_bytes -= delta_bytes;
            m_stored_bytes -= delta_bytes;
        }
        top.deltas.resize(keep_deltas);
        m_frame_count = keep_count;
    }
    if (m_gops.empty())
    {
        Clear();
    }
    else
    {
        if (back_gop_dropped)
        {
            (void)DecodeKeyframe(m_gops.back(), m_active_keyframe);
        }
        RefreshStatsCache();
    }
}

} // namespace runtime
