#include "base/event_bus.h"

#include "base/memory/string_map.h"

#include <atomic>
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
        std::atomic<bool> active{false};
        std::function<void(const void*)> fn;
    };

    std::vector<std::shared_ptr<Slot>> slots;
    std::uint32_t dispatch_depth = 0U;
    bool dirty = false;
};

struct EventSubscription::State
{
    std::vector<std::shared_ptr<EventBus::Channel>> channels;
    std::uint64_t next_sub_id = 1U;

    [[nodiscard]] bool IsActive(std::size_t type_id, std::uint64_t id) const noexcept
    {
        if (id == 0U || type_id >= channels.size() || !channels[type_id])
        {
            return false;
        }
        const EventBus::Channel& channel = *channels[type_id];
        for (const std::shared_ptr<EventBus::Channel::Slot>& slot : channel.slots)
        {
            if (slot && slot->id == id)
            {
                return slot->active.load(std::memory_order_relaxed);
            }
        }
        return false;
    }

    void Unsubscribe(std::size_t type_id, std::uint64_t id) noexcept
    {
        if (id == 0U || type_id >= channels.size() || !channels[type_id])
        {
            return;
        }
        EventBus::Channel& channel = *channels[type_id];
        for (const std::shared_ptr<EventBus::Channel::Slot>& slot : channel.slots)
        {
            if (slot && slot->id == id)
            {
                slot->active.store(false, std::memory_order_relaxed);
                channel.dirty = true;
                break;
            }
        }
        if (channel.dispatch_depth == 0U && channel.dirty)
        {
            EventBus::CompactChannel(channel);
        }
    }
};

EventSubscription::EventSubscription(std::weak_ptr<State> state, std::size_t type_id,
                                     std::uint64_t id) noexcept
    : m_state(std::move(state)), m_type_id(type_id), m_id(id)
{
}

EventSubscription::~EventSubscription()
{
    Reset();
}

EventSubscription::EventSubscription(EventSubscription&& other) noexcept
    : m_state(std::move(other.m_state)), m_type_id(std::exchange(other.m_type_id, 0U)),
      m_id(std::exchange(other.m_id, 0U))
{
    other.m_state.reset();
}

EventSubscription& EventSubscription::operator=(EventSubscription&& other) noexcept
{
    if (this != &other)
    {
        Reset();
        m_state = std::move(other.m_state);
        other.m_state.reset();
        m_type_id = std::exchange(other.m_type_id, 0U);
        m_id = std::exchange(other.m_id, 0U);
    }
    return *this;
}

bool EventSubscription::Active() const noexcept
{
    if (m_id == 0U)
    {
        return false;
    }
    const std::shared_ptr<State> state = m_state.lock();
    return state && state->IsActive(m_type_id, m_id);
}

void EventSubscription::Reset() noexcept
{
    if (m_id != 0U)
    {
        if (const std::shared_ptr<State> state = m_state.lock())
        {
            state->Unsubscribe(m_type_id, m_id);
        }
    }
    m_state.reset();
    m_type_id = 0U;
    m_id = 0U;
}

EventBus::EventBus() : m_state(std::make_shared<EventSubscription::State>()) {}

EventBus::~EventBus()
{
    Clear();
}

EventSubscription EventBus::SubscribeRaw(std::size_t type_id, std::function<void(const void*)> fn)
{
    Channel& channel = EnsureChannel(type_id);
    const std::uint64_t id = m_state->next_sub_id++;
    auto slot = std::make_shared<Channel::Slot>();
    slot->id = id;
    slot->active.store(true, std::memory_order_relaxed);
    slot->fn = std::move(fn);
    channel.slots.push_back(std::move(slot));
    return EventSubscription(m_state, type_id, id);
}

void EventBus::PublishRaw(std::size_t type_id, const void* raw) const
{
    // Pin state and channel across re-entrant Subscribe/Unsubscribe/Clear/destroy.
    const std::shared_ptr<EventSubscription::State> state = m_state;
    if (!state || type_id >= state->channels.size() || !state->channels[type_id])
    {
        return;
    }
    const std::shared_ptr<Channel> channel = state->channels[type_id];
    std::vector<std::shared_ptr<Channel::Slot>> snapshot = channel->slots;
    ++channel->dispatch_depth;
    for (const std::shared_ptr<Channel::Slot>& slot : snapshot)
    {
        if (slot && slot->active.load(std::memory_order_relaxed) && slot->fn)
        {
            slot->fn(raw);
        }
    }
    --channel->dispatch_depth;
    if (channel->dispatch_depth == 0U && channel->dirty)
    {
        CompactChannel(*channel);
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
    if (m_state)
    {
        m_state->Unsubscribe(type_id, id);
    }
}

std::size_t EventBus::PendingCount() const noexcept
{
    return m_queue.size();
}

void EventBus::Clear() noexcept
{
    m_queue.clear();
    if (!m_state)
    {
        return;
    }
    for (const std::shared_ptr<Channel>& channel : m_state->channels)
    {
        if (!channel)
        {
            continue;
        }
        for (const std::shared_ptr<Channel::Slot>& slot : channel->slots)
        {
            if (slot)
            {
                slot->active.store(false, std::memory_order_relaxed);
            }
        }
        channel->dirty = true;
    }
    m_state->channels.clear();
}

EventBus::Channel& EventBus::EnsureChannel(std::size_t type_id)
{
    if (type_id >= m_state->channels.size())
    {
        m_state->channels.resize(type_id + 1U);
    }
    if (!m_state->channels[type_id])
    {
        m_state->channels[type_id] = std::make_shared<Channel>();
    }
    return *m_state->channels[type_id];
}

void EventBus::CompactChannel(Channel& channel) noexcept
{
    std::size_t write = 0U;
    for (std::size_t read = 0U; read < channel.slots.size(); ++read)
    {
        if (channel.slots[read] && channel.slots[read]->active.load(std::memory_order_relaxed))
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
