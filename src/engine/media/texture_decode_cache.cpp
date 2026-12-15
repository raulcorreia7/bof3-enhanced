#include "engine/media/texture_decode_cache.h"

#include "engine/media/image_decode.h"
#include "engine/worker.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::media
{

TextureDecodeCache::TextureDecodeCache(TextureDecodeCacheConfig config) : m_config(config) {}

void TextureDecodeCache::SetEnabled(bool enabled) noexcept
{
    const std::scoped_lock lock(m_mutex);
    m_enabled = enabled;
    if (!m_enabled)
    {
        m_lru.clear();
        m_index.clear();
        m_bytes_used = 0U;
    }
}

bool TextureDecodeCache::IsEnabled() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_enabled;
}

TextureDecodeCache::ImagePtr TextureDecodeCache::TryGet(std::string_view key)
{
    const std::scoped_lock lock(m_mutex);
    if (!m_enabled)
    {
        ++m_misses;
        return nullptr;
    }
    const auto it = m_index.find(key);
    if (it == m_index.end())
    {
        ++m_misses;
        return nullptr;
    }
    m_lru.splice(m_lru.begin(), m_lru, it->second);
    ++m_hits;
    return it->second->image;
}

TextureDecodeCache::ImagePtr TextureDecodeCache::Insert(std::string key, DecodedImage image)
{
    const std::size_t bytes = image.rgba.size();
    auto img_ptr = std::make_shared<const DecodedImage>(std::move(image));
    const std::scoped_lock lock(m_mutex);
    if (!m_enabled || m_config.max_bytes == 0U || m_config.max_entries == 0U ||
        bytes > m_config.max_bytes)
    {
        return img_ptr;
    }
    if (const auto existing = m_index.find(key); existing != m_index.end())
    {
        m_bytes_used -= existing->second->bytes;
        existing->second->image = img_ptr;
        existing->second->bytes = bytes;
        m_bytes_used += bytes;
        m_lru.splice(m_lru.begin(), m_lru, existing->second);
        EvictToBudgetLocked();
        return img_ptr;
    }
    m_lru.push_front(Entry{.key = key, .image = img_ptr, .bytes = bytes});
    m_index.emplace(std::move(key), m_lru.begin());
    m_bytes_used += bytes;
    EvictToBudgetLocked();
    return img_ptr;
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

bool TextureDecodeCache::RequestAsyncDecode(std::string key, EncodedLoaderFn loader,
                                            DiskWorker& worker, ImageDecodeLimits limits)
{
    if (key.empty() || !loader)
    {
        return false;
    }
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_enabled || m_index.contains(key) || !m_in_flight.insert(key).second)
        {
            return false;
        }
        ++m_async_enqueued;
    }
    std::weak_ptr<TextureDecodeCache> weak_self = weak_from_this();
    if (weak_self.expired())
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(key);
        return false;
    }
    const std::string in_flight_key = key;
    const bool queued = worker.EnqueueTask(
        [weak_self = std::move(weak_self), key = std::move(key), loader = std::move(loader),
         limits]()
        {
            std::optional<DecodedImage> decoded;
            if (const auto encoded = loader(); encoded && !encoded->empty())
            {
                decoded = DecodeRgba(*encoded, limits);
            }
            if (auto self = weak_self.lock())
            {
                self->CompleteAsyncDecode(key, std::move(decoded));
            }
        });
    if (!queued)
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(in_flight_key);
    }
    return queued;
}

void TextureDecodeCache::Clear()
{
    const std::scoped_lock lock(m_mutex);
    m_lru.clear();
    m_index.clear();
    m_bytes_used = 0U;
}

TextureDecodeCacheStats TextureDecodeCache::Stats() const
{
    const std::scoped_lock lock(m_mutex);
    return TextureDecodeCacheStats{
        .hits = m_hits,
        .misses = m_misses,
        .evictions = m_evictions,
        .async_enqueued = m_async_enqueued,
        .async_completed = m_async_completed,
        .bytes_used = m_bytes_used,
        .entry_count = m_lru.size(),
        .in_flight_count = m_in_flight.size(),
    };
}

void TextureDecodeCache::EvictToBudgetLocked()
{
    while (!m_lru.empty() &&
           (m_bytes_used > m_config.max_bytes || m_lru.size() > m_config.max_entries))
    {
        const Entry& victim = m_lru.back();
        m_bytes_used -= victim.bytes;
        m_index.erase(victim.key);
        m_lru.pop_back();
        ++m_evictions;
    }
}

void TextureDecodeCache::CompleteAsyncDecode(const std::string& key,
                                             std::optional<DecodedImage> decoded)
{
    if (decoded)
    {
        (void)Insert(key, std::move(*decoded));
    }
    const std::scoped_lock lock(m_mutex);
    m_in_flight.erase(key);
    ++m_async_completed;
}

} // namespace engine::media
