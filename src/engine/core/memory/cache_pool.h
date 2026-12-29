#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace core::cache
{

// Flat intrusive index-based SIEVE (NSDI '24) cache pool with O(1) insert/touch/erase and zero
// per-node heap churn. Hits only flip a relaxed atomic visited byte (no pointer relinking), so
// concurrent readers under a shared_lock can call Touch() safely without an exclusive lock.
template <typename T> class CachePool
{
public:
    static constexpr std::uint32_t kInvalid = std::numeric_limits<std::uint32_t>::max();

    template <typename... Args> [[nodiscard]] std::uint32_t EmplaceFront(Args&&... args)
    {
        std::uint32_t slot = kInvalid;
        if (!m_free.empty())
        {
            slot = m_free.back();
            m_free.pop_back();
            m_slots[slot] =
                Slot{T(std::forward<Args>(args)...), kInvalid, kInvalid, AtomicByte{0U}};
        }
        else
        {
            slot = static_cast<std::uint32_t>(m_slots.size());
            m_slots.push_back(
                Slot{T(std::forward<Args>(args)...), kInvalid, kInvalid, AtomicByte{0U}});
        }
        LinkFront(slot);
        ++m_size;
        return slot;
    }

    // Thread-safe under a reader (shared) lock: only sets the slot's visited byte.
    void Touch(std::uint32_t slot) const noexcept
    {
        if (slot >= m_slots.size())
        {
            return;
        }
        m_slots[slot].visited.raw.store(1U, std::memory_order_relaxed);
    }

    // SIEVE hand scan: advances from m_hand (wrapping to m_tail), clearing visited bits until an
    // unvisited victim slot is found, then parks m_hand at the victim's predecessor.
    [[nodiscard]] std::uint32_t SelectVictim() noexcept
    {
        if (m_size == 0U)
        {
            return kInvalid;
        }
        std::uint32_t cursor = (m_hand != kInvalid) ? m_hand : m_tail;
        while (cursor != kInvalid)
        {
            auto& visited = m_slots[cursor].visited.raw;
            if (visited.load(std::memory_order_relaxed) == 0U)
            {
                m_hand = m_slots[cursor].prev;
                return cursor;
            }
            visited.store(0U, std::memory_order_relaxed);
            cursor = (m_slots[cursor].prev != kInvalid) ? m_slots[cursor].prev : m_tail;
        }
        return kInvalid;
    }

    void Erase(std::uint32_t slot)
    {
        if (slot >= m_slots.size())
        {
            return;
        }
        if (m_hand == slot)
        {
            m_hand = m_slots[slot].prev;
        }
        Unlink(slot);
        m_slots[slot].visited.raw.store(0U, std::memory_order_relaxed);
        m_slots[slot].value = T{};
        m_free.push_back(slot);
        --m_size;
    }

    [[nodiscard]] bool IsVisited(std::uint32_t slot) const noexcept
    {
        if (slot >= m_slots.size())
        {
            return false;
        }
        return m_slots[slot].visited.raw.load(std::memory_order_relaxed) != 0U;
    }

    [[nodiscard]] std::uint32_t FrontIndex() const noexcept { return m_head; }

    [[nodiscard]] std::uint32_t BackIndex() const noexcept { return m_tail; }

    [[nodiscard]] T& At(std::uint32_t slot) noexcept { return m_slots[slot].value; }

    [[nodiscard]] const T& At(std::uint32_t slot) const noexcept { return m_slots[slot].value; }

    [[nodiscard]] std::size_t Size() const noexcept { return m_size; }

    [[nodiscard]] bool Empty() const noexcept { return m_size == 0U; }

    void Clear() noexcept
    {
        m_slots.clear();
        m_free.clear();
        m_head = kInvalid;
        m_tail = kInvalid;
        m_hand = kInvalid;
        m_size = 0U;
    }

private:
    struct AtomicByte
    {
        std::atomic<std::uint8_t> raw{0U};

        constexpr AtomicByte() noexcept = default;

        explicit constexpr AtomicByte(std::uint8_t value) noexcept : raw(value) {}

        AtomicByte(const AtomicByte& other) noexcept
            : raw(other.raw.load(std::memory_order_relaxed))
        {
        }

        AtomicByte(AtomicByte&& other) noexcept : raw(other.raw.load(std::memory_order_relaxed)) {}

        AtomicByte& operator=(const AtomicByte& other) noexcept
        {
            raw.store(other.raw.load(std::memory_order_relaxed), std::memory_order_relaxed);
            return *this;
        }

        AtomicByte& operator=(AtomicByte&& other) noexcept
        {
            raw.store(other.raw.load(std::memory_order_relaxed), std::memory_order_relaxed);
            return *this;
        }
    };

    struct Slot
    {
        T value{};
        std::uint32_t prev = kInvalid;
        std::uint32_t next = kInvalid;
        mutable AtomicByte visited{};
    };

    void LinkFront(std::uint32_t slot) noexcept
    {
        Slot& node = m_slots[slot];
        node.prev = kInvalid;
        node.next = m_head;
        if (m_head != kInvalid)
        {
            m_slots[m_head].prev = slot;
        }
        else
        {
            m_tail = slot;
        }
        m_head = slot;
    }

    void Unlink(std::uint32_t slot) noexcept
    {
        Slot& node = m_slots[slot];
        if (node.prev != kInvalid)
        {
            m_slots[node.prev].next = node.next;
        }
        else
        {
            m_head = node.next;
        }
        if (node.next != kInvalid)
        {
            m_slots[node.next].prev = node.prev;
        }
        else
        {
            m_tail = node.prev;
        }
        node.prev = kInvalid;
        node.next = kInvalid;
    }

    std::vector<Slot> m_slots;
    std::vector<std::uint32_t> m_free;
    std::uint32_t m_head = kInvalid;
    std::uint32_t m_tail = kInvalid;
    std::uint32_t m_hand = kInvalid;
    std::size_t m_size = 0U;
};

} // namespace core::cache
