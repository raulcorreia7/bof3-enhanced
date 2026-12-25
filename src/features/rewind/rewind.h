#pragma once

#include "base/arena.h"
#include "base/scratch_arena.h"
#include "base/snapshot_codec.h"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace runtime
{

inline constexpr std::size_t kDefaultRewindBytes = 32UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kDefaultKeyframeInterval = 16U;

struct RewindConfig
{
    std::size_t max_memory_bytes = kDefaultRewindBytes;
    std::size_t keyframe_interval = kDefaultKeyframeInterval;
    bool async_compress = false;
};

struct RewindStats
{
    std::size_t frame_count = 0U;
    std::size_t memory_bytes = 0U;
    std::uint64_t oldest_vsync = 0U;
    std::uint64_t newest_vsync = 0U;
};

class RewindBuffer
{
public:
    static constexpr std::size_t kMaxPendingAsyncSnapshots = 2U;

    explicit RewindBuffer(RewindConfig config = {});
    ~RewindBuffer();

    RewindBuffer(const RewindBuffer&) = delete;
    RewindBuffer& operator=(const RewindBuffer&) = delete;

    void SetAsyncCompress(bool enabled);

    [[nodiscard]] bool AsyncCompressEnabled() const noexcept { return m_config.async_compress; }

    void FlushAsync() const;

    bool Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    bool TryPush(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    [[nodiscard]] RewindStats SnapshotStatsNonBlocking() const noexcept;

    [[nodiscard]] bool CanRewind() const;

    [[nodiscard]] bool Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes);

    [[nodiscard]] bool PeekAt(std::size_t index, std::uint64_t& out_vsync,
                              std::vector<std::uint8_t>& out_bytes) const;

    [[nodiscard]] std::optional<std::uint64_t> VSyncAt(std::size_t index) const;

    void TruncateTo(std::size_t keep_count);

    void SetMemoryBudget(std::size_t bytes);

    [[nodiscard]] std::size_t MemoryBudgetBytes() const { return m_config.max_memory_bytes; }

    [[nodiscard]] std::size_t Size() const;

    [[nodiscard]] std::size_t MemoryBytes() const;

    [[nodiscard]] std::size_t GopCount() const;

    void Clear();

private:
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

    bool PushImpl(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                  bool wait_for_space);
    bool PushSync(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes, core::Arena* arena);
    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes,
                      core::Arena* arena);
    void EvictToBudget(std::uint64_t latest_vsync, std::span<const std::uint8_t> latest_bytes,
                       core::Arena* arena);
    void RefreshStatsCache() noexcept;
    [[nodiscard]] static bool DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes);

    void StartWorker();
    void StopWorker();
    void WorkerLoop();
    core::Arena& EnsureWorkerScratch(std::size_t raw_bytes);

    RewindConfig m_config{};
    core::Lz4DeltaCodec m_codec;
    std::deque<Gop> m_gops;
    std::vector<std::uint8_t> m_active_keyframe;
    core::ScratchLease m_scratch_lease;
    std::size_t m_frame_count = 0;
    std::size_t m_stored_bytes = 0;

    mutable std::mutex m_stats_mutex;
    RewindStats m_stats_cache{};

    mutable std::mutex m_async_mutex;
    mutable std::condition_variable m_async_cv;
    mutable std::condition_variable m_space_cv;
    mutable std::condition_variable m_idle_cv;
    std::deque<PendingSnapshot> m_pending;
    std::vector<std::vector<std::uint8_t>> m_free_staging;
    std::unique_ptr<core::HeapArena> m_worker_scratch;
    std::thread m_worker;
    bool m_worker_running = false;
    bool m_stop_requested = false;
    bool m_in_flight = false;
};

} // namespace runtime
