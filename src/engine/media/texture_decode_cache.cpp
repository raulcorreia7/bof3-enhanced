#include "engine/media/texture_decode_cache.h"

#include "base/task_pool.h"
#include "engine/assets/lru_cache.h"
#include "engine/media/image_decode.h"
#include "engine/worker.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace platform::media
{

TextureDecodeCache::TextureDecodeCache(TextureDecodeCacheConfig config)
    : m_cache(config.max_bytes, config.max_entries)
{
}

void TextureDecodeCache::SetEnabled(bool enabled) noexcept
{
    m_cache.SetEnabled(enabled);
}

bool TextureDecodeCache::IsEnabled() const noexcept
{
    return m_cache.IsEnabled();
}

TextureDecodeCache::ImagePtr TextureDecodeCache::TryGet(std::string_view key)
{
    return m_cache.Get(key);
}

TextureDecodeCache::ImagePtr TextureDecodeCache::Insert(std::string key, DecodedImage image)
{
    return m_cache.Put(std::move(key), std::move(image));
}

TextureDecodeCache::ImagePtr TextureDecodeCache::DecodeOrGet(std::string_view key,
                                                             std::span<const std::uint8_t> encoded,
                                                             const ImageDecodeLimits& limits)
{
    if (auto cached = TryGet(key))
    {
        return cached;
    }
    auto decoded = DecodeRgba(encoded, limits);
    if (!decoded)
    {
        return nullptr;
    }
    return Insert(std::string(key), std::move(*decoded));
}

std::function<void()> TextureDecodeCache::PrepareAsyncDecode(std::string key,
                                                             EncodedLoaderFn loader,
                                                             ImageDecodeLimits limits,
                                                             std::uint64_t& generation_out)
{
    if (key.empty() || !loader || !m_cache.BeginAsync(key, &generation_out))
    {
        return {};
    }
    std::weak_ptr<TextureDecodeCache> weak_self = weak_from_this();
    if (weak_self.expired())
    {
        m_cache.CancelAsync(key, generation_out);
        return {};
    }
    const std::uint64_t generation = generation_out;
    return [weak_self = std::move(weak_self), key = std::move(key), loader = std::move(loader),
            limits, generation]
    {
        std::optional<DecodedImage> decoded;
        if (const auto encoded = loader(); encoded && !encoded->empty())
        {
            decoded = DecodeRgba(*encoded, limits);
        }
        if (auto self = weak_self.lock())
        {
            self->CompleteAsyncDecode(key, generation, std::move(decoded));
        }
    };
}

bool TextureDecodeCache::RequestAsyncDecode(std::string key, EncodedLoaderFn loader,
                                            runtime::DiskWorker& worker, ImageDecodeLimits limits)
{
    const std::string in_flight_key = key;
    std::uint64_t generation = 0U;
    auto task = PrepareAsyncDecode(std::move(key), std::move(loader), limits, generation);
    if (!task)
    {
        return false;
    }
    const bool queued = worker.EnqueueTask(std::move(task));
    if (!queued)
    {
        m_cache.CancelAsync(in_flight_key, generation);
    }
    return queued;
}

bool TextureDecodeCache::RequestAsyncDecode(std::string key, EncodedLoaderFn loader,
                                            core::jobs::TaskPool& pool, ImageDecodeLimits limits,
                                            core::jobs::TaskPriority priority)
{
    const std::string in_flight_key = key;
    std::uint64_t generation = 0U;
    auto task = PrepareAsyncDecode(std::move(key), std::move(loader), limits, generation);
    if (!task)
    {
        return false;
    }
    const bool queued = pool.Submit(std::move(task), priority);
    if (!queued)
    {
        m_cache.CancelAsync(in_flight_key, generation);
    }
    return queued;
}

bool TextureDecodeCache::DecodeTextureAsync(std::string key, EncodedLoaderFn loader,
                                            ImageDecodeLimits limits,
                                            core::jobs::TaskPriority priority)
{
    return RequestAsyncDecode(std::move(key), std::move(loader), core::jobs::SharedTaskPool(),
                              limits, priority);
}

void TextureDecodeCache::Clear()
{
    m_cache.Clear();
}

TextureDecodeCacheStats TextureDecodeCache::Stats() const
{
    const runtime::BoundedLruStats stats = m_cache.Stats();
    return TextureDecodeCacheStats{
        .hits = stats.hits,
        .misses = stats.misses,
        .evictions = stats.evictions,
        .async_enqueued = stats.async_enqueued,
        .async_completed = stats.async_completed,
        .bytes_used = stats.bytes_used,
        .entry_count = stats.entry_count,
        .in_flight_count = stats.in_flight_count,
    };
}

void TextureDecodeCache::CompleteAsyncDecode(const std::string& key,
                                             std::uint64_t expected_generation,
                                             std::optional<DecodedImage> decoded)
{
    m_cache.CompleteAsync(key, expected_generation, std::move(decoded));
}

} // namespace platform::media
