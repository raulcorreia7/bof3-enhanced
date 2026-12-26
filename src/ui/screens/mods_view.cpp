#include "base/memory/string_map.h"
#include "base/text/strings.h"
#include "features/mods/mod_store.h"
#include "features/mods/script/manifest.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/ui_node.h"
#include "ui/toolkit/ui_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace modding;
using namespace runtime;

namespace
{

enum class StoreFilter : std::uint8_t
{
    All = 0,
    Installed = 1,
    Updates = 2,
    Gameplay = 3,
    VisualsUI = 4,
    Languages = 5,
};

constexpr std::array<std::string_view, 6> kCategoryFilterLabels = {
    "All", "Installed", "Updates", "Gameplay", "Visuals & UI", "Languages",
};

enum class PackAction : std::uint8_t
{
    Install,
    Update,
    Reinstall,
    Remove,
};

struct ModLookupEntry
{
    std::size_t index = 0U;
    bool enabled = false;
};

struct ModIndex
{
    std::size_t total = 0U;
    std::size_t active = 0U;
    core::memory::StringMap<ModLookupEntry> by_name;
};

enum class PackCategory : std::uint8_t
{
    Gameplay = 0,
    VisualsUI = 1,
    OptionalMedia = 2,
    Languages = 3,
};

struct StoreView
{
    CatalogState catalog;
    core::memory::StringMap<PackState> packs;
    ModIndex mod_index;
    StoreFilter filter = StoreFilter::All;
    std::uint64_t ui_revision = 0U;
    std::array<std::size_t, kCategoryFilterLabels.size()> filter_counts{};
    bool filter_counts_valid = false;
    std::array<std::string, kCategoryFilterLabels.size()> filter_labels{};
    std::array<std::string_view, kCategoryFilterLabels.size()> filter_views{};
};

std::map<const OverlayState*, StoreView>& StoreViews()
{
    static std::map<const OverlayState*, StoreView> s_models;
    return s_models;
}

bool IsStoreBusy(const OverlayState& ov) noexcept
{
    return ov.cfg.mods.store_busy && ov.cfg.mods.store_busy();
}

void MarkPendingAction(PackState& lc, const ModStoreItem& item)
{
    if (!item.install_pending || lc.Status() == PackStatus::Failed)
    {
        return;
    }
    if (item.update_available)
    {
        (void)lc.StartUpdate();
        return;
    }
    (void)(item.installed ? lc.StartReinstall() : lc.StartInstall());
}

void SyncCatalog(const OverlayState& ov, StoreView& vm, bool busy)
{
    if (busy || !ov.mod_store_loaded)
    {
        return;
    }
    const CatalogStatus target =
        ov.mod_store_status.empty() ? CatalogStatus::Ready : CatalogStatus::Error;
    const bool status_changed =
        target == CatalogStatus::Error && vm.catalog.Error() != ov.mod_store_status;
    if (vm.catalog.Status() != target || status_changed)
    {
        (void)vm.catalog.Transition(target, ov.mod_store_status);
    }
}

void SyncPacks(const OverlayState& ov, StoreView& vm)
{
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        PackState& lc = vm.packs.try_emplace(item.id).first->second;
        if (!lc.IsBusy())
        {
            lc.SyncInstalled(item.installed);
            MarkPendingAction(lc, item);
        }
    }
}

void SyncStoreView(const OverlayState& ov, StoreView& vm)
{
    const bool busy = IsStoreBusy(ov);
    const bool fresh_idle = !busy && !ov.mod_store_loaded && ov.mod_store_items.empty() &&
                            ov.mod_store_status.empty() &&
                            vm.catalog.Status() != CatalogStatus::Refreshing;
    if (fresh_idle)
    {
        if (vm.catalog.Status() != CatalogStatus::Idle)
        {
            (void)vm.catalog.Transition(CatalogStatus::Idle);
        }
        vm.packs.clear();
        vm.mod_index.by_name.clear();
        vm.filter_counts_valid = false;
        return;
    }
    SyncCatalog(ov, vm, busy);
    SyncPacks(ov, vm);
}

StoreView& ViewFor(const OverlayState& ov)
{
    StoreView& vm = StoreViews()[&ov];
    SyncStoreView(ov, vm);
    return vm;
}

const PackState& PackFor(const StoreView& vm, const ModStoreItem& item)
{
    static const PackState s_empty_pack{};
    if (const auto it = vm.packs.find(item.id); it != vm.packs.end())
    {
        return it->second;
    }
    return s_empty_pack;
}

PackCategory ClassifyCategory(std::string_view raw_category) noexcept
{
    if (core::EqualsIgnoreCaseAscii(raw_category, "language") ||
        core::EqualsIgnoreCaseAscii(raw_category, "languages") ||
        core::EqualsIgnoreCaseAscii(raw_category, "localization") ||
        core::EqualsIgnoreCaseAscii(raw_category, "translation") ||
        core::EqualsIgnoreCaseAscii(raw_category, "l10n"))
    {
        return PackCategory::Languages;
    }
    if (core::EqualsIgnoreCaseAscii(raw_category, "movie") ||
        core::EqualsIgnoreCaseAscii(raw_category, "media"))
    {
        return PackCategory::OptionalMedia;
    }
    if (core::EqualsIgnoreCaseAscii(raw_category, "visual") ||
        core::EqualsIgnoreCaseAscii(raw_category, "visuals") ||
        core::EqualsIgnoreCaseAscii(raw_category, "ui") ||
        core::EqualsIgnoreCaseAscii(raw_category, "hud") ||
        core::EqualsIgnoreCaseAscii(raw_category, "theme") ||
        core::EqualsIgnoreCaseAscii(raw_category, "themes") ||
        core::EqualsIgnoreCaseAscii(raw_category, "texture") ||
        core::EqualsIgnoreCaseAscii(raw_category, "textures") ||
        core::EqualsIgnoreCaseAscii(raw_category, "graphics") ||
        core::EqualsIgnoreCaseAscii(raw_category, "font") ||
        core::EqualsIgnoreCaseAscii(raw_category, "fonts"))
    {
        return PackCategory::VisualsUI;
    }
    return PackCategory::Gameplay;
}

