#include "engine/assets/asset_cache.h"

#include "base/jobs/task_pool.h"
#include "engine/assets/asset_source.h"
#include "engine/assets/lru_cache.h"
#include "engine/worker.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{

BoundedByteLruCache::BoundedByteLruCache(AssetCacheConfig config)
    : m_cache(config.max_bytes, config.max_entries)
{
}

void BoundedByteLruCache::SetEnabled(bool enabled) noexcept
{
    m_cache.SetEnabled(enabled);
}

bool BoundedByteLruCache::IsEnabled() const noexcept
{
    return m_cache.IsEnabled();
}

BoundedByteLruCache::BytesPtr BoundedByteLruCache::Get(std::string_view key)
{
    return m_cache.Get(key);
}

BoundedByteLruCache::BytesPtr BoundedByteLruCache::Put(std::string key,
                                                       std::vector<std::uint8_t> bytes)
{
    return m_cache.Put(std::move(key), std::move(bytes));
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

bool BoundedByteLruCache::PrefetchWith(std::string key, LoaderFn loader,
                                       const std::function<bool(std::function<void()>)>& enqueue)
{
    if (key.empty() || !loader || !m_cache.BeginAsync(key))
    {
        return false;
    }
    std::weak_ptr<BoundedByteLruCache> weak_self = weak_from_this();
    if (weak_self.expired())
    {
        m_cache.CancelAsync(key);
        return false;
    }
    const std::string in_flight_key = key;
    const bool queued = enqueue(
        [weak_self = std::move(weak_self), key = std::move(key), loader = std::move(loader)]
        {
            auto loaded = loader();
            if (auto self = weak_self.lock())
            {
                self->CompletePrefetch(key, std::move(loaded));
            }
        });
    if (!queued)
    {
        m_cache.CancelAsync(in_flight_key);
    }
    return queued;
}

bool BoundedByteLruCache::Prefetch(std::string key, LoaderFn loader, DiskWorker& worker)
{
    return PrefetchWith(std::move(key), std::move(loader), [&worker](std::function<void()> fn)
                        { return worker.EnqueueTask(std::move(fn)); });
}

bool BoundedByteLruCache::Prefetch(std::string key, LoaderFn loader, core::jobs::TaskPool& pool)
{
    return PrefetchWith(std::move(key), std::move(loader),
                        [&pool](std::function<void()> fn) { return pool.Submit(std::move(fn)); });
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
        *normalized, [vfs = std::move(vfs), path = *normalized, max_bytes]
        { return vfs->ReadAll(path, max_bytes); }, worker);
}

bool BoundedByteLruCache::PrefetchAsset(std::string_view vfs_path,
                                        std::shared_ptr<const AssetSource> vfs,
                                        core::jobs::TaskPool& pool, std::size_t max_bytes)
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
        *normalized, [vfs = std::move(vfs), path = *normalized, max_bytes]
        { return vfs->ReadAll(path, max_bytes); }, pool);
}

void BoundedByteLruCache::Clear()
{
    m_cache.Clear();
}

AssetCacheStats BoundedByteLruCache::Stats() const
{
    const BoundedLruStats stats = m_cache.Stats();
    return AssetCacheStats{
        .hits = stats.hits,
        .misses = stats.misses,
        .evictions = stats.evictions,
        .prefetch_enqueued = stats.async_enqueued,
        .prefetch_completed = stats.async_completed,
        .bytes_used = stats.bytes_used,
        .entry_count = stats.entry_count,
        .in_flight_count = stats.in_flight_count,
    };
}

void BoundedByteLruCache::CompletePrefetch(const std::string& key,
                                           std::optional<std::vector<std::uint8_t>> loaded)
{
    if (loaded)
    {
        (void)Put(key, std::move(*loaded));
    }
    m_cache.FinishAsync(key);
}

} // namespace runtime
