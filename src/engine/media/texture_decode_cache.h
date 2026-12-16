#pragma once

#include "engine/media/image_decode.h"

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
class DiskWorker;
}

namespace engine::media
{

struct TextureDecodeCacheConfig
{
    static constexpr std::size_t kDefaultMaxBytes = 32UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kDefaultMaxEntries = 256UZ;

    std::size_t max_bytes = kDefaultMaxBytes;
    std::size_t max_entries = kDefaultMaxEntries;

    // Scales default decoded-texture LRU cache caps to host RAM (RPi3 <=2 GiB friendly).
    [[nodiscard]] static constexpr TextureDecodeCacheConfig
    ForSystemRamMiB(int system_ram_mib) noexcept
    {
        constexpr int kLowRamMiB = 1024;
        constexpr int kSmallRamMiB = 2048;
        constexpr int kMidRamMiB = 4096;
        constexpr std::size_t kMiB = 1024UZ * 1024UZ;
        constexpr std::size_t kLowBytes = 8UZ * kMiB;
        constexpr std::size_t kLowEntries = 64UZ;
        constexpr std::size_t kSmallBytes = 16UZ * kMiB;
        constexpr std::size_t kSmallEntries = 128UZ;
        constexpr std::size_t kMidBytes = 32UZ * kMiB;
        constexpr std::size_t kMidEntries = 256UZ;
        constexpr std::size_t kHighBytes = 64UZ * kMiB;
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

struct TextureDecodeCacheStats
{
    std::uint64_t hits = 0U;
    std::uint64_t misses = 0U;
    std::uint64_t evictions = 0U;
    std::uint64_t async_enqueued = 0U;
    std::uint64_t async_completed = 0U;
    std::size_t bytes_used = 0U;
    std::size_t entry_count = 0U;
    std::size_t in_flight_count = 0U;
};

// Bounded O(1) LRU cache of pre-decoded RGBA8888 mod textures with off-thread
// decode on DiskWorker via media::DecodeRgba (Wuffs -> stb_image).
class TextureDecodeCache final : public std::enable_shared_from_this<TextureDecodeCache>
{
public:
    using ImagePtr = std::shared_ptr<const DecodedImage>;
    using EncodedLoaderFn = std::function<std::optional<std::vector<std::uint8_t>>()>;

    explicit TextureDecodeCache(TextureDecodeCacheConfig config = {});

    TextureDecodeCache(const TextureDecodeCache&) = delete;
    TextureDecodeCache& operator=(const TextureDecodeCache&) = delete;

    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool IsEnabled() const noexcept;

    [[nodiscard]] ImagePtr TryGet(std::string_view key);
    ImagePtr Insert(std::string key, DecodedImage image);

    [[nodiscard]] ImagePtr DecodeOrGet(std::string_view key, std::span<const std::uint8_t> encoded,
                                       const ImageDecodeLimits& limits = {});

    bool RequestAsyncDecode(std::string key, EncodedLoaderFn loader, DiskWorker& worker,
                            ImageDecodeLimits limits = {});

    void Clear();

    [[nodiscard]] TextureDecodeCacheStats Stats() const;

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
        ImagePtr image;
        std::size_t bytes = 0U;
    };

    using LruList = std::list<Entry>;
    using IndexMap =
        std::unordered_map<std::string, LruList::iterator, TransparentStringHash, std::equal_to<>>;

    void EvictToBudgetLocked();
    void CompleteAsyncDecode(const std::string& key, std::optional<DecodedImage> decoded);

    TextureDecodeCacheConfig m_config{};
    mutable std::mutex m_mutex;
    bool m_enabled = true;
    LruList m_lru;
    IndexMap m_index;
    std::unordered_set<std::string> m_in_flight;
    std::size_t m_bytes_used = 0U;
    std::uint64_t m_hits = 0U;
    std::uint64_t m_misses = 0U;
    std::uint64_t m_evictions = 0U;
    std::uint64_t m_async_enqueued = 0U;
    std::uint64_t m_async_completed = 0U;
};

} // namespace engine::media