std::string_view CategoryLabel(PackCategory category) noexcept
{
    switch (category)
    {
    case PackCategory::Languages:
        return "Languages";
    case PackCategory::OptionalMedia:
        return "Optional Media";
    case PackCategory::VisualsUI:
        return "Visuals & UI";
    case PackCategory::Gameplay:
        return "Gameplay";
    }
    return "Gameplay";
}

std::string_view CategoryName(std::string_view raw_category) noexcept
{
    return CategoryLabel(ClassifyCategory(raw_category));
}

bool MatchesFilter(const ModStoreItem& item, const PackState& lc, PackCategory category,
                   StoreFilter filter) noexcept
{
    switch (filter)
    {
    case StoreFilter::All:
        return true;
    case StoreFilter::Installed:
        return item.installed || lc.IsInstalled();
    case StoreFilter::Updates:
        return item.update_available && !item.incompatible;
    case StoreFilter::Gameplay:
        return category == PackCategory::Gameplay;
    case StoreFilter::VisualsUI:
        return category == PackCategory::VisualsUI || category == PackCategory::OptionalMedia;
    case StoreFilter::Languages:
        return category == PackCategory::Languages;
    }
    return true;
}

void RebuildModIndex(const OverlayState& ov, ModIndex& index)
{
    index.by_name.clear();
    index.total = 0U;
    index.active = 0U;
    if (!ov.cfg.mods.count)
    {
        return;
    }
    index.total = ov.cfg.mods.count();
    index.by_name.reserve(index.total);
    for (std::size_t i = 0U; i < index.total; ++i)
    {
        const bool enabled = ov.cfg.mods.enabled && ov.cfg.mods.enabled(i);
        if (enabled)
        {
            ++index.active;
        }
        if (ov.cfg.mods.name)
        {
            index.by_name.try_emplace(ov.cfg.mods.name(i), ModLookupEntry{i, enabled});
        }
    }
}

const ModLookupEntry* FindModEntry(const ModIndex& index, std::string_view name) noexcept
{
    if (const auto it = index.by_name.find(name); it != index.by_name.end())
    {
        return &it->second;
    }
    return nullptr;
}

bool IsModEnabled(const ModLookupEntry* entry) noexcept
{
    return entry != nullptr && entry->enabled;
}

void MarkStoreItemState(OverlayState& ov, std::string_view id, bool install)
{
    for (ModStoreItem& entry : ov.mod_store_items)
    {
        if (entry.id != id)
        {
            continue;
        }
        entry.installed = install;
        entry.installed_version = install ? entry.version : std::string{};
        entry.update_available = false;
        entry.install_pending = false;
        entry.transfer_phase.clear();
        if (install || !entry.incompatible)
        {
            if (entry.badge != "Default On")
            {
                entry.badge.clear();
            }
        }
    }
}

void MarkStoreInstallPending(OverlayState& ov, std::string_view id, bool pending)
{
    for (ModStoreItem& entry : ov.mod_store_items)
    {
        if (entry.id == id)
        {
            entry.install_pending = pending;
            if (!pending)
            {
                entry.transfer_phase.clear();
            }
            return;
        }
    }
}

void RefreshModStoreCatalog(OverlayState& ov)
{
    StoreView& vm = ViewFor(ov);
    if (ov.cfg.mods.store_refresh_async)
    {
        if (IsStoreBusy(ov) || vm.catalog.IsBusy())
        {
            PushToast(ov, "Mod store is busy; wait for the current job", ActiveTheme(ov).accent);
            return;
        }
        if (!vm.catalog.Transition(CatalogStatus::Refreshing) || !ov.cfg.mods.store_refresh_async())
        {
            (void)vm.catalog.Transition(CatalogStatus::Error, "Could not start catalog refresh");
            ++vm.ui_revision;
            PushToast(ov, "Could not start catalog refresh", ActiveTheme(ov).danger);
            return;
        }
        ++vm.ui_revision;
        ov.mod_store_status.clear();
        PushToast(ov, "Refreshing mod catalogs in background...", ActiveTheme(ov).accent);
        return;
    }
    if (!ov.cfg.mods.store_refresh)
    {
        return;
    }
    (void)vm.catalog.Transition(CatalogStatus::Refreshing);
    ov.mod_store_items.clear();
    ov.mod_store_status = ov.cfg.mods.store_refresh(ov.mod_store_items);
    ov.mod_store_loaded = true;
    if (!ov.mod_store_status.empty())
    {
        (void)vm.catalog.Transition(CatalogStatus::Error, ov.mod_store_status);
        ++vm.ui_revision;
        PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
        return;
    }
    (void)vm.catalog.Transition(CatalogStatus::Ready);
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        vm.packs[item.id].SyncInstalled(item.installed);
    }
    ++vm.ui_revision;
    PushToast(ov, std::format("Loaded {} pack(s)", ov.mod_store_items.size()),
              ActiveTheme(ov).accent);
}

bool BeginPackAction(PackState& lc, PackAction kind)
{
    switch (kind)
    {
    case PackAction::Install:
        return lc.StartInstall();
    case PackAction::Update:
        return lc.StartUpdate();
    case PackAction::Reinstall:
        return lc.StartReinstall();
    case PackAction::Remove:
        return lc.StartRemove();
    }
    return false;
}

PackAction PrimaryAction(const ModStoreItem& item, const PackState& lc)
{
    if (item.update_available)
    {
        return PackAction::Update;
    }
    return (item.installed || lc.IsInstalled()) ? PackAction::Reinstall : PackAction::Install;
}

