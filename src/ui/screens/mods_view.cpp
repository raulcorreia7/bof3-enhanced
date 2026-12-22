#include "base/strings.h"
#include "features/mods/mod_store.h"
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
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

enum class ModCategoryFilter : std::uint8_t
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

enum class StoreActionKind : std::uint8_t
{
    Install,
    Update,
    Reinstall,
    Remove,
};

struct ModStoreViewModel
{
    CatalogSyncFSM catalog_fsm;
    std::map<std::string, ModPackLifecycle> packs;
    ModCategoryFilter filter = ModCategoryFilter::All;
    std::uint64_t ui_revision = 0U;
};

std::map<const OverlayState*, ModStoreViewModel>& StoreViewModels()
{
    static std::map<const OverlayState*, ModStoreViewModel> s_models;
    return s_models;
}

bool IsStoreBusy(const OverlayState& ov) noexcept
{
    return ov.cfg.mod_store_busy && ov.cfg.mod_store_busy();
}

void BeginPendingFromItem(ModPackLifecycle& lc, const ModStoreItem& item)
{
    if (!item.install_pending || lc.State() == ModInstallState::Failed)
    {
        return;
    }
    if (item.update_available)
    {
        (void)lc.BeginUpdate();
        return;
    }
    (void)(item.installed ? lc.BeginReinstall() : lc.BeginInstall());
}

void SyncOverlayCatalogState(const OverlayState& ov, ModStoreViewModel& vm, bool busy)
{
    if (busy || !ov.mod_store_loaded)
    {
        return;
    }
    const CatalogSyncState target =
        ov.mod_store_status.empty() ? CatalogSyncState::Ready : CatalogSyncState::Error;
    const bool status_changed =
        target == CatalogSyncState::Error && vm.catalog_fsm.Error() != ov.mod_store_status;
    if (vm.catalog_fsm.State() != target || status_changed)
    {
        (void)vm.catalog_fsm.TransitionTo(target, ov.mod_store_status);
    }
}

void SyncOverlayPackStates(const OverlayState& ov, ModStoreViewModel& vm)
{
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        ModPackLifecycle& lc = vm.packs[item.id];
        if (!lc.IsBusy())
        {
            lc.SyncObservedInstalled(item.installed);
            BeginPendingFromItem(lc, item);
        }
    }
}

void SyncViewModelFromOverlay(const OverlayState& ov, ModStoreViewModel& vm)
{
    const bool busy = IsStoreBusy(ov);
    const bool fresh_idle = !busy && !ov.mod_store_loaded && ov.mod_store_items.empty() &&
                            ov.mod_store_status.empty() &&
                            vm.catalog_fsm.State() != CatalogSyncState::Refreshing;
    if (fresh_idle)
    {
        if (vm.catalog_fsm.State() != CatalogSyncState::Idle)
        {
            (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Idle);
        }
        vm.packs.clear();
        return;
    }
    SyncOverlayCatalogState(ov, vm, busy);
    SyncOverlayPackStates(ov, vm);
}

ModStoreViewModel& GetViewModel(const OverlayState& ov)
{
    ModStoreViewModel& vm = StoreViewModels()[&ov];
    SyncViewModelFromOverlay(ov, vm);
    return vm;
}

const ModPackLifecycle& LookupPackLifecycle(const ModStoreViewModel& vm, const ModStoreItem& item)
{
    static const ModPackLifecycle s_default_lifecycle{};
    if (const auto it = vm.packs.find(item.id); it != vm.packs.end())
    {
        return it->second;
    }
    return s_default_lifecycle;
}

std::string_view FormatCategoryLabel(std::string_view raw_category)
{
    const std::string lower = core::LowerAscii(raw_category);
    if (lower == "language" || lower == "languages" || lower == "localization" ||
        lower == "translation" || lower == "l10n")
    {
        return "Languages";
    }
    if (lower == "movie" || lower == "media")
    {
        return "Optional Media";
    }
    if (lower == "visual" || lower == "visuals" || lower == "ui" || lower == "hud" ||
        lower == "theme" || lower == "themes" || lower == "texture" || lower == "textures" ||
        lower == "graphics" || lower == "font" || lower == "fonts")
    {
        return "Visuals & UI";
    }
    return "Gameplay";
}

