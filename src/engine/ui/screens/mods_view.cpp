#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/mod_store.h"
#include "engine/modding/script/manifest.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/theme.h"

#include <algorithm>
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
    bool keyed_by_id = false;
    core::memory::StringMap<ModLookupEntry> by_key;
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

} // namespace

void ReleaseModStoreView(const OverlayState& ov) noexcept
{
    StoreViews().erase(&ov);
}

namespace
{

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
        vm.mod_index.by_key.clear();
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
    if (core::string::EqualsIgnoreCaseAscii(raw_category, "language") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "languages") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "localization") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "translation") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "l10n"))
    {
        return PackCategory::Languages;
    }
    if (core::string::EqualsIgnoreCaseAscii(raw_category, "movie") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "media"))
    {
        return PackCategory::OptionalMedia;
    }
    if (core::string::EqualsIgnoreCaseAscii(raw_category, "visual") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "visuals") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "ui") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "hud") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "theme") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "themes") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "texture") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "textures") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "graphics") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "font") ||
        core::string::EqualsIgnoreCaseAscii(raw_category, "fonts"))
    {
        return PackCategory::VisualsUI;
    }
    return PackCategory::Gameplay;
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

OverlayModLookup::View ModView(const OverlayState& ov, std::size_t index)
{
    const auto& info = ov.cfg.mods.info;
    if (const auto* source = info.target<OverlayModLookup>())
    {
        return source->lookup(index);
    }
    return {.manifest = info ? info(index) : nullptr};
}

std::string_view PackType(const OverlayModLookup::View& view, std::string_view category)
{
    using core::string::EqualsIgnoreCaseAscii;
    const auto* pack = view.pack;
    if (EqualsIgnoreCaseAscii(category, "lighting") || (pack && !pack->brightmaps.empty()))
    {
        return "Lighting";
    }
    if (EqualsIgnoreCaseAscii(category, "items") || EqualsIgnoreCaseAscii(category, "item"))
    {
        return "Items";
    }
    if (EqualsIgnoreCaseAscii(category, "theme") || (pack && !pack->theme.empty()))
    {
        return "Theme";
    }
    if (EqualsIgnoreCaseAscii(category, "profile") || (pack && !pack->profile.empty()))
    {
        return "Profile";
    }
    if (view.manifest || EqualsIgnoreCaseAscii(category, "scripts"))
    {
        return "Scripts";
    }
    if ((pack && pack->textures) || ClassifyCategory(category) == PackCategory::VisualsUI)
    {
        return "Textures";
    }
    if ((pack && !pack->localization.empty()) ||
        ClassifyCategory(category) == PackCategory::Languages)
    {
        return "Language";
    }
    return (pack && pack->session_media) ||
                   ClassifyCategory(category) == PackCategory::OptionalMedia
               ? "Media"
               : "Assets";
}

bool HasConflict(const OverlayState& ov, const OverlayModLookup::View& view)
{
    if (!view.manifest || !view.pack)
    {
        return false;
    }
    for (const auto& dep : view.manifest->dependencies)
    {
        if (dep.kind != DependencyKind::Required && dep.kind != DependencyKind::Incompatible)
        {
            continue;
        }
        bool active = false;
        for (std::size_t i = 0; i < ov.cfg.mods.count(); ++i)
        {
            const auto* other = ModView(ov, i).pack;
            if (other && other->id == dep.id)
            {
                active = ov.cfg.mods.enabled(i);
                break;
            }
        }
        if (active != (dep.kind == DependencyKind::Required))
        {
            return true;
        }
    }
    return false;
}

void RebuildModIndex(const OverlayState& ov, ModIndex& index)
{
    index.by_key.clear();
    index.total = 0U;
    index.active = 0U;
    if (!ov.cfg.mods.count)
    {
        return;
    }
    index.total = ov.cfg.mods.count();
    index.keyed_by_id = ov.cfg.mods.info.target<OverlayModLookup>() != nullptr;
    index.by_key.reserve(index.total);
    for (std::size_t i = 0U; i < index.total; ++i)
    {
        const auto pack = DescribeMod(ov, i);
        if (pack.status == PackStatusLabel::Active ||
            (pack.status == PackStatusLabel::NeedsRestart && !pack.on))
        {
            ++index.active;
        }
        index.by_key.try_emplace(ModKey(ov, i), ModLookupEntry{i, pack.on});
    }
}

