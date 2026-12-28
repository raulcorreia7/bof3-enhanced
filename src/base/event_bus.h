#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace core
{

namespace detail
{

template <typename EventT> [[nodiscard]] constexpr std::string_view EventTypeName() noexcept
{
#if defined(_MSC_VER)
    return __FUNCSIG__;
#else
    return __PRETTY_FUNCTION__;
#endif
}

[[nodiscard]] std::size_t RegisterEventTypeId(std::string_view type_name) noexcept;

template <typename EventT> [[nodiscard]] std::size_t EventTypeId() noexcept
{
    static const std::size_t kTypeId = RegisterEventTypeId(EventTypeName<EventT>());
    return kTypeId;
}

} // namespace detail

class EventBus;

class EventSubscription
{
public:
    EventSubscription() = default;
    ~EventSubscription();

    EventSubscription(const EventSubscription&) = delete;
    EventSubscription& operator=(const EventSubscription&) = delete;

    EventSubscription(EventSubscription&& other) noexcept;
    EventSubscription& operator=(EventSubscription&& other) noexcept;

    [[nodiscard]] bool Active() const noexcept;

    void Reset() noexcept;

private:
    friend class EventBus;
    struct State;
    EventSubscription(std::weak_ptr<State> state, std::size_t type_id, std::uint64_t id) noexcept;

    std::weak_ptr<State> m_state;
    std::size_t m_type_id = 0U;
    std::uint64_t m_id = 0U;
};

class EventBus
{
public:
    EventBus();
    ~EventBus();

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;
    EventBus(EventBus&&) = delete;
    EventBus& operator=(EventBus&&) = delete;

    template <typename EventT, typename HandlerT>
    [[nodiscard]] EventSubscription Subscribe(HandlerT&& handler)
    {
        return SubscribeRaw(detail::EventTypeId<EventT>(),
                            [fn = std::forward<HandlerT>(handler)](const void* raw)
                            { fn(*static_cast<const EventT*>(raw)); });
    }

    template <typename EventT> void Publish(const EventT& event) const
    {
        PublishRaw(detail::EventTypeId<EventT>(), &event);
    }

    template <typename EventT> void Enqueue(EventT event)
    {
        EnqueueRaw([this, payload = std::move(event)]() { Publish(payload); });
    }

    void Flush();
    void Unsubscribe(std::size_t type_id, std::uint64_t id) noexcept;
    [[nodiscard]] std::size_t PendingCount() const noexcept;
    void Clear() noexcept;

private:
    struct Channel;
    friend struct EventSubscription::State;

    [[nodiscard]] EventSubscription SubscribeRaw(std::size_t type_id,
                                                 std::function<void(const void*)> fn);
    void PublishRaw(std::size_t type_id, const void* raw) const;
    void EnqueueRaw(std::function<void()> fn);
    Channel& EnsureChannel(std::size_t type_id);
    static void CompactChannel(Channel& channel) noexcept;

    std::shared_ptr<EventSubscription::State> m_state;
    std::vector<std::function<void()>> m_queue;
};

} // namespace core
