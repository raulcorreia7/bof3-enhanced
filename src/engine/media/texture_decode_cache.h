#pragma once

#include "engine/core/jobs/task_pool.h"
#include "engine/core/math/math.h"
#include "engine/media/image_decode.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class DiskWorker;
}

namespace platform::media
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
        constexpr std::size_t kBaseBytes = 8UZ * 1024UZ * 1024UZ;
        constexpr std::size_t kBaseEntries = 64UZ;
        const std::size_t scale = core::math::SystemRamCacheTierScale(system_ram_mib);
        return scale == 0UZ ? TextureDecodeCacheConfig{}
                            : TextureDecodeCacheConfig{.max_bytes = kBaseBytes * scale,
                                                       .max_entries = kBaseEntries * scale};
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
// decode on DiskWorker via media::DecodeRgba (Wuffs).
class TextureDecodeCache final : public std::enable_shared_from_this<TextureDecodeCache>
{
public:
    using ImagePtr = std::shared_ptr<const DecodedImage>;
    using EncodedLoaderFn = std::function<std::optional<std::vector<std::uint8_t>>()>;
    using CompletionFn = std::function<void(bool published)>;

    explicit TextureDecodeCache(TextureDecodeCacheConfig config = {});
    ~TextureDecodeCache();

    TextureDecodeCache(const TextureDecodeCache&) = delete;
    TextureDecodeCache& operator=(const TextureDecodeCache&) = delete;
    TextureDecodeCache(TextureDecodeCache&&) = delete;
    TextureDecodeCache& operator=(TextureDecodeCache&&) = delete;

    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool IsEnabled() const noexcept;

    [[nodiscard]] ImagePtr TryGet(std::string_view key);
    ImagePtr Insert(std::string key, DecodedImage image);

    [[nodiscard]] ImagePtr DecodeOrGet(std::string_view key, std::span<const std::uint8_t> encoded,
                                       const ImageDecodeLimits& limits = {});

    bool RequestAsyncDecode(std::string key, EncodedLoaderFn loader, runtime::DiskWorker& worker,
                            ImageDecodeLimits limits = {});

    bool RequestAsyncDecode(std::string key, EncodedLoaderFn loader, core::jobs::TaskPool& pool,
                            ImageDecodeLimits limits = {},
                            core::jobs::TaskPriority priority = core::jobs::TaskPriority::Normal,
                            CompletionFn complete = {});

    bool DecodeTextureAsync(std::string key, EncodedLoaderFn loader, ImageDecodeLimits limits = {},
                            core::jobs::TaskPriority priority = core::jobs::TaskPriority::Normal,
                            CompletionFn complete = {});

    void Clear();

    [[nodiscard]] TextureDecodeCacheStats Stats() const;

private:
    struct Impl;

    [[nodiscard]] std::function<void()> PrepareAsyncDecode(std::string key, EncodedLoaderFn loader,
                                                           ImageDecodeLimits limits,
                                                           std::uint64_t& generation_out);
    void CompleteAsyncDecode(const std::string& key, std::uint64_t expected_generation,
                             std::optional<DecodedImage> decoded);

    std::unique_ptr<Impl> m_impl;
};

} // namespace platform::media