bool MatchesCategoryFilter(const ModStoreItem& item, const ModPackLifecycle& lc,
                           ModCategoryFilter filter)
{
    switch (filter)
    {
    case ModCategoryFilter::All:
        return true;
    case ModCategoryFilter::Installed:
        return item.installed || lc.EffectiveInstalled();
    case ModCategoryFilter::Updates:
        return item.update_available && !item.incompatible;
    case ModCategoryFilter::Gameplay:
        return FormatCategoryLabel(item.category) == "Gameplay";
    case ModCategoryFilter::VisualsUI:
        return FormatCategoryLabel(item.category) == "Visuals & UI" ||
               FormatCategoryLabel(item.category) == "Optional Media";
    case ModCategoryFilter::Languages:
        return FormatCategoryLabel(item.category) == "Languages";
    }
    return true;
}

std::optional<std::size_t> FindInstalledModIndex(const OverlayState& ov, const ModStoreItem& item)
{
    if (!ov.cfg.mod_count)
    {
        return std::nullopt;
    }
    const std::size_t count = ov.cfg.mod_count();
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (ov.cfg.mod_name && ov.cfg.mod_name(i) == item.name)
        {
            return i;
        }
    }
    return std::nullopt;
}

bool IsInstalledPackEnabled(const OverlayState& ov, const ModStoreItem& item)
{
    if (!ov.cfg.mod_enabled)
    {
        return false;
    }
    const auto idx = FindInstalledModIndex(ov, item);
    return idx.has_value() && ov.cfg.mod_enabled(*idx);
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
            return;
        }
    }
}

void RefreshModStoreCatalog(OverlayState& ov)
{
    ModStoreViewModel& vm = GetViewModel(ov);
    if (ov.cfg.mod_store_refresh_async)
    {
        if (IsStoreBusy(ov) || vm.catalog_fsm.Busy())
        {
            PushToast(ov, "Mod store is busy; wait for the current job", ActiveTheme(ov).accent);
            return;
        }
        if (!vm.catalog_fsm.TransitionTo(CatalogSyncState::Refreshing) ||
            !ov.cfg.mod_store_refresh_async())
        {
            (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Error,
                                              "Could not start catalog refresh");
            ++vm.ui_revision;
            PushToast(ov, "Could not start catalog refresh", ActiveTheme(ov).danger);
            return;
        }
        ++vm.ui_revision;
        ov.mod_store_status.clear();
        PushToast(ov, "Refreshing mod catalogs in background...", ActiveTheme(ov).accent);
        return;
    }
    if (!ov.cfg.mod_store_refresh)
    {
        return;
    }
    (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Refreshing);
    ov.mod_store_items.clear();
    ov.mod_store_status = ov.cfg.mod_store_refresh(ov.mod_store_items);
    ov.mod_store_loaded = true;
    if (!ov.mod_store_status.empty())
    {
        (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Error, ov.mod_store_status);
        ++vm.ui_revision;
        PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
        return;
    }
    (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Ready);
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        vm.packs[item.id].SyncObservedInstalled(item.installed);
    }
    ++vm.ui_revision;
    PushToast(ov, std::format("Loaded {} pack(s)", ov.mod_store_items.size()),
              ActiveTheme(ov).accent);
}

bool BeginPackAction(ModPackLifecycle& lc, StoreActionKind kind)
{
    switch (kind)
    {
    case StoreActionKind::Install:
        return lc.BeginInstall();
    case StoreActionKind::Update:
        return lc.BeginUpdate();
    case StoreActionKind::Reinstall:
        return lc.BeginReinstall();
    case StoreActionKind::Remove:
        return lc.BeginRemove();
    }
    return false;
}

