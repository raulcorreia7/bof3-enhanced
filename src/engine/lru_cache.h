#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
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

// Thread-safe byte- and entry-bounded O(1) LRU cache with in-flight async deduplication.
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

    void SetEnabled(bool enabled) noexcept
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

    [[nodiscard]] bool IsEnabled() const noexcept
    {
        const std::scoped_lock lock(m_mutex);
        return m_enabled;
    }

    [[nodiscard]] ValuePtr Get(std::string_view key)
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

    ValuePtr Put(std::string key, Payload value)
    {
        const std::size_t size = m_size_fn(value);
        auto payload = std::make_shared<const Payload>(std::move(value));
        const std::scoped_lock lock(m_mutex);
        if (!m_enabled || m_max_bytes == 0U || m_max_entries == 0U || size > m_max_bytes)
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

    [[nodiscard]] bool BeginAsync(const std::string& key)
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_enabled || m_index.contains(key) || !m_in_flight.insert(key).second)
        {
            return false;
        }
        ++m_async_enqueued;
        return true;
    }

    void CancelAsync(const std::string& key)
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(key);
    }

    void FinishAsync(const std::string& key)
    {
        const std::scoped_lock lock(m_mutex);
        m_in_flight.erase(key);
        ++m_async_completed;
    }

    void Clear()
    {
        const std::scoped_lock lock(m_mutex);
        m_lru.clear();
        m_index.clear();
        m_bytes_used = 0U;
    }

    [[nodiscard]] BoundedLruStats Stats() const
    {
        const std::scoped_lock lock(m_mutex);
        return BoundedLruStats{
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

    using LruList = std::list<Entry>;
    using IndexMap = std::unordered_map<std::string, typename LruList::iterator,
                                        TransparentStringHash, std::equal_to<>>;

    void EvictToBudgetLocked()
    {
        while (!m_lru.empty() && (m_bytes_used > m_max_bytes || m_lru.size() > m_max_entries))
        {
            const Entry& victim = m_lru.back();
            m_bytes_used -= victim.bytes;
            m_index.erase(victim.key);
            m_lru.pop_back();
            ++m_evictions;
        }
    }

    std::size_t m_max_bytes = 0U;
    std::size_t m_max_entries = 0U;
    SizeFn m_size_fn{};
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

} // namespace runtime