const ModLookupEntry* FindModEntry(const ModIndex& index, const ModStoreItem& item) noexcept
{
    const auto it = index.by_key.find(index.keyed_by_id ? item.id : item.name);
    return it != index.by_key.end() ? &it->second : nullptr;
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
        item.description.empty() ? std::string("Verified official ZIP pack.") : item.description;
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

std::string PackBadge(const ModStoreItem& item, const PackState& lc,
                      const ModLookupEntry* mod_entry, ::ui::ViewState view_state)
{
    switch (lc.Status())
    {
    case PackStatus::Failed:
        return "Error";
    case PackStatus::Installing:
        return item.transfer_phase.empty() ? std::string("Installing...") : item.transfer_phase;
    case PackStatus::Updating:
        return item.transfer_phase.empty() ? std::string("Updating...") : item.transfer_phase;
    case PackStatus::Reinstalling:
        return item.transfer_phase.empty() ? std::string("Reinstalling...") : item.transfer_phase;
    case PackStatus::Removing:
        return "Removing...";
    case PackStatus::Installed:
    case PackStatus::NotInstalled:
        break;
    }
    if (item.incompatible)
    {
        return "Incompatible";
    }
    if (item.update_available)
    {
        return "Update";
    }
    if (item.installed || lc.IsInstalled())
    {
        return mod_entry ? (IsModEnabled(mod_entry) ? "ON" : "OFF") : "NEEDS RESTART";
    }
    if (item.badge == "Default On")
    {
        return "Default On";
    }
    if (item.category == "movie")
    {
        return "Optional";
    }
    return std::string(::ui::ViewStateName(view_state));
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

void AddSettingsLink(const OverlayState& ov, ui::PageBuilder& builder, std::string_view name,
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
        std::format("Configure {}", name), std::format("mod.{}", mod_idx),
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
        std::format("Remove {} from the mods folder? You can reinstall it later from the "
                    "catalog.",
                    id),
        "Delete the downloaded .zip or legacy .pk4 pack from the mods folder.");
    remove.id = std::format("{}.remove:{}", id_prefix, id);
    builder.Add(std::move(remove));
}

void AddInstalledActions(OverlayState& ov, ui::PageBuilder& builder, const ModStoreItem& item,
                         const PackState& lc, const ModLookupEntry* mod_entry,
                         std::string_view id_prefix)
{
    if (mod_entry != nullptr)
    {
        auto row = ModToggle(ov, mod_entry->index);
        row.id = std::format("{}.toggle:{}", id_prefix, item.id);
        builder.Add(std::move(row));
        AddSettingsLink(ov, builder, item.name, mod_entry->index);
    }
    AddUninstallRow(ov, builder, item, lc, id_prefix);
}

void AddPackRows(OverlayState& ov, StoreView& vm, ui::PageBuilder& builder,
                 const ModStoreItem& item, std::string_view id_prefix)
{
    const PackState& lc = PackFor(vm, item);
    const ModLookupEntry* mod_entry = FindModEntry(vm.mod_index, item);
    const std::string id = item.id;
    const std::string name = item.name;
    const std::string help = FormatStoreHelp(item, lc);
    const std::string badge_label = PackBadge(item, lc, mod_entry, ResolveModStoreState(ov));
    if (item.installed || lc.IsInstalled())
    {
        AddInstalledActions(ov, builder, item, lc, mod_entry, id_prefix);
    }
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

bool AppendModStoreStatus(OverlayState& ov, ui::PageBuilder& builder)
{
    const ::ui::ViewState state = ResolveModStoreState(ov);
    const std::string state_badge(::ui::ViewStateName(state));
    if (state == ::ui::ViewState::Loading)
    {
        ui::Row working = ui::Header("Working in background...");
        working.badges.push_back(state_badge);
        working.id = "store.working";
        builder.Add(std::move(working));
        return !ov.mod_store_loaded || ov.mod_store_items.empty();
    }
    if (state == ::ui::ViewState::Error)
    {
        ui::Row err = ui::Header(ov.mod_store_status);
        err.help = "Check your connection and retry fetching the catalog.";
        err.badges.push_back(state_badge);
        err.id = "store.error";
        builder.Add(std::move(err));
        ui::Row retry = ui::Action(
            "Retry Catalog Refresh", [&ov] { RefreshModStoreCatalog(ov); }, {}, "",
            "Reconnect and try loading the mod catalog again.");
        retry.id = "store.retry";
        builder.Add(std::move(retry));
        return true;
    }
    const bool idle = state == ::ui::ViewState::Idle;
    ui::Row refresh = ui::Action(
        idle ? "Load Catalog" : "Refresh Catalog", [&ov] { RefreshModStoreCatalog(ov); }, {}, "",
        "Fetch the official bof3-mods catalog and any configured custom HTTPS catalogs.");
    refresh.id = "store.refresh";
    builder.Add(std::move(refresh));
    if (idle)
    {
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
        if (FindModEntry(vm.mod_index, *item) == nullptr)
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
    hero.help = "Packs active in this session and total installed packs.";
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

namespace
{

std::string OverrideSummary(const ModPack& pack, bool on)
{
    std::string targets;
    const auto add = [&](bool present, std::string_view name)
    {
        if (present)
        {
            if (!targets.empty())
            {
                targets += ", ";
            }
            targets += name;
        }
    };
    add(pack.textures, "textures");
    add(!pack.profile.empty(), "saved settings");
    add(!pack.brightmaps.empty(), "lighting");
    add(!pack.theme.empty(), "theme");
    add(!pack.ui_layout.empty(), "UI layout");
    add(!pack.scaling_rules.empty(), "scaling");
    add(!pack.localization.empty(), "language");
    add(!pack.font_hex.empty() || !pack.font_ui_ttf.empty(), "fonts");
    add(!pack.scripts.empty(), "scripts");
    add(pack.native.has_value(), "native code");
    add(pack.session_media, "media");
    if (targets.empty())
    {
        targets = pack.category.empty() ? "assets" : pack.category;
    }
    return (on ? "Overrides " : "Would override ") + targets;
}

// A bulk change must not silently replace another selected profile, theme or layer.
bool ReplacesSelection(const ModPack& pack, const ModPack& other)
{
    return (!pack.profile.empty() && !other.profile.empty()) ||
           (!pack.brightmaps.empty() && !other.brightmaps.empty()) ||
           (!pack.theme.empty() && !other.theme.empty()) ||
           (!pack.scaling_rules.empty() && !other.scaling_rules.empty()) ||
           (!pack.localization.empty() && !other.localization.empty()) ||
           (!pack.ui_layout.empty() && !other.ui_layout.empty());
}

bool WaitForPack(const OverlayState& ov, std::size_t index, bool enable)
{
    const auto view = ModView(ov, index);
    if (!view.pack)
    {
        return false;
    }
    if (enable && HasConflict(ov, view))
    {
        return true;
    }
    const auto count = ov.cfg.mods.count();
    for (std::size_t i = 0; i < count; ++i)
    {
        if (i == index || !ov.cfg.mods.enabled(i))
        {
            continue;
        }
        const auto other = ModView(ov, i);
        if (enable && other.pack && ReplacesSelection(*view.pack, *other.pack))
        {
            return true;
        }
        if (other.manifest)
        {
            for (const auto& dep : other.manifest->dependencies)
            {
                if (dep.id == view.pack->id &&
                    dep.kind == (enable ? DependencyKind::Incompatible : DependencyKind::Required))
                {
                    return true;
                }
            }
        }
    }
    return false;
}

void SetAllMods(OverlayState& ov, bool enable)
{
    if (!CanManageMods(ov))
    {
        return;
    }
    const auto count = ov.cfg.mods.count();
    std::vector<std::size_t> pending;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (ov.cfg.mods.enabled(i) != enable)
        {
            pending.push_back(i);
        }
    }
    // Visit prerequisites first when enabling, dependents first when disabling.
    const auto apply_ready = [&](std::size_t i)
    {
        if (WaitForPack(ov, i, enable))
        {
            return false;
        }
        const auto row = ModToggle(ov, i);
        if (row.enabled && row.confirm.empty() && row.pack.on != enable)
        {
            row.run();
        }
        return true;
    };
    while (!pending.empty())
    {
        if (std::erase_if(pending, apply_ready) == 0U)
        {
            break;
        }
    }
    std::size_t selected = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        selected += ov.cfg.mods.enabled(i) == enable ? 1U : 0U;
    }
    std::string result =
        std::format("{} of {} packs {}", selected, count, enable ? "enabled" : "disabled");
    if (selected < count)
    {
        result += ". Check individual packs for consent or conflicts.";
    }
    PushToast(ov, std::move(result),
              selected == count ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void AddBulkActions(OverlayState& ov, PageBuilder& builder)
{
    for (const bool enable : {true, false})
    {
        Row row = Action(
            enable ? "Enable All" : "Disable All", [&ov, enable] { SetAllMods(ov, enable); }, {},
            {},
            enable ? "Enable compatible packs. Approve restricted mods individually."
                   : "Turn off all selected packs. Your mod settings are kept.");
        row.id = enable ? "mods.enable_all" : "mods.disable_all";
        builder.Add(std::move(row));
    }
}

} // namespace

void AddInstalledSection(OverlayState& ov, const StoreView& vm, PageBuilder& builder,
                         const std::vector<const ModStoreItem*>& installed_store)
{
    for (std::size_t i = 0; i < vm.mod_index.total; ++i)
    {
        auto row = ModToggle(ov, i);
        if (const auto* pack = ModView(ov, i).pack)
        {
            row.help = OverrideSummary(*pack, row.pack.on) + "\n" + row.help;
        }
        builder.Add(std::move(row));
        AddSettingsLink(ov, builder, ov.cfg.mods.name(i), i);
    }
    for (const auto* item : installed_store)
    {
        if (FindModEntry(vm.mod_index, *item))
        {
            continue;
        }
        Row row = Header(item->name);
        row.id = "mods.pending:" + item->id;
        row.pack = {PackType({}, item->category), item->incompatible
                                                      ? PackStatusLabel::Conflict
                                                      : PackStatusLabel::PendingDiscovery};
        builder.Add(std::move(row));
    }
}

std::string ModKey(const OverlayState& ov, std::size_t index)
{
    const auto* pack = ModView(ov, index).pack;
    return pack ? pack->id : ov.cfg.mods.name(index);
}

PackSwitch DescribeMod(const OverlayState& ov, std::size_t index)
{
    const auto view = ModView(ov, index);
    const auto* pack = view.pack;
    const bool enabled = ov.cfg.mods.enabled && ov.cfg.mods.enabled(index);
    PackSwitch state{PackType(view, pack ? std::string_view(pack->category) : std::string_view{}),
                     enabled ? PackStatusLabel::Active : PackStatusLabel::Disabled, enabled};
    if (HasConflict(ov, view))
    {
        state.status = PackStatusLabel::Conflict;
    }
    else if ((!ov.failed_mods.empty() && ov.failed_mods.contains(ModKey(ov, index))) ||
             (enabled && pack && !pack->scripts.empty() && !view.started))
    {
        state.status = PackStatusLabel::Error;
    }
    else if (pack && pack->session_media && enabled != view.media_mounted)
    {
        state.status = PackStatusLabel::NeedsRestart;
    }
    return state;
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
    AppendModsHeroHeader(builder, vm, installed_store, installed_updates);
    if (vm.mod_index.total > 0U)
    {
        AddBulkActions(ov, builder);
    }
    AddInstalledSection(ov, vm, builder, installed_store);
    AppendUpdateAllRow(ov, builder, installed_updates, "mods.store.update_all");
    if (vm.mod_index.total == 0U && installed_store.empty())
    {
        builder.Empty("No mods installed",
                      "Place .zip packs (legacy .pk4) in the mods folder beside the game.");
    }
    AppendModStoreBrowseRow(builder, ov);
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
        AddPackRows(ov, vm, builder, *item, "store");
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
