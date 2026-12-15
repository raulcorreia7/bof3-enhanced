#include "engine/asset_cache.h"

#include "engine/asset_source.h"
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

namespace engine
{

BoundedByteLruCache::BoundedByteLruCache(AssetCacheConfig config) : m_config(config) {}

void BoundedByteLruCache::SetEnabled(bool enabled) noexcept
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

bool BoundedByteLruCache::IsEnabled() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_enabled;
}

BoundedByteLruCache::BytesPtr BoundedByteLruCache::Get(std::string_view key)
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
    return it->second->payload;
}

BoundedByteLruCache::BytesPtr BoundedByteLruCache::Put(std::string key,
                                                       std::vector<std::uint8_t> bytes)
{
    const std::size_t size = bytes.size();
    auto payload = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    const std::scoped_lock lock(m_mutex);
    if (!m_enabled || m_config.max_bytes == 0U || m_config.max_entries == 0U ||
        size > m_config.max_bytes)
    {
        return payload;
    }
    if (const auto existing = m_index.find(key); existing != m_index.end())
    {
        m_bytes_used -= existing->second->bytes;
        existing->second->payload = payload;
        existing->second->bytes = size;
        m_bytes_used += size;
        m_lru.splice(m_lru.begin(), m_lru, existing->second);
        EvictToBudgetLocked();
        return payload;
    }
    m_lru.push_front(Entry{.key = key, .payload = payload, .bytes = size});
    m_index.emplace(std::move(key), m_lru.begin());
    m_bytes_used += size;
    EvictToBudgetLocked();
    return payload;
}

BoundedByteLruCache::BytesPtr BoundedByteLruCache::GetOrLoad(std::string_view key,
                                                             const LoaderFn& loader)
{
    if (auto cached = Get(key))
    {
        return cached;
    }
    if (!loader)
    {
        return nullptr;
    }
    auto loaded = loader();
    if (!loaded)
    {
        return nullptr;
    }
    return Put(std::string(key), std::move(*loaded));
}

BoundedByteLruCache::BytesPtr
BoundedByteLruCache::DecompressLz77Cached(std::string_view key,
                                          std::span<const std::uint8_t> compressed,
                                          const Lz77DecompressFn& decompressor)
{
    if (auto cached = Get(key))
    {
        return cached;
    }
    if (!decompressor)
    {
        return nullptr;
    }
    auto decoded = decompressor(compressed);
    if (!decoded)
    {
        return nullptr;
    }
    return Put(std::string(key), std::move(*decoded));
}

bool BoundedByteLruCache::Prefetch(std::string key, LoaderFn loader, DiskWorker& worker)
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
        ++m_prefetch_enqueued;
    }
    std::weak_ptr<BoundedByteLruCache> weak_self = weak_from_this();
    if (weak_self.expired())
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(key);
        return false;
    }
    const std::string in_flight_key = key;
    const bool queued = worker.EnqueueTask(
        [weak_self = std::move(weak_self), key = std::move(key), loader = std::move(loader)]()
        {
            auto loaded = loader();
            if (auto self = weak_self.lock())
            {
                self->CompletePrefetch(key, std::move(loaded));
            }
        });
    if (!queued)
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(in_flight_key);
    }
    return queued;
}

bool BoundedByteLruCache::PrefetchAsset(std::string_view vfs_path,
                                        std::shared_ptr<const AssetSource> vfs, DiskWorker& worker,
                                        std::size_t max_bytes)
{
    if (!vfs || vfs_path.empty())
    {
        return false;
    }
    const auto normalized = AssetSource::NormalizePath(vfs_path);
    if (!normalized)
    {
        return false;
    }
    return Prefetch(
        *normalized, [vfs = std::move(vfs), path = *normalized, max_bytes]()
        { return vfs->ReadAll(path, max_bytes); }, worker);
}

void BoundedByteLruCache::Clear()
{
    const std::scoped_lock lock(m_mutex);
    m_lru.clear();
    m_index.clear();
    m_bytes_used = 0U;
}

AssetCacheStats BoundedByteLruCache::Stats() const
{
    const std::scoped_lock lock(m_mutex);
    return AssetCacheStats{
        .hits = m_hits,
        .misses = m_misses,
        .evictions = m_evictions,
        .prefetch_enqueued = m_prefetch_enqueued,
        .prefetch_completed = m_prefetch_completed,
        .bytes_used = m_bytes_used,
        .entry_count = m_lru.size(),
        .in_flight_count = m_in_flight.size(),
    };
}

void BoundedByteLruCache::EvictToBudgetLocked()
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

void BoundedByteLruCache::CompletePrefetch(const std::string& key,
                                           std::optional<std::vector<std::uint8_t>> loaded)
{
    if (loaded)
    {
        (void)Put(key, std::move(*loaded));
    }
    const std::scoped_lock lock(m_mutex);
    m_in_flight.erase(key);
    ++m_prefetch_completed;
}

} // namespace engine
