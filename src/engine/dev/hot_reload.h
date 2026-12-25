#pragma once

#include "base/fs/file_watcher.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace runtime
{

inline constexpr std::size_t kMaxReloadEvents = 32U;

enum class ReloadCategory : std::uint8_t
{
    Mods = 0,
    Locales,
    Shaders,
    Textures,
    GameModule,
    UIModule,
    UpscalerModule,
    Count,
};

inline constexpr std::size_t kReloadCategoryCount = static_cast<std::size_t>(ReloadCategory::Count);

[[nodiscard]] std::string_view ReloadCategoryName(ReloadCategory category) noexcept;
[[nodiscard]] std::optional<ReloadCategory> ParseReloadCategory(std::string_view text) noexcept;

struct ReloadOutcome
{
    bool ok = false;
    std::string message;
};

struct ReloadEvent
{
    ReloadCategory category = ReloadCategory::Mods;
    bool ok = false;
    std::uint64_t timestamp_ms = 0U;
    std::uint32_t duration_ms = 0U;
    std::string message;
};

struct ReloadTargetStatus
{
    ReloadCategory category = ReloadCategory::Mods;
    bool enabled = true;
    bool watched = false;
    std::size_t watch_count = 0U;
    std::uint64_t reload_count = 0U;
    bool last_ok = true;
    std::string last_message;
    std::uint64_t last_timestamp_ms = 0U;
};

class HotReloadManager
{
public:
    void RegisterHandler(ReloadCategory category, std::function<ReloadOutcome()> handler);

    std::uint64_t WatchFile(ReloadCategory category, std::string label, std::filesystem::path path,
                            std::uint32_t debounce_ms = core::kDefaultWatchDebounceMs);

    std::uint64_t WatchDirectory(ReloadCategory category, std::string label,
                                 std::filesystem::path dir,
                                 const std::vector<std::string>& extensions = {},
                                 bool recursive = true,
                                 std::uint32_t debounce_ms = core::kDefaultWatchDebounceMs);

    void ClearWatches(ReloadCategory category);

    void SetWatchingEnabled(bool enabled) noexcept;

    [[nodiscard]] bool IsWatchingEnabled() const noexcept;

    void SetCategoryEnabled(ReloadCategory category, bool enabled) noexcept;

    [[nodiscard]] bool IsCategoryEnabled(ReloadCategory category) const noexcept;

    [[nodiscard]] std::vector<ReloadEvent> Poll(std::uint64_t now_ms);

    [[nodiscard]] ReloadEvent Reload(ReloadCategory category, std::uint64_t now_ms);

    [[nodiscard]] std::vector<ReloadEvent> ReloadAll(std::uint64_t now_ms);

    [[nodiscard]] std::vector<ReloadTargetStatus> Status() const;

    [[nodiscard]] std::span<const ReloadEvent> RecentEvents() const noexcept;

private:
    struct CategorySlot
    {
        bool enabled = true;
        std::function<ReloadOutcome()> handler;
        std::uint64_t reload_count = 0U;
        bool last_ok = true;
        std::string last_message;
        std::uint64_t last_timestamp_ms = 0U;
    };

    void RecordEvent(const ReloadEvent& event);

    core::FileWatcher m_watcher;
    std::array<CategorySlot, kReloadCategoryCount> m_slots{};
    std::unordered_map<std::uint64_t, ReloadCategory> m_watch_categories;
    std::vector<ReloadEvent> m_events;
    bool m_watching_enabled = true;
};

} // namespace runtime
