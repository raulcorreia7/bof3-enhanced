#include "engine/dev/hot_reload.h"

#include "base/fs/file_watcher.h"
#include "base/text/strings.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

constexpr std::array<std::string_view, kReloadCategoryCount> kCategoryNames = {
    "mods", "locales", "shaders", "textures", "game", "ui", "upscaler",
};

[[nodiscard]] bool IsValidCategory(ReloadCategory category) noexcept
{
    return static_cast<std::size_t>(category) < kReloadCategoryCount;
}

[[nodiscard]] std::uint32_t ClampDurationMs(std::chrono::steady_clock::time_point start,
                                            std::chrono::steady_clock::time_point end) noexcept
{
    if (end <= start)
    {
        return 0U;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    constexpr auto kMaxMs = static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max());
    return static_cast<std::uint32_t>(ms > kMaxMs ? kMaxMs : ms);
}

} // namespace

std::string_view ReloadCategoryName(ReloadCategory category) noexcept
{
    if (!IsValidCategory(category))
    {
        return "unknown";
    }
    return kCategoryNames[static_cast<std::size_t>(category)];
}

std::optional<ReloadCategory> ParseReloadCategory(std::string_view text) noexcept
{
    const std::string lower = core::LowerAscii(core::TrimAscii(text));
    if (lower == "mods")
    {
        return ReloadCategory::Mods;
    }
    if (lower == "locales" || lower == "l10n")
    {
        return ReloadCategory::Locales;
    }
    if (lower == "shaders")
    {
        return ReloadCategory::Shaders;
    }
    if (lower == "textures" || lower == "render")
    {
        return ReloadCategory::Textures;
    }
    if (lower == "game" || lower == "module" || lower == "game_module")
    {
        return ReloadCategory::GameModule;
    }
    if (lower == "ui" || lower == "overlay" || lower == "ui_module")
    {
        return ReloadCategory::UIModule;
    }
    if (lower == "upscaler" || lower == "tex_upscale" || lower == "upscaler_module")
    {
        return ReloadCategory::UpscalerModule;
    }
    return std::nullopt;
}

void HotReloadManager::RegisterHandler(ReloadCategory category,
                                       std::function<ReloadOutcome()> handler)
{
    if (!IsValidCategory(category))
    {
        return;
    }
    m_slots[static_cast<std::size_t>(category)].handler = std::move(handler);
}

std::uint64_t HotReloadManager::WatchFile(ReloadCategory category, std::string label,
                                          std::filesystem::path path, std::uint32_t debounce_ms)
{
    if (!IsValidCategory(category))
    {
        return 0U;
    }
    const std::uint64_t id = m_watcher.AddFile(std::move(label), std::move(path), debounce_ms);
    m_watch_categories.emplace(id, category);
    return id;
}

std::uint64_t HotReloadManager::WatchDirectory(ReloadCategory category, std::string label,
                                               std::filesystem::path dir,
                                               const std::vector<std::string>& extensions,
                                               bool recursive, std::uint32_t debounce_ms)
{
    if (!IsValidCategory(category))
    {
        return 0U;
    }
    const std::uint64_t id = m_watcher.AddDirectory(std::move(label), std::move(dir), extensions,
                                                    recursive, debounce_ms);
    m_watch_categories.emplace(id, category);
    return id;
}

