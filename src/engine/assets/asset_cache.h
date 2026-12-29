#pragma once

#include "engine/core/math/math.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::jobs
{
class TaskPool;
} // namespace core::jobs

namespace runtime
{

class AssetSource;
class DiskWorker;

struct AssetCacheConfig
{
    static constexpr std::size_t kDefaultMaxBytes = std::numeric_limits<std::size_t>::max();
    static constexpr std::size_t kDefaultMaxEntries = std::numeric_limits<std::size_t>::max();

    std::size_t max_bytes = kDefaultMaxBytes;
    std::size_t max_entries = kDefaultMaxEntries;

    // Host RAM guides retention only. Eviction never limits asset reads.
    [[nodiscard]] static constexpr AssetCacheConfig ForSystemRamMiB(int system_ram_mib) noexcept
    {
        constexpr std::size_t kBaseBytes = 4UZ * 1024UZ * 1024UZ;
        constexpr std::size_t kBaseEntries = 64UZ;
        const std::size_t scale = core::math::SystemRamCacheTierScale(system_ram_mib);
        return scale == 0UZ ? AssetCacheConfig{}
                            : AssetCacheConfig{.max_bytes = kBaseBytes * scale,
                                               .max_entries = kBaseEntries * scale};
    }
};

struct AssetCacheStats
{
    std::uint64_t hits = 0U;
    std::uint64_t misses = 0U;
    std::uint64_t evictions = 0U;
    std::uint64_t prefetch_enqueued = 0U;
    std::uint64_t prefetch_completed = 0U;
    std::size_t bytes_used = 0U;
    std::size_t entry_count = 0U;
    std::size_t in_flight_count = 0U;
};

// Strictly bounded O(1) LRU cache for decompressed EMI/LZ77 and AssetSource payloads,
// with asynchronous DiskWorker prefetch and in-flight deduplication.
class BoundedByteLruCache final : public std::enable_shared_from_this<BoundedByteLruCache>
{
public:
    using BytesPtr = std::shared_ptr<const std::vector<std::uint8_t>>;
    using LoaderFn = std::function<std::optional<std::vector<std::uint8_t>>()>;
    using Lz77DecompressFn =
        std::function<std::optional<std::vector<std::uint8_t>>(std::span<const std::uint8_t>)>;

    explicit BoundedByteLruCache(AssetCacheConfig config = {});
    ~BoundedByteLruCache();

    BoundedByteLruCache(const BoundedByteLruCache&) = delete;
    BoundedByteLruCache& operator=(const BoundedByteLruCache&) = delete;

    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool IsEnabled() const noexcept;

    [[nodiscard]] BytesPtr Get(std::string_view key);
    BytesPtr Put(std::string key, std::vector<std::uint8_t> bytes);

    [[nodiscard]] BytesPtr DecompressLz77Cached(std::string_view key,
                                                std::span<const std::uint8_t> compressed,
                                                const Lz77DecompressFn& decompressor);

    bool Prefetch(std::string key, LoaderFn loader, DiskWorker& worker);
    bool Prefetch(std::string key, LoaderFn loader, core::jobs::TaskPool& pool);

    bool PrefetchAsset(std::string_view vfs_path, std::shared_ptr<const AssetSource> vfs,
                       DiskWorker& worker, std::size_t max_bytes = 0U);

    void Clear();

    [[nodiscard]] AssetCacheStats Stats() const;

private:
    struct Impl;

    bool PrefetchWith(std::string key, LoaderFn loader,
                      const std::function<bool(std::function<void()>)>& enqueue);
    void CompletePrefetch(const std::string& key, std::uint64_t expected_generation,
                          std::optional<std::vector<std::uint8_t>> loaded);

    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
