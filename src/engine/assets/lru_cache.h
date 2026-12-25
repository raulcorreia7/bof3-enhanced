#pragma once

#include "base/cache_pool.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace runtime
{

struct BoundedLruStats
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

// Thread-safe byte- and entry-bounded SIEVE cache with shared_mutex lock-free read hits and
// in-flight async deduplication.
template <typename Payload, typename SizeFn> class BoundedLruCache
{
public:
    using ValuePtr = std::shared_ptr<const Payload>;

    BoundedLruCache(std::size_t max_bytes, std::size_t max_entries, SizeFn size_fn = {})
        : m_max_bytes(max_bytes), m_max_entries(max_entries), m_size_fn(std::move(size_fn))
    {
    }

    BoundedLruCache(const BoundedLruCache&) = delete;
    BoundedLruCache& operator=(const BoundedLruCache&) = delete;
    BoundedLruCache(BoundedLruCache&&) = delete;
    BoundedLruCache& operator=(BoundedLruCache&&) = delete;

    void SetEnabled(bool enabled) noexcept
    {
        const std::unique_lock lock(m_mutex);
        m_enabled = enabled;
        if (!m_enabled)
        {
            m_lru.Clear();
            m_index.clear();
            m_bytes_used = 0U;
        }
    }

    [[nodiscard]] bool IsEnabled() const noexcept
    {
        const std::shared_lock lock(m_mutex);
        return m_enabled;
    }

    [[nodiscard]] bool Contains(std::string_view key) const noexcept
    {
        const std::shared_lock lock(m_mutex);
        return m_enabled && m_index.contains(key);
    }

    [[nodiscard]] ValuePtr Get(std::string_view key)
    {
        const std::shared_lock lock(m_mutex);
        if (!m_enabled)
        {
            m_misses.fetch_add(1U, std::memory_order_relaxed);
            return nullptr;
        }
        const auto it = m_index.find(key);
        if (it == m_index.end())
        {
            m_misses.fetch_add(1U, std::memory_order_relaxed);
            return nullptr;
        }
        m_lru.Touch(it->second);
        m_hits.fetch_add(1U, std::memory_order_relaxed);
        return m_lru.At(it->second).payload;
    }

    ValuePtr Put(std::string key, Payload value)
    {
        const std::size_t size = m_size_fn(value);
        auto payload = std::make_shared<const Payload>(std::move(value));
        const std::unique_lock lock(m_mutex);
        if (!m_enabled || m_max_bytes == 0U || m_max_entries == 0U || size > m_max_bytes)
        {
            return payload;
        }
        PutLocked(std::move(key), payload, size);
        return payload;
    }

    [[nodiscard]] bool BeginAsync(const std::string& key, std::uint64_t* generation_out = nullptr)
    {
        const std::unique_lock lock(m_mutex);
        if (!m_enabled || m_index.contains(key) || !m_in_flight.insert(key).second)
        {
            return false;
        }
        ++m_async_enqueued;
        if (generation_out != nullptr)
        {
            *generation_out = m_generation;
        }
        return true;
    }

    void CancelAsync(const std::string& key)
    {
        const std::unique_lock lock(m_mutex);
        m_in_flight.erase(key);
    }

    void CancelAsync(const std::string& key, std::uint64_t expected_generation)
    {
        const std::unique_lock lock(m_mutex);
        if (m_generation == expected_generation)
        {
            m_in_flight.erase(key);
        }
    }

    void CompleteAsync(const std::string& key, std::uint64_t expected_generation,
                       std::optional<Payload> value)
    {
        std::size_t size = 0U;
        ValuePtr payload;
        if (value.has_value())
        {
            size = m_size_fn(*value);
            payload = std::make_shared<const Payload>(std::move(*value));
        }
        const std::unique_lock lock(m_mutex);
        if (m_generation == expected_generation)
        {
            m_in_flight.erase(key);
            if (payload && m_enabled && m_max_bytes > 0U && m_max_entries > 0U &&
                size <= m_max_bytes)
            {
                PutLocked(key, std::move(payload), size);
            }
        }
        ++m_async_completed;
    }

    void FinishAsync(const std::string& key)
    {
        const std::unique_lock lock(m_mutex);
        m_in_flight.erase(key);
        ++m_async_completed;
    }

    void Clear()
    {
        const std::unique_lock lock(m_mutex);
        ++m_generation;
        m_lru.Clear();
        m_index.clear();
        m_in_flight.clear();
        m_bytes_used = 0U;
    }

    [[nodiscard]] BoundedLruStats Stats() const
    {
        const std::shared_lock lock(m_mutex);
        return BoundedLruStats{
            .hits = m_hits.load(std::memory_order_relaxed),
            .misses = m_misses.load(std::memory_order_relaxed),
            .evictions = m_evictions,
            .async_enqueued = m_async_enqueued,
            .async_completed = m_async_completed,
            .bytes_used = m_bytes_used,
            .entry_count = m_lru.Size(),
            .in_flight_count = m_in_flight.size(),
        };
    }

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
        ValuePtr payload;
        std::size_t bytes = 0U;
    };

    using LruPool = core::cache::CachePool<Entry>;
    using IndexMap =
        std::unordered_map<std::string, std::uint32_t, TransparentStringHash, std::equal_to<>>;

    void PutLocked(std::string key, ValuePtr payload, std::size_t size)
    {
        if (const auto existing = m_index.find(key); existing != m_index.end())
        {
            m_bytes_used -= m_lru.At(existing->second).bytes;
            m_lru.Erase(existing->second);
            EvictForLocked(size, 1U);
            const std::uint32_t slot = m_lru.EmplaceFront(
                Entry{.key = existing->first, .payload = std::move(payload), .bytes = size});
            m_lru.Touch(slot);
            existing->second = slot;
            m_bytes_used += size;
            return;
        }
        EvictForLocked(size, 1U);
        const std::uint32_t slot =
            m_lru.EmplaceFront(Entry{.key = key, .payload = std::move(payload), .bytes = size});
        m_index.emplace(std::move(key), slot);
        m_bytes_used += size;
    }

    void EvictForLocked(std::size_t incoming_bytes, std::size_t incoming_entries)
    {
        while (!m_lru.Empty() && (m_bytes_used + incoming_bytes > m_max_bytes ||
                                  m_lru.Size() + incoming_entries > m_max_entries))
        {
            const std::uint32_t victim_slot = m_lru.SelectVictim();
            if (victim_slot == LruPool::kInvalid)
            {
                break;
            }
            const Entry& victim = m_lru.At(victim_slot);
            m_bytes_used -= victim.bytes;
            m_index.erase(victim.key);
            m_lru.Erase(victim_slot);
            ++m_evictions;
        }
    }

    std::size_t m_max_bytes = 0U;
    std::size_t m_max_entries = 0U;
    SizeFn m_size_fn{};
    mutable std::shared_mutex m_mutex;
    bool m_enabled = true;
    LruPool m_lru;
    IndexMap m_index;
    std::unordered_set<std::string> m_in_flight;
    std::size_t m_bytes_used = 0U;
    mutable std::atomic<std::uint64_t> m_hits{0U};
    mutable std::atomic<std::uint64_t> m_misses{0U};
    std::uint64_t m_evictions = 0U;
    std::uint64_t m_async_enqueued = 0U;
    std::uint64_t m_async_completed = 0U;
    std::uint64_t m_generation = 0U;
};

} // namespace runtime
