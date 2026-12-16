#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine
{

class AssetSource;
class DiskWorker;

struct AssetCacheConfig
{
    static constexpr std::size_t kDefaultMaxBytes = 16UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kDefaultMaxEntries = 256UZ;

    std::size_t max_bytes = kDefaultMaxBytes;
    std::size_t max_entries = kDefaultMaxEntries;

    // Scales default LRU cache caps to host RAM (RPi3 <=2 GiB friendly).
    [[nodiscard]] static constexpr AssetCacheConfig ForSystemRamMiB(int system_ram_mib) noexcept
    {
        constexpr int kLowRamMiB = 1024;
        constexpr int kSmallRamMiB = 2048;
        constexpr int kMidRamMiB = 4096;
        constexpr std::size_t kMiB = 1024UZ * 1024UZ;
        constexpr std::size_t kLowBytes = 4UZ * kMiB;
        constexpr std::size_t kLowEntries = 64UZ;
        constexpr std::size_t kSmallBytes = 8UZ * kMiB;
        constexpr std::size_t kSmallEntries = 128UZ;
        constexpr std::size_t kMidBytes = 16UZ * kMiB;
        constexpr std::size_t kMidEntries = 256UZ;
        constexpr std::size_t kHighBytes = 32UZ * kMiB;
        constexpr std::size_t kHighEntries = 512UZ;
        if (system_ram_mib <= 0)
        {
            return {};
        }
        if (system_ram_mib <= kLowRamMiB)
        {
            return {.max_bytes = kLowBytes, .max_entries = kLowEntries};
        }
        if (system_ram_mib <= kSmallRamMiB)
        {
            return {.max_bytes = kSmallBytes, .max_entries = kSmallEntries};
        }
        if (system_ram_mib <= kMidRamMiB)
        {
            return {.max_bytes = kMidBytes, .max_entries = kMidEntries};
        }
        return {.max_bytes = kHighBytes, .max_entries = kHighEntries};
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

    BoundedByteLruCache(const BoundedByteLruCache&) = delete;
    BoundedByteLruCache& operator=(const BoundedByteLruCache&) = delete;

    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool IsEnabled() const noexcept;

    [[nodiscard]] BytesPtr Get(std::string_view key);
    BytesPtr Put(std::string key, std::vector<std::uint8_t> bytes);

    [[nodiscard]] BytesPtr GetOrLoad(std::string_view key, const LoaderFn& loader);

    [[nodiscard]] BytesPtr DecompressLz77Cached(std::string_view key,
                                                std::span<const std::uint8_t> compressed,
                                                const Lz77DecompressFn& decompressor);

    bool Prefetch(std::string key, LoaderFn loader, DiskWorker& worker);

    bool PrefetchAsset(std::string_view vfs_path, std::shared_ptr<const AssetSource> vfs,
                       DiskWorker& worker, std::size_t max_bytes = 0U);

    void Clear();

    [[nodiscard]] AssetCacheStats Stats() const;

private:
    struct TransparentStringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
    };

    struct Entry
    {
        std::string key;
        BytesPtr payload;
        std::size_t bytes = 0U;
    };

    using LruList = std::list<Entry>;
    using IndexMap =
        std::unordered_map<std::string, LruList::iterator, TransparentStringHash, std::equal_to<>>;

    void EvictToBudgetLocked();
    void CompletePrefetch(const std::string& key, std::optional<std::vector<std::uint8_t>> loaded);

    AssetCacheConfig m_config{};
    mutable std::mutex m_mutex;
    bool m_enabled = true;
    LruList m_lru;
    IndexMap m_index;
    std::unordered_set<std::string> m_in_flight;
    std::size_t m_bytes_used = 0U;
    std::uint64_t m_hits = 0U;
    std::uint64_t m_misses = 0U;
    std::uint64_t m_evictions = 0U;
    std::uint64_t m_prefetch_enqueued = 0U;
    std::uint64_t m_prefetch_completed = 0U;
};

} // namespace engine
