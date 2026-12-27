#include "base/event_bus.h"

#include "base/memory/string_map.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace core
{
namespace
{
struct EventTypeRegistry
{
    std::mutex mutex;
    memory::StringMap<std::size_t> ids;
    std::size_t next_id = 1U;
};

EventTypeRegistry& GlobalEventTypeRegistry() noexcept
{
    static EventTypeRegistry s_registry;
    return s_registry;
}
} // namespace

namespace detail
{

std::size_t RegisterEventTypeId(std::string_view type_name) noexcept
{
    EventTypeRegistry& registry = GlobalEventTypeRegistry();
    const std::scoped_lock lock(registry.mutex);
    if (const auto it = registry.ids.find(type_name); it != registry.ids.end())
    {
        return it->second;
    }
    const std::size_t id = registry.next_id++;
    registry.ids.emplace(type_name, id);
    return id;
}

} // namespace detail

struct EventBus::Channel
{
    struct Slot
    {
        std::uint64_t id = 0U;
        bool active = false;
        std::function<void(const void*)> fn;
    };

    std::vector<Slot> slots;
    mutable std::uint32_t dispatch_depth = 0U;
    mutable bool dirty = false;
};

EventSubscription::EventSubscription(EventBus* bus, std::size_t type_id, std::uint64_t id) noexcept
    : m_bus(bus), m_type_id(type_id), m_id(id)
{
}

EventSubscription::~EventSubscription()
{
    Reset();
}

EventSubscription::EventSubscription(EventSubscription&& other) noexcept
    : m_bus(std::exchange(other.m_bus, nullptr)), m_type_id(std::exchange(other.m_type_id, 0U)),
      m_id(std::exchange(other.m_id, 0U))
{
}

EventSubscription& EventSubscription::operator=(EventSubscription&& other) noexcept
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

void EventSubscription::Reset() noexcept
{
    if (m_bus != nullptr && m_id != 0U)
    {
        m_bus->Unsubscribe(m_type_id, m_id);
    }
    m_bus = nullptr;
    m_type_id = 0U;
    m_id = 0U;
}

EventBus::EventBus() = default;
EventBus::~EventBus() = default;

EventSubscription EventBus::SubscribeRaw(std::size_t type_id, std::function<void(const void*)> fn)
{
    Channel& channel = EnsureChannel(type_id);
    const std::uint64_t id = m_next_sub_id++;
    channel.slots.push_back(Channel::Slot{
        .id = id,
        .active = true,
        .fn = std::move(fn),
    });
    return EventSubscription(this, type_id, id);
}

void EventBus::PublishRaw(std::size_t type_id, const void* raw) const
{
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
            channel.slots[i].fn(raw);
        }
    }
    --channel.dispatch_depth;
    if (channel.dispatch_depth == 0U && channel.dirty)
    {
        CompactChannel(channel);
    }
}

void EventBus::EnqueueRaw(std::function<void()> fn)
{
    m_queue.push_back(std::move(fn));
}

void EventBus::Flush()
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

void EventBus::Unsubscribe(std::size_t type_id, std::uint64_t id) noexcept
{
    if (id == 0U || type_id >= m_channels.size() || !m_channels[type_id])
    {
        return;
    }
    Channel& channel = *m_channels[type_id];
    for (Channel::Slot& slot : channel.slots)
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

std::size_t EventBus::PendingCount() const noexcept
{
    return m_queue.size();
}

void EventBus::Clear() noexcept
{
    m_queue.clear();
    m_channels.clear();
}

EventBus::Channel& EventBus::EnsureChannel(std::size_t type_id)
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

void EventBus::CompactChannel(Channel& channel) noexcept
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

} // namespace core
