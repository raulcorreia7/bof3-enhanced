#include "engine/ui/provider/overlay_stack.h"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <tuple>
#include <utility>

namespace ui
{
namespace
{

[[nodiscard]] bool OverlayOrderLess(const OverlayEntry& lhs, const OverlayEntry& rhs) noexcept
{
    return std::tuple{static_cast<std::uint8_t>(lhs.band), lhs.suborder, lhs.sequence,
                      std::string_view{lhs.id}} < std::tuple{static_cast<std::uint8_t>(rhs.band),
                                                             rhs.suborder, rhs.sequence,
                                                             std::string_view{rhs.id}};
}

} // namespace

void OverlayStack::SortEntries() noexcept
{
    std::ranges::sort(m_entries, OverlayOrderLess);
}

bool OverlayStack::PushOverlay(OverlayEntry entry)
{
    if (entry.id.empty())
    {
        return false;
    }
    entry.sequence = m_next_sequence++;
    const auto existing = std::ranges::find(m_entries, entry.id, &OverlayEntry::id);
    if (existing != m_entries.end())
    {
        *existing = std::move(entry);
    }
    else
    {
        m_entries.push_back(std::move(entry));
    }
    SortEntries();
    return true;
}

bool OverlayStack::RemoveOverlay(std::string_view id)
{
    const auto erased =
        std::erase_if(m_entries, [id](const OverlayEntry& e) noexcept { return e.id == id; });
    return erased > 0U;
}

std::size_t OverlayStack::RemoveByOwner(std::uint32_t owner_pack_id, std::uint64_t generation)
{
    return std::erase_if(
        m_entries, [owner_pack_id, generation](const OverlayEntry& e) noexcept
        { return e.owner_pack_id == owner_pack_id && e.generation == generation; });
}

bool OverlayStack::SetVisible(std::string_view id, bool visible) noexcept
{
    const auto it = std::ranges::find(m_entries, id, &OverlayEntry::id);
    if (it == m_entries.end())
    {
        return false;
    }
    it->visible = visible;
    return true;
}

bool OverlayStack::SetBlocksLowerInput(std::string_view id, bool blocks) noexcept
{
    const auto it = std::ranges::find(m_entries, id, &OverlayEntry::id);
    if (it == m_entries.end())
    {
        return false;
    }
    it->blocks_lower_input = blocks;
    return true;
}

void OverlayStack::Clear() noexcept
{
    m_entries.clear();
    m_next_sequence = 1U;
}

const OverlayEntry* OverlayStack::Find(std::string_view id) const noexcept
{
    const auto it = std::ranges::find(m_entries, id, &OverlayEntry::id);
    return it == m_entries.end() ? nullptr : &*it;
}

std::vector<const OverlayEntry*> OverlayStack::EntriesInBand(OverlayBand band) const
{
    std::vector<const OverlayEntry*> out;
    for (const OverlayEntry& entry : m_entries)
    {
        if (entry.band == band)
        {
            out.push_back(&entry);
        }
    }
    return out;
}

std::optional<OverlayBand> OverlayStack::TopBlockingBand() const noexcept
{
    for (const OverlayEntry& entry : std::views::reverse(m_entries))
    {
        if (entry.BlocksLowerInput())
        {
            return entry.band;
        }
    }
    return std::nullopt;
}

bool OverlayStack::BlocksLowerInput(OverlayBand band) const noexcept
{
    return std::ranges::any_of(m_entries, [band](const OverlayEntry& entry) noexcept
                               { return entry.band == band && entry.BlocksLowerInput(); });
}

bool OverlayStack::CanReceiveInput(OverlayBand band) const noexcept
{
    const std::optional<OverlayBand> blocking = TopBlockingBand();
    if (!blocking.has_value())
    {
        return true;
    }
    return static_cast<std::uint8_t>(band) >= static_cast<std::uint8_t>(*blocking);
}

bool OverlayStack::CanOverlayReceiveInput(std::string_view id) const noexcept
{
    const OverlayEntry* entry = Find(id);
    if (entry == nullptr || !entry->visible)
    {
        return false;
    }
    return CanReceiveInput(entry->band);
}

const OverlayEntry* OverlayStack::FocusedOverlay() const noexcept
{
    for (const OverlayEntry& entry : std::views::reverse(m_entries))
    {
        if (entry.BlocksLowerInput())
        {
            return &entry;
        }
    }
    for (const OverlayEntry& entry : std::views::reverse(m_entries))
    {
        if (entry.visible)
        {
            return &entry;
        }
    }
    return nullptr;
}

NotificationQueue::NotificationQueue(std::size_t capacity) noexcept
    : m_capacity(std::max<std::size_t>(std::size_t{1U}, capacity))
{
}

std::size_t NotificationQueue::SelectEvictionIndex() const noexcept
{
    std::size_t best = 0U;
    for (std::size_t i = 1U; i < m_items.size(); ++i)
    {
        const auto cur_sev = static_cast<std::uint8_t>(m_items[i].severity);
        const auto best_sev = static_cast<std::uint8_t>(m_items[best].severity);
        if (cur_sev < best_sev ||
            (cur_sev == best_sev && m_items[i].sequence < m_items[best].sequence))
        {
            best = i;
        }
    }
    return best;
}

std::uint64_t NotificationQueue::PushNotification(Notification notification)
{
    notification.ttl_seconds = std::max(0.0F, notification.ttl_seconds);
    notification.remaining_seconds = notification.ttl_seconds;

    if (!notification.dedup_key.empty())
    {
        for (Notification& existing : m_items)
        {
            if (existing.dedup_key != notification.dedup_key)
            {
                continue;
            }
            const std::uint32_t next_updates = existing.update_count + 1U;
            const std::uint64_t seq = m_next_sequence++;
            existing = std::move(notification);
            existing.update_count = next_updates;
            existing.sequence = seq;
            return seq;
        }
    }

    if (m_items.size() >= m_capacity)
    {
        const std::size_t evict_idx = SelectEvictionIndex();
        m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(evict_idx));
    }

