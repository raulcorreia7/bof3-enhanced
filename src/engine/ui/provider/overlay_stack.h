#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

inline constexpr std::size_t kOverlayBandCount = 7U;
inline constexpr std::uint32_t kBuiltinOverlayOwnerPackId = 0U;
inline constexpr std::uint64_t kBuiltinOverlayGeneration = 0U;
inline constexpr std::uint32_t kOverlayBandLayerBase = 900U;
inline constexpr std::uint32_t kOverlayBandLayerStride = 100U;
inline constexpr float kDefaultNotificationTtlSec = 4.0F;
inline constexpr std::size_t kDefaultNotificationQueueCapacity = 32U;

enum class OverlayBand : std::uint8_t
{
    BaseHud = 0U,
    WorldPrompts = 1U,
    Dialogue = 2U,
    Menus = 3U,
    ModWidgets = 4U,
    Toasts = 5U,
    DevTools = 6U,
};

[[nodiscard]] constexpr std::uint32_t OverlayBandBaseLayer(OverlayBand band) noexcept
{
    return kOverlayBandLayerBase + (static_cast<std::uint32_t>(band) * kOverlayBandLayerStride);
}

struct OverlayEntry
{
    std::string id;
    OverlayBand band = OverlayBand::BaseHud;
    std::uint32_t owner_pack_id = kBuiltinOverlayOwnerPackId;
    std::uint64_t generation = kBuiltinOverlayGeneration;
    std::int32_t suborder = 0;
    bool visible = true;
    bool blocks_lower_input = false;
    std::uint64_t sequence = 0U;

    [[nodiscard]] constexpr bool BlocksLowerInput() const noexcept
    {
        return visible && blocks_lower_input;
    }
};

class OverlayStack
{
public:
    bool PushOverlay(OverlayEntry entry);
    bool RemoveOverlay(std::string_view id);
    std::size_t RemoveByOwner(std::uint32_t owner_pack_id, std::uint64_t generation);
    bool SetVisible(std::string_view id, bool visible) noexcept;
    bool SetBlocksLowerInput(std::string_view id, bool blocks) noexcept;
    void Clear() noexcept;

    [[nodiscard]] const OverlayEntry* Find(std::string_view id) const noexcept;

    [[nodiscard]] std::span<const OverlayEntry> Entries() const noexcept { return m_entries; }

    [[nodiscard]] std::vector<const OverlayEntry*> EntriesInBand(OverlayBand band) const;

    [[nodiscard]] std::optional<OverlayBand> TopBlockingBand() const noexcept;
    [[nodiscard]] bool BlocksLowerInput(OverlayBand band) const noexcept;
    [[nodiscard]] bool CanReceiveInput(OverlayBand band) const noexcept;
    [[nodiscard]] bool CanOverlayReceiveInput(std::string_view id) const noexcept;
    [[nodiscard]] const OverlayEntry* FocusedOverlay() const noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_entries.size(); }

    [[nodiscard]] bool Empty() const noexcept { return m_entries.empty(); }

private:
    void SortEntries() noexcept;

    std::vector<OverlayEntry> m_entries;
    std::uint64_t m_next_sequence = 1U;
};

enum class NotificationCategory : std::uint8_t
{
    System = 0U,
    Gameplay = 1U,
    Achievement = 2U,
    Mod = 3U,
    Network = 4U,
    Dev = 5U,
};

enum class NotificationSeverity : std::uint8_t
{
    Info = 0U,
    Success = 1U,
    Warning = 2U,
    Error = 3U,
};

struct NotificationAction
{
    std::string action_id;
    std::uint32_t owner_pack_id = kBuiltinOverlayOwnerPackId;
    std::uint64_t generation = kBuiltinOverlayGeneration;

    [[nodiscard]] bool Valid() const noexcept { return !action_id.empty(); }

    [[nodiscard]] bool MatchesGeneration(std::uint32_t pack_id,
                                         std::uint64_t active_generation) const noexcept
    {
        return Valid() && owner_pack_id == pack_id && generation == active_generation;
    }
};

struct NotificationArg
{
    std::string key;
    std::string value;

    [[nodiscard]] bool operator==(const NotificationArg&) const noexcept = default;
};

struct Notification
{
    std::string dedup_key;
    NotificationCategory category = NotificationCategory::System;
    NotificationSeverity severity = NotificationSeverity::Info;
    std::string locale_key;
    std::vector<NotificationArg> args;
    float ttl_seconds = kDefaultNotificationTtlSec;
    float remaining_seconds = kDefaultNotificationTtlSec;
    NotificationAction action;
    std::uint32_t owner_pack_id = kBuiltinOverlayOwnerPackId;
    std::uint64_t generation = kBuiltinOverlayGeneration;
    std::uint32_t update_count = 1U;
    std::uint64_t sequence = 0U;
};

class NotificationQueue
{
public:
    explicit NotificationQueue(std::size_t capacity = kDefaultNotificationQueueCapacity) noexcept;

    std::uint64_t PushNotification(Notification notification);
    std::size_t Tick(float dt_seconds);
    bool Dismiss(std::uint64_t sequence);
    std::size_t RemoveByOwner(std::uint32_t owner_pack_id, std::uint64_t generation);
    void Clear() noexcept;

    [[nodiscard]] const Notification* FindBySequence(std::uint64_t sequence) const noexcept;
    [[nodiscard]] const Notification* FindByDedupKey(std::string_view dedup_key) const noexcept;
    [[nodiscard]] std::optional<std::string_view>
    ResolveAction(std::uint64_t sequence, std::uint32_t active_pack_id,
                  std::uint64_t active_generation) const noexcept;

    [[nodiscard]] std::span<const Notification> Items() const noexcept { return m_items; }

    [[nodiscard]] std::size_t Size() const noexcept { return m_items.size(); }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_capacity; }

    [[nodiscard]] bool Empty() const noexcept { return m_items.empty(); }

private:
    [[nodiscard]] std::size_t SelectEvictionIndex() const noexcept;

    std::vector<Notification> m_items;
    std::size_t m_capacity = kDefaultNotificationQueueCapacity;
    std::uint64_t m_next_sequence = 1U;
};

} // namespace ui
