#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace core
{

namespace detail
{

inline std::size_t NextEventTypeId() noexcept
{
    static std::atomic<std::size_t> s_next_id{1U};
    return s_next_id.fetch_add(1U, std::memory_order_relaxed);
}

template <typename EventT> [[nodiscard]] std::size_t EventTypeId() noexcept
{
    static const std::size_t kTypeId = NextEventTypeId();
    return kTypeId;
}

} // namespace detail

class EventBus;

class EventSubscription
{
public:
    EventSubscription() = default;

    EventSubscription(EventBus* bus, std::size_t type_id, std::uint64_t id) noexcept
        : m_bus(bus), m_type_id(type_id), m_id(id)
    {
    }

    ~EventSubscription() { Reset(); }

    EventSubscription(const EventSubscription&) = delete;
    EventSubscription& operator=(const EventSubscription&) = delete;

    EventSubscription(EventSubscription&& other) noexcept
        : m_bus(std::exchange(other.m_bus, nullptr)), m_type_id(std::exchange(other.m_type_id, 0U)),
          m_id(std::exchange(other.m_id, 0U))
    {
    }

    EventSubscription& operator=(EventSubscription&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_bus = std::exchange(other.m_bus, nullptr);
            m_type_id = std::exchange(other.m_type_id, 0U);
            m_id = std::exchange(other.m_id, 0U);
        }
        return *this;
    }

    [[nodiscard]] bool Active() const noexcept { return m_bus != nullptr && m_id != 0U; }

    void Reset() noexcept;

private:
    EventBus* m_bus = nullptr;
    std::size_t m_type_id = 0U;
    std::uint64_t m_id = 0U;
};

class EventBus
{
public:
    EventBus() = default;
    ~EventBus() = default;

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;
    EventBus(EventBus&&) = delete;
    EventBus& operator=(EventBus&&) = delete;

    template <typename EventT, typename HandlerT>
    [[nodiscard]] EventSubscription Subscribe(HandlerT&& handler)
    {
        const std::size_t type_id = detail::EventTypeId<EventT>();
        Channel& channel = EnsureChannel(type_id);
        const std::uint64_t id = m_next_sub_id++;
        channel.slots.push_back(Slot{
            .id = id,
            .active = true,
            .fn = [fn = std::forward<HandlerT>(handler)](const void* raw)
            { fn(*static_cast<const EventT*>(raw)); },
        });
        return EventSubscription(this, type_id, id);
    }

    template <typename EventT> void Publish(const EventT& event) const
    {
        const std::size_t type_id = detail::EventTypeId<EventT>();
        if (type_id >= m_channels.size() || !m_channels[type_id])
        {
            return;
        }
        Channel& channel = *m_channels[type_id];
        ++channel.dispatch_depth;
        const std::size_t count = channel.slots.size();
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (channel.slots[i].active)
            {
                channel.slots[i].fn(&event);
            }
        }
        --channel.dispatch_depth;
        if (channel.dispatch_depth == 0U && channel.dirty)
        {
            CompactChannel(channel);
        }
    }

    template <typename EventT> void Enqueue(EventT event)
    {
        m_queue.push_back([this, payload = std::move(event)]() { Publish(payload); });
    }

    void Flush()
    {
        if (m_queue.empty())
        {
            return;
        }
        std::vector<std::function<void()>> batch;
        batch.swap(m_queue);
        for (auto& dispatch : batch)
        {
            dispatch();
        }
    }

    void Unsubscribe(std::size_t type_id, std::uint64_t id) noexcept
    {
        if (id == 0U || type_id >= m_channels.size() || !m_channels[type_id])
        {
            return;
        }
        Channel& channel = *m_channels[type_id];
        for (Slot& slot : channel.slots)
        {
            if (slot.id == id)
            {
                slot.active = false;
                slot.fn = nullptr;
                channel.dirty = true;
                break;
            }
        }
        if (channel.dispatch_depth == 0U && channel.dirty)
        {
            CompactChannel(channel);
        }
    }

    [[nodiscard]] std::size_t PendingCount() const noexcept { return m_queue.size(); }

    void Clear() noexcept
    {
        m_queue.clear();
        m_channels.clear();
    }

private:
    struct Slot
    {
        std::uint64_t id = 0U;
        bool active = false;
        std::function<void(const void*)> fn;
    };

    struct Channel
    {
        std::vector<Slot> slots;
        mutable std::uint32_t dispatch_depth = 0U;
        mutable bool dirty = false;
    };

    Channel& EnsureChannel(std::size_t type_id)
    {
        if (type_id >= m_channels.size())
        {
            m_channels.resize(type_id + 1U);
        }
        if (!m_channels[type_id])
        {
            m_channels[type_id] = std::make_unique<Channel>();
        }
        return *m_channels[type_id];
    }

    static void CompactChannel(Channel& channel) noexcept
    {
        std::size_t write = 0U;
        for (std::size_t read = 0U; read < channel.slots.size(); ++read)
        {
            if (channel.slots[read].active)
            {
                if (write != read)
                {
                    channel.slots[write] = std::move(channel.slots[read]);
                }
                ++write;
            }
        }
        channel.slots.resize(write);
        channel.dirty = false;
    }

    mutable std::vector<std::unique_ptr<Channel>> m_channels;
    std::vector<std::function<void()>> m_queue;
    std::uint64_t m_next_sub_id = 1U;
};

inline void EventSubscription::Reset() noexcept
{
    if (m_bus != nullptr && m_id != 0U)
    {
        m_bus->Unsubscribe(m_type_id, m_id);
    }
    m_bus = nullptr;
    m_type_id = 0U;
    m_id = 0U;
}

} // namespace core