    notification.update_count = 1U;
    notification.sequence = m_next_sequence++;
    const std::uint64_t seq = notification.sequence;
    m_items.push_back(std::move(notification));
    return seq;
}

std::size_t NotificationQueue::Tick(float dt_seconds)
{
    const float step = std::max(0.0F, dt_seconds);
    for (Notification& item : m_items)
    {
        item.remaining_seconds -= step;
    }
    return std::erase_if(m_items, [](const Notification& item) noexcept
                         { return item.remaining_seconds <= 0.0F; });
}

bool NotificationQueue::Dismiss(std::uint64_t sequence)
{
    return std::erase_if(m_items, [sequence](const Notification& item) noexcept
                         { return item.sequence == sequence; }) > 0U;
}

std::size_t NotificationQueue::RemoveByOwner(std::uint32_t owner_pack_id, std::uint64_t generation)
{
    return std::erase_if(
        m_items, [owner_pack_id, generation](const Notification& item) noexcept
        { return item.owner_pack_id == owner_pack_id && item.generation == generation; });
}

void NotificationQueue::Clear() noexcept
{
    m_items.clear();
    m_next_sequence = 1U;
}

const Notification* NotificationQueue::FindBySequence(std::uint64_t sequence) const noexcept
{
    const auto it = std::ranges::find(m_items, sequence, &Notification::sequence);
    return it == m_items.end() ? nullptr : &*it;
}

const Notification* NotificationQueue::FindByDedupKey(std::string_view dedup_key) const noexcept
{
    if (dedup_key.empty())
    {
        return nullptr;
    }
    const auto it = std::ranges::find(m_items, dedup_key, &Notification::dedup_key);
    return it == m_items.end() ? nullptr : &*it;
}

std::optional<std::string_view>
NotificationQueue::ResolveAction(std::uint64_t sequence, std::uint32_t active_pack_id,
                                 std::uint64_t active_generation) const noexcept
{
    const Notification* item = FindBySequence(sequence);
    if (item == nullptr || !item->action.MatchesGeneration(active_pack_id, active_generation))
    {
        return std::nullopt;
    }
    return std::string_view{item->action.action_id};
}

} // namespace ui
