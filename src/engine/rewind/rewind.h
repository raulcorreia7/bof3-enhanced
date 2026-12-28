#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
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

    struct CaptureBuffer
    {
        std::unique_ptr<std::uint8_t[]> data;
        std::size_t capacity = 0U;
        std::size_t size = 0U;

        [[nodiscard]] std::span<std::uint8_t> WritableSpan() noexcept
        {
            return {data.get(), capacity};
        }

        [[nodiscard]] std::span<const std::uint8_t> View() const noexcept
        {
            return {data.get(), size};
        }
    };

    explicit RewindBuffer(RewindConfig config = {});
    ~RewindBuffer();

    RewindBuffer(const RewindBuffer&) = delete;
    RewindBuffer& operator=(const RewindBuffer&) = delete;
    RewindBuffer(RewindBuffer&&) = delete;
    RewindBuffer& operator=(RewindBuffer&&) = delete;

    void SetAsyncCompress(bool enabled);

    [[nodiscard]] bool AsyncCompressEnabled() const noexcept;

    void FlushAsync() const;

    [[nodiscard]] CaptureBuffer AcquireCaptureBuffer(std::size_t min_bytes);
    void ReleaseCaptureBuffer(CaptureBuffer&& buffer) noexcept;
    bool Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    bool TryPush(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    bool TryPushOwned(std::uint64_t vsync, CaptureBuffer&& buffer);
    [[nodiscard]] RewindStats SnapshotStatsNonBlocking() const noexcept;

    [[nodiscard]] bool CanRewind() const;

    [[nodiscard]] bool Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes);

    [[nodiscard]] bool PeekAt(std::size_t index, std::uint64_t& out_vsync,
                              std::vector<std::uint8_t>& out_bytes) const;

    [[nodiscard]] std::optional<std::uint64_t> VSyncAt(std::size_t index) const;

    void TruncateTo(std::size_t keep_count);

    void SetMemoryBudget(std::size_t bytes);

    [[nodiscard]] std::size_t MemoryBudgetBytes() const noexcept;

    [[nodiscard]] std::size_t Size() const;

    [[nodiscard]] std::size_t MemoryBytes() const;

    [[nodiscard]] std::size_t AllocatedBytes() const noexcept;

    [[nodiscard]] std::size_t GopCount() const;

    void Clear();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