StoreActionKind ResolvePrimaryActionKind(const ModStoreItem& item, const ModPackLifecycle& lc)
{
    if (item.update_available)
    {
        return StoreActionKind::Update;
    }
    return (item.installed || lc.EffectiveInstalled()) ? StoreActionKind::Reinstall
                                                       : StoreActionKind::Install;
}

std::string FormatSyncActionToast(std::string_view id, bool is_remove, bool ok,
                                  std::string_view msg)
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

void ApplyAsyncStoreAction(OverlayState& ov, ModStoreViewModel& vm, ModPackLifecycle& lc,
                           const std::string& id, StoreActionKind kind)
{
    if (!BeginPackAction(lc, kind))
    {
        PushToast(ov, std::format("Cannot start action for {} right now", id),
                  ActiveTheme(ov).danger);
        return;
    }
    if (!ov.cfg.mod_store_install_async(id))
    {
        (void)lc.CompleteFailure(std::format("{} is not available in the loaded catalog", id));
        (void)lc.RestorePriorState();
        ++vm.ui_revision;
        PushToast(ov, std::format("{} is not in the loaded catalog", id), ActiveTheme(ov).danger);
        return;
    }
    MarkStoreInstallPending(ov, id, true);
    ++vm.ui_revision;
    PushToast(ov, std::format("{} {} in background...", ModInstallStateName(lc.State()), id),
              ActiveTheme(ov).accent);
}