std::string ActionMessage(std::string_view id, bool is_remove, bool ok, std::string_view msg)
{
    if (!msg.empty())
    {
        return std::string(msg);
    }
    if (!ok)
    {
        return std::format("Operation failed for {}", id);
    }
    return std::format("{} {}", is_remove ? "Removed" : "Installed", id);
}

void StartPackAction(OverlayState& ov, StoreView& vm, PackState& lc, const std::string& id,
                     PackAction kind)
{
    if (!BeginPackAction(lc, kind))
    {
        PushToast(ov, std::format("Cannot start action for {} right now", id),
                  ActiveTheme(ov).danger);
        return;
    }
    if (!ov.cfg.mods.store_install_async(id))
    {
        (void)lc.Fail(std::format("{} is not available in the loaded catalog", id));
        (void)lc.Revert();
        ++vm.ui_revision;
        PushToast(ov, std::format("{} is not in the loaded catalog", id), ActiveTheme(ov).danger);
        return;
    }
    MarkStoreInstallPending(ov, id, true);
    ++vm.ui_revision;
    PushToast(ov, std::format("{} {} in background...", ToString(lc.Status()), id),
              ActiveTheme(ov).accent);
}

void RunPackAction(OverlayState& ov, StoreView& vm, PackState& lc, const std::string& id,
                   PackAction kind)
{
    const bool is_remove = kind == PackAction::Remove;
    const auto& action = is_remove ? ov.cfg.mods.store_remove : ov.cfg.mods.store_install;
    if (!action)
    {
        return;
    }
    if (!BeginPackAction(lc, kind))
    {
        PushToast(ov, std::format("Cannot start action for {} right now", id),
                  ActiveTheme(ov).danger);
        return;
    }
    const auto [ok, msg] = action(id);
    if (ok)
    {
        (void)lc.Finish();
        MarkStoreItemState(ov, id, !is_remove);
    }
    else
    {
        (void)lc.Fail(msg);
        MarkStoreInstallPending(ov, id, false);
    }
    ++vm.ui_revision;
    PushToast(ov, ActionMessage(id, is_remove, ok, msg),
              ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void RunAction(OverlayState& ov, const std::string& id, PackAction kind)
{
    StoreView& vm = ViewFor(ov);
    PackState& lc = vm.packs[id];
    if (lc.IsBusy())
    {
        PushToast(ov, std::format("{} is already busy ({})", id, ToString(lc.Status())),
                  ActiveTheme(ov).accent);
        return;
    }
    if (kind != PackAction::Remove && ov.cfg.mods.store_install_async)
    {
        StartPackAction(ov, vm, lc, id, kind);
        return;
    }
    RunPackAction(ov, vm, lc, id, kind);
}

std::vector<std::string> UpdatableStoreIds(const OverlayState& ov, const StoreView& vm)
{
    std::vector<std::string> ids;
    for (const ModStoreItem& entry : ov.mod_store_items)
    {
        if (entry.update_available && !entry.incompatible && !PackFor(vm, entry).IsBusy())
        {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

void QueueStoreUpdates(OverlayState& ov, StoreView& vm, const std::vector<std::string>& ids)
{
    std::size_t queued = 0U;
    for (const std::string& id : ids)
    {
        PackState& lc = vm.packs[id];
        if (!lc.StartUpdate())
        {
            continue;
        }
        if (ov.cfg.mods.store_install_async(id))
        {
            MarkStoreInstallPending(ov, id, true);
            ++queued;
        }
        else
        {
            (void)lc.Fail(std::format("Failed to queue update for {}", id));
            (void)lc.Revert();
        }
    }
    ++vm.ui_revision;
    const std::string summary = std::format("Queued {} pack update(s) in background", queued);
    PushToast(ov, summary, queued == ids.size() ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void InstallStoreUpdatesSync(OverlayState& ov, StoreView& vm, const std::vector<std::string>& ids)
{
    std::size_t updated = 0U;
    std::size_t failed = 0U;
    for (const std::string& id : ids)
    {
        PackState& lc = vm.packs[id];
        if (!lc.StartUpdate())
        {
            continue;
        }
        const auto [ok, msg] = ov.cfg.mods.store_install(id);
        if (ok)
        {
            (void)lc.Finish();
            ++updated;
            MarkStoreItemState(ov, id, true);
        }
        else
        {
            (void)lc.Fail(msg);
            ++failed;
        }
    }
    ++vm.ui_revision;
    const std::string summary = failed == 0U
                                    ? std::format("Updated {} pack(s)", updated)
                                    : std::format("Updated {} pack(s), {} failed", updated, failed);
    PushToast(ov, summary, failed == 0U ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void UpdateAllStoreItems(OverlayState& ov)
{
    StoreView& vm = ViewFor(ov);
    const std::vector<std::string> ids = UpdatableStoreIds(ov, vm);
    if (ids.empty())
    {
        return;
    }
    if (ov.cfg.mods.store_install_async)
    {
        QueueStoreUpdates(ov, vm, ids);
        return;
    }
    InstallStoreUpdatesSync(ov, vm, ids);
}

std::string FormatStoreBytes(std::uint64_t bytes)
{
    if (bytes == 0U)
    {
        return {};
    }
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    if (static_cast<double>(bytes) >= kMiB)
    {
        return std::format("{:.1f} MB", static_cast<double>(bytes) / kMiB);
    }
    if (static_cast<double>(bytes) >= kKiB)
    {
        return std::format("{:.1f} KB", static_cast<double>(bytes) / kKiB);
    }
    return std::format("{} B", bytes);
}

std::string FormatStoreHelp(const ModStoreItem& item, const PackState& lc)
{
    if (lc.Status() == PackStatus::Failed && !lc.Error().empty())
    {
        return std::format("Last error: {}. Select to retry.", lc.Error());
    }
    std::string help =
        item.description.empty() ? std::string("Verified official PK4 pack.") : item.description;
    if (!item.version.empty())
    {
        help += item.installed && !item.installed_version.empty() &&
                        item.installed_version != item.version
                    ? std::format(" (v{} -> v{})", item.installed_version, item.version)
                    : std::format(" (v{})", item.version);
    }
    if (const std::string size = FormatStoreBytes(item.bytes); !size.empty())
    {
        help += " - " + size;
    }
    if (item.category == "movie")
    {
        help += " - optional download; restart to play";
    }
    else if (item.restart_required)
    {
        help += " - restart required";
    }
    if (item.incompatible && !item.incompatible_reason.empty())
    {
        help += " - " + item.incompatible_reason;
    }
    return help;
}

std::pair<::ui::Tone, std::string> PackBadge(const OverlayState& ov, const ModStoreItem& item,
                                             const PackState& lc, const ModLookupEntry* mod_entry,
                                             ::ui::ViewState view_state)
{
    (void)ov;
    switch (lc.Status())
    {
    case PackStatus::Failed:
        return {::ui::Tone::Error, "Error"};
    case PackStatus::Installing:
        return {::ui::Tone::Info,
                item.transfer_phase.empty() ? std::string("Installing...") : item.transfer_phase};
    case PackStatus::Updating:
        return {::ui::Tone::Info,
                item.transfer_phase.empty() ? std::string("Updating...") : item.transfer_phase};
    case PackStatus::Reinstalling:
        return {::ui::Tone::Info,
                item.transfer_phase.empty() ? std::string("Reinstalling...") : item.transfer_phase};
    case PackStatus::Removing:
        return {::ui::Tone::Warning, "Removing..."};
    case PackStatus::Installed:
    case PackStatus::NotInstalled:
        break;
    }
    if (item.incompatible)
    {
        return {::ui::Tone::Error, "Incompatible"};
    }
    if (item.update_available)
    {
        return {::ui::Tone::Warning, "Update"};
    }
    if (item.installed || lc.IsInstalled())
    {
        if (IsModEnabled(mod_entry))
        {
            return {::ui::Tone::Success, item.badge == "Default On" ? std::string("Default On")
                                                                    : std::string("Enabled")};
        }
        return {::ui::Tone::Success, "Installed"};
    }
    if (item.badge == "Default On")
    {
        return {::ui::Tone::Accent, "Default On"};
    }
    if (item.category == "movie")
    {
        return {::ui::Tone::Accent, "Optional"};
    }
    return {::ui::Tone::Accent, std::string(::ui::ViewStateName(view_state))};
}

std::string ActionLabel(const ModStoreItem& item, const PackState& lc)
{
    if (lc.IsBusy())
    {
        if (!item.transfer_phase.empty())
        {
            return item.transfer_phase;
        }
        return std::string(ToString(lc.Status()));
    }
    if (lc.Status() == PackStatus::Failed)
    {
        return "Retry";
    }
    if (item.update_available)
    {
        return "Update";
    }
    return (item.installed || lc.IsInstalled()) ? "Reinstall" : "Install";
}

void ToggleMod(OverlayState& ov, StoreView& vm, std::size_t mod_index, const std::string& name)
{
    if (!ov.cfg.mods.toggle)
    {
        return;
    }
    if (ov.cfg.mods.needs_consent && ov.cfg.mods.needs_consent(mod_index) && ov.cfg.mods.consent)
    {
        (void)ov.cfg.mods.consent(mod_index);
    }
    const bool ok = ov.cfg.mods.toggle(mod_index);
    ++vm.ui_revision;
    if (!ok)
    {
        PushToast(ov, std::format("Could not toggle {}", name), ActiveTheme(ov).danger);
        return;
    }
    const bool enabled = ov.cfg.mods.enabled && ov.cfg.mods.enabled(mod_index);
    PushToast(ov, std::format("{} {}", name, enabled ? "enabled" : "disabled"),
              ActiveTheme(ov).accent);
}

std::string EnabledBadgeLabel(const ModStoreItem& item, bool enabled)
{
    if (!enabled)
    {
        return {};
    }
    return item.badge == "Default On" ? std::string("Default On") : std::string("Enabled");
}

void AddToggleRow(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder,
                  const ModStoreItem& item, const ModLookupEntry& mod_entry,
                  std::string_view id_prefix)
{
    const std::size_t mod_idx = mod_entry.index;
    const bool enabled = mod_entry.enabled;
    const std::string name = item.name;
    ui::Row toggle = ui::Action(
        std::format("  {} {}", enabled ? "Disable" : "Enable", name),
        [&ov, &vm, mod_idx, name] { ToggleMod(ov, vm, mod_idx, name); },
        [enabled] { return std::string(enabled ? "Enabled" : "Disabled"); }, {},
        enabled ? "Turn this installed pack off." : "Turn this installed pack on.",
        EnabledBadgeLabel(item, enabled));
    toggle.id = std::format("{}.toggle:{}", id_prefix, item.id);
    builder.Add(std::move(toggle));
}

void AddSettingsLink(const OverlayState& ov, ui::PageBuilder& builder, const ModStoreItem& item,
                     std::size_t mod_idx)
{
    if (!ov.cfg.mods.info)
    {
        return;
    }
    const auto* info = ov.cfg.mods.info(mod_idx);
    if (info == nullptr || info->settings.empty())
    {
        return;
    }
    builder.Link(
        std::format("  Configure {}", item.name), std::format("mod.{}", mod_idx),
        [] { return std::string("Settings"); }, "Open this mod's settings and options.");
}

void AddUninstallRow(OverlayState& ov, ui::PageBuilder& builder, const ModStoreItem& item,
                     const PackState& lc, std::string_view id_prefix)
{
    if (!ov.cfg.mods.store_remove || lc.IsBusy())
    {
        return;
    }
    const std::string id = item.id;
    ui::Row remove = ui::Action(
        std::format("  Remove {}", item.name), [&ov, id] { RunAction(ov, id, PackAction::Remove); },
        {},
        std::format("Remove {}.pk4 from the mods folder? You can reinstall it later from the "
                    "catalog.",
                    id),
        "Delete the downloaded .pk4 file from the mods folder.");
    remove.id = std::format("{}.remove:{}", id_prefix, id);
    builder.Add(std::move(remove));
}

void AddInstalledActions(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder,
                         const ModStoreItem& item, const PackState& lc,
                         const ModLookupEntry* mod_entry, std::string_view id_prefix)
{
    if (mod_entry != nullptr)
    {
        AddToggleRow(ov, vm, builder, item, *mod_entry, id_prefix);
        AddSettingsLink(ov, builder, item, mod_entry->index);
    }
    AddUninstallRow(ov, builder, item, lc, id_prefix);
}

void AddPackRows(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder,
                 const ModStoreItem& item, std::string_view id_prefix,
                 bool include_installed_extras)
{
    const PackState& lc = PackFor(vm, item);
    const ModLookupEntry* mod_entry = FindModEntry(vm.mod_index, item.name);
    const std::string id = item.id;
    const std::string name = item.name;
    const std::string help = FormatStoreHelp(item, lc);
    const auto [tone, badge_label] = PackBadge(ov, item, lc, mod_entry, ResolveModStoreState(ov));
    (void)tone;
    if (item.incompatible)
    {
        const std::string reason = item.incompatible_reason.empty()
                                       ? std::string("Incompatible pack")
                                       : item.incompatible_reason;
        ui::Row row = ui::Action(
            name, [&ov, reason] { PushToast(ov, reason, ActiveTheme(ov).danger); },
            [] { return std::string("Unavailable"); }, {}, help, badge_label);
        row.id = std::format("{}.item:{}", id_prefix, id);
        builder.Add(std::move(row));
        return;
    }
    const std::string verb = ActionLabel(item, lc);
    const PackAction kind = PrimaryAction(item, lc);
    std::string confirm;
    if (!lc.IsBusy())
    {
        confirm = std::format("{} {} from catalog? Files are verified before install.", verb, name);
    }
    ui::Row row = ui::Action(
        name,
        [&ov, id, kind, busy = lc.IsBusy()]
        {
            if (busy)
            {
                PushToast(ov, std::format("{} is still running in the background", id),
                          ActiveTheme(ov).accent);
                return;
            }
            RunAction(ov, id, kind);
        },
        [label = verb] { return label; }, confirm, help, badge_label);
    row.id = std::format("{}.install:{}", id_prefix, id);
    builder.Add(std::move(row));
    if (include_installed_extras && (item.installed || lc.IsInstalled()))
    {
        AddInstalledActions(ov, vm, builder, item, lc, mod_entry, id_prefix);
    }
}

void MarkBusyItems(OverlayState& ov, const StoreView& vm)
{
    for (ModStoreItem& item : ov.mod_store_items)
    {
        if (PackFor(vm, item).IsBusy())
        {
            item.install_pending = true;
        }
    }
}

void ApplyCatalogUpdate(OverlayState& ov, ModStoreUpdate& update)
{
    StoreView& vm = ViewFor(ov);
    const bool notify = ov.mode != OverlayMode::Hidden;
    const bool should_toast =
        notify && (!ov.mod_store_loaded || vm.catalog.Status() == CatalogStatus::Refreshing);
    ov.mod_store_loaded = true;
    if (!update.ok)
    {
        ov.mod_store_status =
            update.message.empty() ? "Catalog refresh failed" : std::move(update.message);
        (void)vm.catalog.Transition(CatalogStatus::Error, ov.mod_store_status);
        ++vm.ui_revision;
        if (notify)
        {
            PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
        }
        return;
    }
    ov.mod_store_items = std::move(update.items);
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        vm.packs[item.id].SyncInstalled(item.installed);
    }
    MarkBusyItems(ov, vm);
    ov.mod_store_status.clear();
    (void)vm.catalog.Transition(CatalogStatus::Ready);
    ++vm.ui_revision;
    if (!notify)
    {
        return;
    }
    if (!update.message.empty())
    {
        PushToast(ov, update.message, ActiveTheme(ov).danger);
    }
    else if (should_toast)
    {
        PushToast(ov, std::format("Loaded {} pack(s)", ov.mod_store_items.size()),
                  ActiveTheme(ov).accent);
    }
}

std::string InstallMessage(const ModStoreUpdate& update)
{
    if (!update.message.empty())
    {
        return update.message;
    }
    return update.ok ? std::format("Installed {}", update.id)
                     : std::format("Failed to install {}", update.id);
}

void ApplyPackResult(PackState& lc, bool ok, const std::string& message)
{
    if (ok)
    {
        if (!lc.Finish())
        {
            (void)lc.Transition(PackStatus::Installed);
        }
        return;
    }
    if (!lc.Fail(message))
    {
        (void)lc.SetFailed(lc.LastStable(), message);
    }
}

void RefreshStoreItems(OverlayState& ov, StoreView& vm, ModStoreUpdate& update)
{
    if (!update.items.empty())
    {
        ov.mod_store_items = std::move(update.items);
        for (const ModStoreItem& item : ov.mod_store_items)
        {
            vm.packs[item.id].SyncInstalled(item.installed);
        }
        MarkBusyItems(ov, vm);
        return;
    }
    if (update.ok)
    {
        MarkStoreItemState(ov, update.id, true);
        return;
    }
    MarkStoreInstallPending(ov, update.id, false);
}

void ApplyInstallUpdate(OverlayState& ov, ModStoreUpdate& update)
{
    StoreView& vm = ViewFor(ov);
    const std::string message = InstallMessage(update);
    ApplyPackResult(vm.packs[update.id], update.ok, message);
    RefreshStoreItems(ov, vm, update);
    ++vm.ui_revision;
    PushToast(ov, message, update.ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

} // namespace

void PollModStore(OverlayState& ov)
{
    if (!ov.cfg.mods.store_poll)
    {
        return;
    }
    for (ModStoreUpdate& update : ov.cfg.mods.store_poll())
    {
        if (update.kind == ModStoreUpdateKind::Catalog)
        {
            ApplyCatalogUpdate(ov, update);
        }
        else
        {
            ApplyInstallUpdate(ov, update);
        }
    }
}

bool CanManageMods(const OverlayState& ov) noexcept
{
    return !AssistsLocked(ov) && ov.cfg.mods.count && ov.cfg.mods.name && ov.cfg.mods.enabled &&
           ov.cfg.mods.toggle;
}

namespace
{

void AppendModStoreRetryAction(OverlayState& ov, ui::PageBuilder& builder, std::string label,
                               std::string help)
{
    ui::Row retry = ui::Action(
        std::move(label), [&ov] { RefreshModStoreCatalog(ov); }, {}, "", std::move(help));
    retry.id = "store.retry";
    builder.Add(std::move(retry));
}

void AppendModStoreIdleRow(OverlayState& ov, ui::PageBuilder& builder, ::ui::ViewState state,
                           const std::string& state_badge)
{
    ui::Row hint = ui::Header(state == ::ui::ViewState::Loading ? "Fetching catalog..."
                                                                : "Offline until requested");
    hint.help = "Select Refresh Catalog to fetch official and custom packs.";
    hint.badges.push_back(state_badge);
    hint.id = "store.hint";
    builder.Add(std::move(hint));
    if (state == ::ui::ViewState::Idle)
    {
        AppendModStoreRetryAction(
            ov, builder, "Load Official Catalog",
            "Connect to the catalog to browse, verify, and install mod packs.");
    }
}

bool AppendModStoreStatus(OverlayState& ov, ui::PageBuilder& builder)
{
    ui::Row refresh = ui::Action(
        "Refresh Catalog", [&ov] { RefreshModStoreCatalog(ov); }, {}, "",
        "Fetch the official bof3-mods catalog and any configured custom HTTPS catalogs.");
    refresh.id = "store.refresh";
    builder.Add(std::move(refresh));
    const ::ui::ViewState state = ResolveModStoreState(ov);
    const std::string state_badge(::ui::ViewStateName(state));
    if (state == ::ui::ViewState::Loading)
    {
        ui::Row working = ui::Header("Working in background...");
        working.help = "Downloads continue while you use the game; results appear when ready.";
        working.badges.push_back(state_badge);
        working.id = "store.working";
        builder.Add(std::move(working));
    }
    if (state == ::ui::ViewState::Idle ||
        ((!ov.mod_store_loaded || ov.mod_store_items.empty()) && state == ::ui::ViewState::Loading))
    {
        AppendModStoreIdleRow(ov, builder, state, state_badge);
        return true;
    }
    if (state == ::ui::ViewState::Error)
    {
        ui::Row err = ui::Header(ov.mod_store_status);
        err.help = "Check your connection and retry fetching the catalog.";
        err.badges.push_back(state_badge);
        err.id = "store.error";
        builder.Add(std::move(err));
        AppendModStoreRetryAction(ov, builder, "Retry Catalog Refresh",
                                  "Reconnect and try loading the mod catalog again.");
        return true;
    }
    if (state == ::ui::ViewState::Empty)
    {
        ui::Row empty = ui::Header("No packs available");
        empty.badges.push_back(state_badge);
        empty.id = "store.empty";
        builder.Add(std::move(empty));
        return true;
    }
    return false;
}

std::size_t AppendCategoryFilterRow(const OverlayState& ov, StoreView& vm, ui::PageBuilder& builder)
{
    std::array<std::size_t, kCategoryFilterLabels.size()> counts{};
    counts[static_cast<std::size_t>(StoreFilter::All)] = ov.mod_store_items.size();
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        const PackState& lc = PackFor(vm, item);
        if (item.installed || lc.IsInstalled())
        {
            ++counts[static_cast<std::size_t>(StoreFilter::Installed)];
        }
        if (item.update_available && !item.incompatible)
        {
            ++counts[static_cast<std::size_t>(StoreFilter::Updates)];
        }
        const PackCategory cat = ClassifyCategory(item.category);
        switch (cat)
        {
        case PackCategory::Gameplay:
            ++counts[static_cast<std::size_t>(StoreFilter::Gameplay)];
            break;
        case PackCategory::VisualsUI:
        case PackCategory::OptionalMedia:
            ++counts[static_cast<std::size_t>(StoreFilter::VisualsUI)];
            break;
        case PackCategory::Languages:
            ++counts[static_cast<std::size_t>(StoreFilter::Languages)];
            break;
        }
    }
    for (std::size_t i = 0U; i < kCategoryFilterLabels.size(); ++i)
    {
        if (!vm.filter_counts_valid || vm.filter_counts[i] != counts[i])
        {
            vm.filter_labels[i] = std::format("{} ({})", kCategoryFilterLabels[i], counts[i]);
            vm.filter_views[i] = vm.filter_labels[i];
            vm.filter_counts[i] = counts[i];
        }
    }
    vm.filter_counts_valid = true;
    builder.Filter(
        "store.filter", "Category", vm.filter_views, [&vm] { return static_cast<int>(vm.filter); },
        [&vm](int next)
        {
            vm.filter = static_cast<StoreFilter>(next);
            ++vm.ui_revision;
        },
        "Filter packs by install status, updates, gameplay, visuals, or language.");
    return counts[static_cast<std::size_t>(StoreFilter::Updates)];
}

void AppendUpdateAllRow(OverlayState& ov, ui::PageBuilder& builder, std::size_t update_count,
                        std::string_view id)
{
    if (update_count == 0U || (!ov.cfg.mods.store_install && !ov.cfg.mods.store_install_async))
    {
        return;
    }
    ui::Row row = ui::Action(
        std::format("Update All ({})", update_count), [&ov] { UpdateAllStoreItems(ov); }, {},
        std::format("Download and verify {} pack update(s)?", update_count),
        "Install every compatible pack update in one step.", "Update Available");
    row.id = std::string(id);
    builder.Add(std::move(row));
}

} // namespace

::ui::ViewState ResolveModStoreState(const OverlayState& ov) noexcept
{
    const bool busy = IsStoreBusy(ov);
    if (busy)
    {
        return ::ui::ViewState::Loading;
    }
    if (!ov.mod_store_loaded)
    {
        return ::ui::ViewState::Idle;
    }
    if (!ov.mod_store_status.empty())
    {
        return ::ui::ViewState::Error;
    }
    if (ov.mod_store_items.empty())
    {
        return ::ui::ViewState::Empty;
    }
    return ::ui::ViewState::Ready;
}

namespace
{
std::pair<::ui::Tone, std::string> ResolveModItemBadge(const ModStoreItem& item,
                                                       ::ui::ViewState state)
{
    if (item.incompatible)
    {
        return {::ui::Tone::Error, "Incompatible"};
    }
    if (item.install_pending)
    {
        return {::ui::Tone::Info,
                item.transfer_phase.empty() ? std::string("Installing...") : item.transfer_phase};
    }
    if (item.update_available)
    {
        return {::ui::Tone::Warning, "Update"};
    }
    if (item.installed)
    {
        return {::ui::Tone::Success, "Installed"};
    }
    if (item.badge == "Default On")
    {
        return {::ui::Tone::Accent, "Default On"};
    }
    return {::ui::Tone::Accent, std::string(::ui::ViewStateName(state))};
}

std::string FormatModCardSubtitle(const ModStoreItem& item)
{
    std::string subtitle;
    if (!item.version.empty())
    {
        subtitle = item.installed && !item.installed_version.empty() &&
                           item.installed_version != item.version
                       ? std::format("v{} -> v{}", item.installed_version, item.version)
                       : ("v" + item.version);
    }
    const std::string_view category = CategoryName(item.category);
    subtitle += subtitle.empty() ? std::string(category) : std::format(" / {}", category);
    if (const std::string size = FormatStoreBytes(item.bytes); !size.empty())
    {
        subtitle += " / " + size;
    }
    return subtitle;
}

::ui::DetailCardSpec MakeModDetailCardSpec(const ModStoreItem& item, ::ui::ViewState state)
{
    auto [tone, status_label] = ResolveModItemBadge(item, state);
    ::ui::DetailCardSpec spec{
        .id = "mod.detail_card",
        .title = item.name,
        .subtitle = FormatModCardSubtitle(item),
        .badges = {{.label = std::move(status_label), .tone = tone, .id = "mod.status_badge"}},
        .banner_sprite = item.banner_sprite,
        .thumbnail_sprite = item.thumbnail_sprite,
        .markdown = item.description.empty()
                        ? std::string("Verified **PK4** pack ready for installation.")
                        : item.description,
        .tone = tone,
        .elevated = true,
    };
    if (!item.badge.empty() && item.badge != "Default On")
    {
        spec.badges.push_back(
            {.label = item.badge, .tone = ::ui::Tone::Accent, .id = "mod.tag_badge"});
    }
    if (!item.incompatible)
    {
        spec.badges.push_back(
            {.label = "Verified", .tone = ::ui::Tone::Success, .id = "mod.verified_badge"});
    }
    return spec;
}
} // namespace

::ui::UINode BuildModDetailCardNode(const ModStoreItem& item, ::ui::ViewState state)
{
    return ::ui::DetailCard(MakeModDetailCardSpec(item, state));
}

void DrawModDetailCard(const ui::Canvas& c, const ui::Rect& bounds, const ModStoreItem& item,
                       ::ui::ViewState state, const ui::UITheme& ui_theme,
                       const ::ui::UITextureBank* textures, ::ui::MarkdownLayoutCache* md_cache)
{
    ::ui::DrawDetailCard(c, bounds, MakeModDetailCardSpec(item, state), ui_theme, textures,
                         md_cache);
}

std::function<std::string()> BrowseSummary(const OverlayState& ov)
{
    if (!ov.mod_store_loaded || !ov.mod_store_status.empty() || ov.mod_store_items.empty())
    {
        return {};
    }
    std::size_t update_count = 0U;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (item.update_available && !item.incompatible)
        {
            ++update_count;
        }
    }
    std::string label = update_count > 0U ? std::format("{} update(s)", update_count)
                                          : std::format("{} pack(s)", ov.mod_store_items.size());
    return [summary = std::move(label)] { return summary; };
}

bool HasModStore(const OverlayState& ov) noexcept
{
    return (ov.cfg.mods.store_refresh || ov.cfg.mods.store_refresh_async) &&
           (ov.cfg.mods.store_install || ov.cfg.mods.store_install_async);
}

void AppendModStoreBrowseRow(ui::PageBuilder& builder, const OverlayState& ov)
{
    if (!HasModStore(ov))
    {
        return;
    }
    builder.Link("Browse & Install Mod Packs", "system.mod_store", BrowseSummary(ov),
                 "Download and install official packs and custom sources.");
}

struct ModsSummaryCounts
{
    std::size_t active = 0U;
    std::size_t installed = 0U;
};

ModsSummaryCounts ComputeModsSummary(const StoreView& vm,
                                     const std::vector<const ModStoreItem*>& installed_store)
{
    std::size_t store_only = 0U;
    for (const ModStoreItem* item : installed_store)
    {
        if (FindModEntry(vm.mod_index, item->name) == nullptr)
        {
            ++store_only;
        }
    }
    return {.active = vm.mod_index.active, .installed = vm.mod_index.total + store_only};
}

void AppendModsHeroHeader(ui::PageBuilder& builder, const StoreView& vm,
                          const std::vector<const ModStoreItem*>& installed_store,
                          std::size_t update_count)
{
    const ModsSummaryCounts counts = ComputeModsSummary(vm, installed_store);
    ui::Row hero =
        ui::Header(std::format("{} Active / {} Installed", counts.active, counts.installed));
    hero.id = "mods.summary";
    hero.help = "Enabled mods currently active in this session and total installed packs.";
    if (update_count > 0U)
    {
        hero.badges.push_back(
            std::format("{} Update{}", update_count, update_count == 1U ? "" : "s"));
    }
    builder.Add(std::move(hero));
}

std::vector<const ModStoreItem*> InstalledStorePacks(const OverlayState& ov, const StoreView& vm,
                                                     std::size_t& update_count)
{
    std::vector<const ModStoreItem*> installed_store;
    installed_store.reserve(ov.mod_store_items.size());
    update_count = 0U;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        const PackState& lc = PackFor(vm, item);
        if (!item.installed && !lc.IsInstalled())
        {
            continue;
        }
        installed_store.push_back(&item);
        if (item.update_available && !item.incompatible)
        {
            ++update_count;
        }
    }
    return installed_store;
}

void AddInstalledSection(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder,
                         const std::vector<const ModStoreItem*>& installed_store,
                         std::size_t update_count)
{
    if (installed_store.empty())
    {
        return;
    }
    AppendUpdateAllRow(ov, builder, update_count, "mods.store.update_all");
    std::vector<const ModStoreItem*> active_packs;
    std::vector<const ModStoreItem*> inactive_packs;
    active_packs.reserve(installed_store.size());
    inactive_packs.reserve(installed_store.size());
    for (const ModStoreItem* item : installed_store)
    {
        if (IsModEnabled(FindModEntry(vm.mod_index, item->name)))
        {
            active_packs.push_back(item);
        }
        else
        {
            inactive_packs.push_back(item);
        }
    }
    if (!active_packs.empty())
    {
        builder.Header("Active Packs", "group:active_packs");
        for (const ModStoreItem* item : active_packs)
        {
            AddPackRows(ov, vm, builder, *item, "mods.store", true);
        }
    }
    if (!inactive_packs.empty())
    {
        builder.Header("Disabled / Installed Store", "group:disabled_store_packs");
        for (const ModStoreItem* item : inactive_packs)
        {
            AddPackRows(ov, vm, builder, *item, "mods.store", true);
        }
    }
}

void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || !CanManageMods(*context.overlay))
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    PollModStore(ov);
    StoreView& vm = ViewFor(ov);
    RebuildModIndex(ov, vm.mod_index);
    std::size_t installed_updates = 0U;
    const auto installed_store = InstalledStorePacks(ov, vm, installed_updates);
    if (HasModStore(ov) || !installed_store.empty())
    {
        AppendModsHeroHeader(builder, vm, installed_store, installed_updates);
        AppendModStoreBrowseRow(builder, ov);
    }
    AddInstalledSection(ov, vm, builder, installed_store, installed_updates);
    if (vm.mod_index.total == 0U && installed_store.empty())
    {
        builder.Empty(
            "No mods installed",
            "Place .pk4 files in the mods folder next to the executable, or browse the catalog.");
        if (HasModStore(ov))
        {
            builder.Link("Browse Official Catalog", "system.mod_store", {},
                         "Open the catalog to discover, verify, and install official mod packs.");
        }
    }
}

namespace
{
void AddPackGroup(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder, std::string title,
                  std::string group_id, const std::vector<const ModStoreItem*>& items)
{
    if (items.empty())
    {
        return;
    }
    builder.Header(std::move(title), std::move(group_id));
    for (const ModStoreItem* item : items)
    {
        AddPackRows(ov, vm, builder, *item, "store", true);
    }
}

void AppendStorePackGroups(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder)
{
    std::vector<const ModStoreItem*> standard_packs;
    std::vector<const ModStoreItem*> optional_media;
    standard_packs.reserve(ov.mod_store_items.size());
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        const PackCategory category = ClassifyCategory(item.category);
        if (!MatchesFilter(item, PackFor(vm, item), category, vm.filter))
        {
            continue;
        }
        auto& bucket = item.category == "movie" ? optional_media : standard_packs;
        bucket.push_back(&item);
    }
    if (standard_packs.empty() && optional_media.empty())
    {
        ui::Row empty = ui::Header("No packs match this filter");
        empty.help = "Switch Category to All to view every catalog pack.";
        empty.id = "store.filter_empty";
        builder.Add(std::move(empty));
        return;
    }
    AddPackGroup(ov, vm, builder, "Available Packs", "group:available_packs", standard_packs);
    AddPackGroup(ov, vm, builder, "Optional Media & 60fps Opening", "group:optional_media",
                 optional_media);
}
} // namespace

void BuildModStorePage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    PollModStore(ov);
    StoreView& vm = ViewFor(ov);
    if (AppendModStoreStatus(ov, builder))
    {
        return;
    }
    RebuildModIndex(ov, vm.mod_index);
    const std::size_t update_count = AppendCategoryFilterRow(ov, vm, builder);
    AppendUpdateAllRow(ov, builder, update_count, "store.update_all");
    AppendStorePackGroups(ov, vm, builder);
}

} // namespace ui::detail