void HotReloadManager::ClearWatches(ReloadCategory category)
{
    for (auto it = m_watch_categories.begin(); it != m_watch_categories.end();)
    {
        if (it->second == category)
        {
            m_watcher.Remove(it->first);
            it = m_watch_categories.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void HotReloadManager::SetWatchingEnabled(bool enabled) noexcept
{
    m_watching_enabled = enabled;
}

bool HotReloadManager::IsWatchingEnabled() const noexcept
{
    return m_watching_enabled;
}

void HotReloadManager::SetCategoryEnabled(ReloadCategory category, bool enabled) noexcept
{
    if (!IsValidCategory(category))
    {
        return;
    }
    m_slots[static_cast<std::size_t>(category)].enabled = enabled;
}

bool HotReloadManager::IsCategoryEnabled(ReloadCategory category) const noexcept
{
    if (!IsValidCategory(category))
    {
        return false;
    }
    return m_slots[static_cast<std::size_t>(category)].enabled;
}

std::vector<ReloadEvent> HotReloadManager::Poll(std::uint64_t now_ms)
{
    std::vector<ReloadEvent> events;
    if (!m_watching_enabled)
    {
        return events;
    }
    std::array<bool, kReloadCategoryCount> triggered{};
    for (const std::uint64_t watch_id : m_watcher.Poll(now_ms))
    {
        const auto it = m_watch_categories.find(watch_id);
        if (it != m_watch_categories.end() && IsValidCategory(it->second))
        {
            triggered[static_cast<std::size_t>(it->second)] = true;
        }
    }
    for (std::size_t i = 0U; i < kReloadCategoryCount; ++i)
    {
        if (triggered[i] && m_slots[i].enabled)
        {
            events.push_back(Reload(static_cast<ReloadCategory>(i), now_ms));
        }
    }
    return events;
}

ReloadEvent HotReloadManager::Reload(ReloadCategory category, std::uint64_t now_ms)
{
    ReloadEvent event{.category = category,
                      .ok = false,
                      .timestamp_ms = now_ms,
                      .duration_ms = 0U,
                      .message = {}};
    if (!IsValidCategory(category))
    {
        event.ok = false;
        event.message = "invalid reload category";
        return event;
    }
    CategorySlot& slot = m_slots[static_cast<std::size_t>(category)];
    if (!slot.handler)
    {
        event.ok = false;
        event.message =
            std::format("no reload handler registered for {}", ReloadCategoryName(category));
    }
    else
    {
        const auto start = std::chrono::steady_clock::now();
        ReloadOutcome outcome = slot.handler();
        const auto end = std::chrono::steady_clock::now();
        event.ok = outcome.ok;
        event.duration_ms = ClampDurationMs(start, end);
        event.message = std::move(outcome.message);
    }
    ++slot.reload_count;
    slot.last_ok = event.ok;
    slot.last_message = event.message;
    slot.last_timestamp_ms = now_ms;
    RecordEvent(event);
    return event;
}

std::vector<ReloadEvent> HotReloadManager::ReloadAll(std::uint64_t now_ms)
{
    std::vector<ReloadEvent> events;
    for (std::size_t i = 0U; i < kReloadCategoryCount; ++i)
    {
        if (m_slots[i].enabled && m_slots[i].handler)
        {
            events.push_back(Reload(static_cast<ReloadCategory>(i), now_ms));
        }
    }
    return events;
}

std::vector<ReloadTargetStatus> HotReloadManager::Status() const
{
    std::array<std::size_t, kReloadCategoryCount> watch_counts{};
    for (const auto& [id, category] : m_watch_categories)
    {
        (void)id;
        if (IsValidCategory(category))
        {
            ++watch_counts[static_cast<std::size_t>(category)];
        }
    }
    std::vector<ReloadTargetStatus> out;
    out.reserve(kReloadCategoryCount);
    for (std::size_t i = 0U; i < kReloadCategoryCount; ++i)
    {
        const CategorySlot& slot = m_slots[i];
        out.push_back(ReloadTargetStatus{
            .category = static_cast<ReloadCategory>(i),
            .enabled = slot.enabled,
            .watched = watch_counts[i] > 0U,
            .watch_count = watch_counts[i],
            .reload_count = slot.reload_count,
            .last_ok = slot.last_ok,
            .last_message = slot.last_message,
            .last_timestamp_ms = slot.last_timestamp_ms,
        });
    }
    return out;
}

std::span<const ReloadEvent> HotReloadManager::RecentEvents() const noexcept
{
    return m_events;
}

void HotReloadManager::RecordEvent(const ReloadEvent& event)
{
    if (m_events.size() >= kMaxReloadEvents)
    {
        m_events.erase(m_events.begin());
    }
    m_events.push_back(event);
}

} // namespace runtime
