#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

inline constexpr std::size_t kMaxReloadEvents = 32U;
inline constexpr std::uint32_t kDefaultReloadDebounceMs = 200U;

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

class IHotReloadManager
{
public:
    IHotReloadManager() = default;
    IHotReloadManager(const IHotReloadManager&) = delete;
    IHotReloadManager& operator=(const IHotReloadManager&) = delete;
    virtual ~IHotReloadManager() = default;

    virtual void RegisterHandler(ReloadCategory category,
                                 std::function<ReloadOutcome()> handler) = 0;

    virtual std::uint64_t WatchFile(ReloadCategory category, std::string label,
                                    std::filesystem::path path,
                                    std::uint32_t debounce_ms = kDefaultReloadDebounceMs) = 0;

    virtual std::uint64_t WatchDirectory(ReloadCategory category, std::string label,
                                         std::filesystem::path dir,
                                         const std::vector<std::string>& extensions = {},
                                         bool recursive = true,
                                         std::uint32_t debounce_ms = kDefaultReloadDebounceMs) = 0;

    virtual void ClearWatches(ReloadCategory category) = 0;

    virtual void SetWatchingEnabled(bool enabled) noexcept = 0;

    [[nodiscard]] virtual bool IsWatchingEnabled() const noexcept = 0;

    virtual void SetCategoryEnabled(ReloadCategory category, bool enabled) noexcept = 0;

    [[nodiscard]] virtual bool IsCategoryEnabled(ReloadCategory category) const noexcept = 0;

    [[nodiscard]] virtual std::vector<ReloadEvent> Poll(std::uint64_t now_ms) = 0;

    [[nodiscard]] virtual ReloadEvent Reload(ReloadCategory category, std::uint64_t now_ms) = 0;

    [[nodiscard]] virtual std::vector<ReloadEvent> ReloadAll(std::uint64_t now_ms) = 0;

    [[nodiscard]] virtual std::vector<ReloadTargetStatus> Status() const = 0;

    [[nodiscard]] virtual std::span<const ReloadEvent> RecentEvents() const noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IHotReloadManager> CreateHotReloadManager();

} // namespace runtime