void ApplySyncStoreAction(OverlayState& ov, ModStoreViewModel& vm, ModPackLifecycle& lc,
                          const std::string& id, StoreActionKind kind)
{
    const bool is_remove = kind == StoreActionKind::Remove;
    const auto& action = is_remove ? ov.cfg.mod_store_remove : ov.cfg.mod_store_install;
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
        (void)lc.CompleteSuccess();
        MarkStoreItemState(ov, id, !is_remove);
    }
    else
    {
        (void)lc.CompleteFailure(msg);
        MarkStoreInstallPending(ov, id, false);
    }
    ++vm.ui_revision;
    PushToast(ov, FormatSyncActionToast(id, is_remove, ok, msg),
              ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void ApplyStoreAction(OverlayState& ov, const std::string& id, StoreActionKind kind)
{
    ModStoreViewModel& vm = GetViewModel(ov);
    ModPackLifecycle& lc = vm.packs[id];
    if (lc.IsBusy())
    {
        PushToast(ov, std::format("{} is already busy ({})", id, ModInstallStateName(lc.State())),
                  ActiveTheme(ov).accent);
        return;
    }
    if (kind != StoreActionKind::Remove && ov.cfg.mod_store_install_async)
    {
        ApplyAsyncStoreAction(ov, vm, lc, id, kind);
        return;
    }
    ApplySyncStoreAction(ov, vm, lc, id, kind);
}

std::vector<std::string> UpdatableStoreIds(const OverlayState& ov, const ModStoreViewModel& vm)
{
    std::vector<std::string> ids;
    for (const ModStoreItem& entry : ov.mod_store_items)
    {
        if (entry.update_available && !entry.incompatible &&
            !LookupPackLifecycle(vm, entry).IsBusy())
        {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

void QueueStoreUpdates(OverlayState& ov, ModStoreViewModel& vm, const std::vector<std::string>& ids)
{
    std::size_t queued = 0U;
    for (const std::string& id : ids)
    {
        ModPackLifecycle& lc = vm.packs[id];
        if (!lc.BeginUpdate())
        {
            continue;
        }
        if (ov.cfg.mod_store_install_async(id))
        {
            MarkStoreInstallPending(ov, id, true);
            ++queued;
        }
        else
        {
            (void)lc.CompleteFailure(std::format("Failed to queue update for {}", id));
            (void)lc.RestorePriorState();
        }
    }
    ++vm.ui_revision;
    const std::string summary = std::format("Queued {} pack update(s) in background", queued);
    PushToast(ov, summary, queued == ids.size() ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void InstallStoreUpdatesSync(OverlayState& ov, ModStoreViewModel& vm,
                             const std::vector<std::string>& ids)
{
    std::size_t updated = 0U;
    std::size_t failed = 0U;
    for (const std::string& id : ids)
    {
        ModPackLifecycle& lc = vm.packs[id];
        if (!lc.BeginUpdate())
        {
            continue;
        }
        const auto [ok, msg] = ov.cfg.mod_store_install(id);
        if (ok)
        {
            (void)lc.CompleteSuccess();
            ++updated;
            MarkStoreItemState(ov, id, true);
        }
        else
        {
            (void)lc.CompleteFailure(msg);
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
    ModStoreViewModel& vm = GetViewModel(ov);
    const std::vector<std::string> ids = UpdatableStoreIds(ov, vm);
    if (ids.empty())
    {
        return;
    }
    if (ov.cfg.mod_store_install_async)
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

std::string FormatStoreHelp(const ModStoreItem& item, const ModPackLifecycle& lc)
{
    if (lc.State() == ModInstallState::Failed && !lc.LastError().empty())
    {
        return std::format("Last error: {}. Select to retry.", lc.LastError());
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
        help += " - optional download, not bundled; restart to play";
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

std::pair<::ui::Tone, std::string> ResolveLiveStatusBadge(const OverlayState& ov,
                                                          const ModStoreItem& item,
                                                          const ModPackLifecycle& lc,
                                                          ::ui::ViewState view_state)
{
    switch (lc.State())
    {
    case ModInstallState::Failed:
        return {::ui::Tone::Error, "Error"};
    case ModInstallState::Installing:
        return {::ui::Tone::Info, "Installing..."};
    case ModInstallState::Updating:
        return {::ui::Tone::Info, "Updating..."};
    case ModInstallState::Reinstalling:
        return {::ui::Tone::Info, "Reinstalling..."};
    case ModInstallState::Removing:
        return {::ui::Tone::Warning, "Removing..."};
    case ModInstallState::Installed:
    case ModInstallState::NotInstalled:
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
    if (item.installed || lc.EffectiveInstalled())
    {
        if (IsInstalledPackEnabled(ov, item))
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

std::string StoreActionVerb(const ModStoreItem& item, const ModPackLifecycle& lc)
{
    if (lc.IsBusy())
    {
        return std::string(ModInstallStateName(lc.State()));
    }
    if (lc.State() == ModInstallState::Failed)
    {
        return "Retry";
    }
    if (item.update_available)
    {
        return "Update";
    }
    return (item.installed || lc.EffectiveInstalled()) ? "Reinstall" : "Install";
}

void ToggleMatchedInstalledMod(OverlayState& ov, ModStoreViewModel& vm, std::size_t mod_index,
                               const std::string& name)
{
    if (!ov.cfg.toggle_mod)
    {
        return;
    }
    if (ov.cfg.mod_needs_consent && ov.cfg.mod_needs_consent(mod_index) && ov.cfg.consent_mod)
    {
        (void)ov.cfg.consent_mod(mod_index);
    }
    const bool ok = ov.cfg.toggle_mod(mod_index);
    ++vm.ui_revision;
    if (!ok)
    {
        PushToast(ov, std::format("Could not toggle {}", name), ActiveTheme(ov).danger);
        return;
    }
    const bool enabled = ov.cfg.mod_enabled && ov.cfg.mod_enabled(mod_index);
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

void AppendModToggleRow(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder,
                        const ModStoreItem& item, std::size_t mod_idx, std::string_view id_prefix)
{
    const bool enabled = ov.cfg.mod_enabled && ov.cfg.mod_enabled(mod_idx);
    const std::string name = item.name;
    ui::Row toggle = ui::Action(
        std::format("  {} {}", enabled ? "Disable" : "Enable", name),
        [&ov, &vm, mod_idx, name] { ToggleMatchedInstalledMod(ov, vm, mod_idx, name); },
        [enabled] { return std::string(enabled ? "Enabled" : "Disabled"); }, {},
        enabled ? "Turn this installed pack off." : "Turn this installed pack on.",
        EnabledBadgeLabel(item, enabled));
    toggle.id = std::format("{}.toggle:{}", id_prefix, item.id);
    builder.Add(std::move(toggle));
}

void AppendModConfigureLink(const OverlayState& ov, ui::PageBuilder& builder,
                            const ModStoreItem& item, std::size_t mod_idx)
{
    if (!ov.cfg.mod_info)
    {
        return;
    }
    const auto* info = ov.cfg.mod_info(mod_idx);
    if (info == nullptr || info->settings.empty())
    {
        return;
    }
    builder.Link(
        std::format("  Configure {}", item.name), std::format("mod.{}", mod_idx),
        [] { return std::string("Settings"); }, "Open this mod's settings and options.");
}

void AppendUninstallRow(OverlayState& ov, ui::PageBuilder& builder, const ModStoreItem& item,
                        const ModPackLifecycle& lc, std::string_view id_prefix)
{
    if (!ov.cfg.mod_store_remove || lc.IsBusy())
    {
        return;
    }
    const std::string id = item.id;
    ui::Row remove = ui::Action(
        std::format("  Uninstall {}", item.name),
        [&ov, id] { ApplyStoreAction(ov, id, StoreActionKind::Remove); }, {},
        std::format("Uninstall {}.pk4 from the mods folder?", id),
        "Delete the downloaded .pk4 file from the mods folder.");
    remove.id = std::format("{}.remove:{}", id_prefix, id);
    builder.Add(std::move(remove));
}

void AppendInstalledPackExtras(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder,
                               const ModStoreItem& item, const ModPackLifecycle& lc,
                               std::string_view id_prefix)
{
    if (const auto mod_idx = FindInstalledModIndex(ov, item))
    {
        AppendModToggleRow(ov, vm, builder, item, *mod_idx, id_prefix);
        AppendModConfigureLink(ov, builder, item, *mod_idx);
    }
    AppendUninstallRow(ov, builder, item, lc, id_prefix);
}

void AppendPackControls(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder,
                        const ModStoreItem& item, std::string_view id_prefix,
                        bool include_installed_extras)
{
    const ModPackLifecycle& lc = LookupPackLifecycle(vm, item);
    const std::string id = item.id;
    const std::string name = item.name;
    const std::string help = FormatStoreHelp(item, lc);
    const auto [tone, badge_label] = ResolveLiveStatusBadge(ov, item, lc, ResolveModStoreState(ov));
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
    const std::string verb = StoreActionVerb(item, lc);
    const StoreActionKind kind = ResolvePrimaryActionKind(item, lc);
    std::string confirm;
    if (!lc.IsBusy())
    {
        confirm = std::format(
            "{} {} from catalog? The download is verified against its SHA-256 digest.", verb, name);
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
            ApplyStoreAction(ov, id, kind);
        },
        [label = verb] { return label; }, confirm, help, badge_label);
    row.id = std::format("{}.install:{}", id_prefix, id);
    builder.Add(std::move(row));
    if (include_installed_extras && (item.installed || lc.EffectiveInstalled()))
    {
        AppendInstalledPackExtras(ov, vm, builder, item, lc, id_prefix);
    }
}

void ReapplyBusyMarkers(OverlayState& ov, const ModStoreViewModel& vm)
{
    for (ModStoreItem& item : ov.mod_store_items)
    {
        if (LookupPackLifecycle(vm, item).IsBusy())
        {
            item.install_pending = true;
        }
    }
}

void ApplyCatalogUpdate(OverlayState& ov, ModStoreUpdate& update)
{
    ModStoreViewModel& vm = GetViewModel(ov);
    const bool notify = ov.mode != OverlayMode::Hidden;
    ov.mod_store_loaded = true;
    if (!update.ok)
    {
        ov.mod_store_status =
            update.message.empty() ? "Catalog refresh failed" : std::move(update.message);
        (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Error, ov.mod_store_status);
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
        vm.packs[item.id].SyncObservedInstalled(item.installed);
    }
    ReapplyBusyMarkers(ov, vm);
    ov.mod_store_status.clear();
    (void)vm.catalog_fsm.TransitionTo(CatalogSyncState::Ready);
    ++vm.ui_revision;
    if (!notify)
    {
        return;
    }
    if (!update.message.empty())
    {
        PushToast(ov, update.message, ActiveTheme(ov).danger);
    }
    else
    {
        PushToast(ov, std::format("Loaded {} pack(s)", ov.mod_store_items.size()),
                  ActiveTheme(ov).accent);
    }
}

std::string FormatInstallUpdateMessage(const ModStoreUpdate& update)
{
    if (!update.message.empty())
    {
        return update.message;
    }
    return update.ok ? std::format("Installed {}", update.id)
                     : std::format("Failed to install {}", update.id);
}

void UpdatePackLifecycleFromResult(ModPackLifecycle& lc, bool ok, const std::string& message)
{
    if (ok)
    {
        if (!lc.CompleteSuccess())
        {
            (void)lc.TransitionTo(ModInstallState::Installed);
        }
        return;
    }
    if (!lc.CompleteFailure(message))
    {
        (void)lc.RollbackToFailed(lc.PriorStableState(), message);
    }
}

void ReconcileInstalledItems(OverlayState& ov, ModStoreViewModel& vm, ModStoreUpdate& update)
{
    if (!update.items.empty())
    {
        ov.mod_store_items = std::move(update.items);
        for (const ModStoreItem& item : ov.mod_store_items)
        {
            vm.packs[item.id].SyncObservedInstalled(item.installed);
        }
        ReapplyBusyMarkers(ov, vm);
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
    ModStoreViewModel& vm = GetViewModel(ov);
    const std::string message = FormatInstallUpdateMessage(update);
    UpdatePackLifecycleFromResult(vm.packs[update.id], update.ok, message);
    ReconcileInstalledItems(ov, vm, update);
    ++vm.ui_revision;
    PushToast(ov, message, update.ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

} // namespace

void PollModStore(OverlayState& ov)
{
    if (!ov.cfg.mod_store_poll)
    {
        return;
    }
    for (ModStoreUpdate& update : ov.cfg.mod_store_poll())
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
    return !AssistsLocked(ov) && ov.cfg.mod_count && ov.cfg.mod_name && ov.cfg.mod_enabled &&
           ov.cfg.toggle_mod;
}

namespace
{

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
        ui::Row hint = ui::Header(state == ::ui::ViewState::Loading ? "Fetching catalog..."
                                                                    : "Offline until requested");
        hint.help = "Select Refresh Catalog to fetch official and custom packs.";
        hint.badges.push_back(state_badge);
        hint.id = "store.hint";
        builder.Add(std::move(hint));
        return true;
    }
    if (state == ::ui::ViewState::Error)
    {
        ui::Row err = ui::Header(ov.mod_store_status);
        err.help = "Check your connection and try Refresh Catalog again.";
        err.badges.push_back(state_badge);
        err.id = "store.error";
        builder.Add(std::move(err));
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

void AppendCategoryFilterRow(ModStoreViewModel& vm, ui::PageBuilder& builder)
{
    ui::Row filter_row;
    filter_row.kind = ui::Row::Kind::Value;
    filter_row.id = "store.filter";
    filter_row.label = "Category";
    filter_row.help = "Filter packs by install status, updates, gameplay, visuals, or language.";
    filter_row.min = 0;
    filter_row.max = static_cast<int>(kCategoryFilterLabels.size()) - 1;
    filter_row.step = 1;
    for (const std::string_view label : kCategoryFilterLabels)
    {
        filter_row.options.emplace_back(label);
    }
    filter_row.get = [&vm] { return static_cast<int>(vm.filter); };
    filter_row.set = [&vm](int next)
    {
        const int max_idx = static_cast<int>(kCategoryFilterLabels.size()) - 1;
        int clamped = next;
        if (next < 0)
        {
            clamped = max_idx;
        }
        else if (next > max_idx)
        {
            clamped = 0;
        }
        vm.filter = static_cast<ModCategoryFilter>(clamped);
        ++vm.ui_revision;
    };
    builder.Add(std::move(filter_row));
}

void AppendUpdateAllRow(OverlayState& ov, ui::PageBuilder& builder, std::size_t update_count,
                        std::string_view id)
{
    if (update_count == 0U || (!ov.cfg.mod_store_install && !ov.cfg.mod_store_install_async))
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
constexpr float kModHeaderGapPx = 6.0F;
constexpr float kModBannerAspect = 3.0F;
constexpr float kModThumbAspect = 1.5F;
constexpr float kModThumbMaxW = 180.0F;
constexpr float kModThumbMaxH = 120.0F;

std::pair<::ui::Tone, std::string> ResolveModItemBadge(const ModStoreItem& item,
                                                       ::ui::ViewState state)
{
    if (item.incompatible)
    {
        return {::ui::Tone::Error, "Incompatible"};
    }
    if (item.install_pending)
    {
        return {::ui::Tone::Info, "Installing..."};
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
    const std::string_view category = FormatCategoryLabel(item.category);
    subtitle += subtitle.empty() ? std::string(category) : std::format(" / {}", category);
    if (const std::string size = FormatStoreBytes(item.bytes); !size.empty())
    {
        subtitle += " / " + size;
    }
    return subtitle;
}
} // namespace

::ui::UINode BuildModDetailCardNode(const ModStoreItem& item, ::ui::ViewState state)
{
    auto [tone, status_label] = ResolveModItemBadge(item, state);
    ::ui::UINode header = ::ui::HStack(
        {::ui::Badge(std::move(status_label), tone).ID("mod.status_badge")}, kModHeaderGapPx);
    if (!item.badge.empty() && item.badge != "Default On")
    {
        header.Add(::ui::Badge(item.badge, ::ui::Tone::Accent).ID("mod.tag_badge"));
    }
    if (!item.incompatible)
    {
        header.Add(::ui::Badge("SHA-256 Verified", ::ui::Tone::Success).ID("mod.verified_badge"));
    }
    std::vector<::ui::UINode> body;
    if (!item.banner_sprite.empty())
    {
        body.push_back(::ui::Image(item.banner_sprite, ::ui::ImageFit::Cover, kModBannerAspect)
                           .ID("mod.banner"));
    }
    else if (!item.thumbnail_sprite.empty())
    {
        body.push_back(::ui::Image(item.thumbnail_sprite, ::ui::ImageFit::Contain, kModThumbAspect)
                           .MaxSize(kModThumbMaxW, kModThumbMaxH)
                           .ID("mod.thumbnail"));
    }
    body.push_back(std::move(header));
    const std::string md = item.description.empty()
                               ? std::string("Verified **PK4** pack ready for installation.")
                               : item.description;
    body.push_back(::ui::Markdown(md).ID("mod.description"));
    return ::ui::Card(item.name, FormatModCardSubtitle(item), std::move(body), tone)
        .Elevated(true)
        .ID("mod.detail_card");
}

void DrawModDetailCard(const ui::Canvas& c, const ui::Rect& bounds, const ModStoreItem& item,
                       ::ui::ViewState state, const ui::UITheme& ui_theme,
                       const ::ui::UITextureBank* textures, ::ui::MarkdownLayoutCache* md_cache)
{
    const ::ui::UINode card = BuildModDetailCardNode(item, state);
    ::ui::MarkdownLayoutCache local_cache;
    ::ui::MarkdownLayoutCache* cache = md_cache != nullptr ? md_cache : &local_cache;
    const ::ui::LayoutContext ctx{
        .canvas = &c,
        .theme = &ui_theme,
        .store = nullptr,
        .md_cache = cache,
        .base_font_px = 14.0F * c.Frame().scale,
        .scale = c.Frame().scale,
    };
    const ::ui::LayoutResult layout = ::ui::ComputeLayout(card, bounds, ctx);
    ::ui::RenderUITree(c, card, layout, ui_theme, textures, nullptr, cache);
}

std::function<std::string()> BuildBrowseSummaryValue(const OverlayState& ov)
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

void AppendModStoreBrowseRow(ui::PageBuilder& builder, const OverlayState& ov)
{
    const bool available = (ov.cfg.mod_store_refresh || ov.cfg.mod_store_refresh_async) &&
                           (ov.cfg.mod_store_install || ov.cfg.mod_store_install_async);
    if (!available)
    {
        return;
    }
    builder.Link("Browse Mods (catalogs and custom sources)", "system.mod_store",
                 BuildBrowseSummaryValue(ov),
                 "Download and verify official packs from GitHub and custom sources.");
}

std::vector<const ModStoreItem*> CollectInstalledStorePacks(const OverlayState& ov,
                                                            const ModStoreViewModel& vm,
                                                            std::size_t& update_count)
{
    std::vector<const ModStoreItem*> installed_store;
    update_count = 0U;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        const ModPackLifecycle& lc = LookupPackLifecycle(vm, item);
        if (!item.installed && !lc.EffectiveInstalled())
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

void AppendInstalledStoreSection(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder,
                                 const std::vector<const ModStoreItem*>& installed_store,
                                 std::size_t update_count)
{
    if (installed_store.empty())
    {
        return;
    }
    builder.Header("Installed Store Packs", "group:installed_store_packs");
    AppendUpdateAllRow(ov, builder, update_count, "mods.store.update_all");
    for (const ModStoreItem* item : installed_store)
    {
        AppendPackControls(ov, vm, builder, *item, "mods.store", true);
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
    ModStoreViewModel& vm = GetViewModel(ov);
    AppendModStoreBrowseRow(builder, ov);
    std::size_t installed_updates = 0U;
    const auto installed_store = CollectInstalledStorePacks(ov, vm, installed_updates);
    AppendInstalledStoreSection(ov, vm, builder, installed_store, installed_updates);
    if (ov.cfg.mod_count() == 0U && installed_store.empty())
    {
        builder.Empty("No mods installed",
                      "Place .pk4 files in the mods folder next to the executable, then restart.");
    }
}

namespace
{
void AppendPackGroupSection(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder,
                            std::string title, std::string group_id,
                            const std::vector<const ModStoreItem*>& items)
{
    if (items.empty())
    {
        return;
    }
    builder.Header(std::move(title), std::move(group_id));
    for (const ModStoreItem* item : items)
    {
        AppendPackControls(ov, vm, builder, *item, "store", true);
    }
}

void AppendStorePackGroups(OverlayState& ov, ModStoreViewModel& vm, ui::PageBuilder& builder)
{
    std::vector<const ModStoreItem*> standard_packs;
    std::vector<const ModStoreItem*> optional_media;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (!MatchesCategoryFilter(item, LookupPackLifecycle(vm, item), vm.filter))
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
    AppendPackGroupSection(ov, vm, builder, "Available Packs", "group:available_packs",
                           standard_packs);
    AppendPackGroupSection(ov, vm, builder, "Optional Media & 60fps Opening",
                           "group:optional_media", optional_media);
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
    ModStoreViewModel& vm = GetViewModel(ov);
    if (AppendModStoreStatus(ov, builder))
    {
        return;
    }
    AppendCategoryFilterRow(vm, builder);
    std::size_t update_count = 0U;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (item.update_available && !item.incompatible)
        {
            ++update_count;
        }
    }
    AppendUpdateAllRow(ov, builder, update_count, "store.update_all");
    AppendStorePackGroups(ov, vm, builder);
}

} // namespace ui::detail
