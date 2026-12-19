#include "engine/settings/options.h"
#include "features/mods/v1/manifest.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

constexpr int kModContributionOrderBase = 1000;
constexpr int kModRootPageOrderBase = 100;
constexpr int kModChildPageOrderBase = 200;

void SetModEnabled(OverlayState& ov, std::size_t index, bool enabled)
{
    if (!CanManageMods(ov) || index >= ov.cfg.mod_count() || ov.cfg.mod_enabled(index) == enabled)
    {
        return;
    }
    const std::string name = ov.cfg.mod_name(index);
    if (!ov.cfg.toggle_mod(index))
    {
        PushToast(ov, std::format("Could not {} {}", enabled ? "enable" : "disable", name),
                  theme::kDanger);
        return;
    }
    ApplyOverlayRuntimeSettings(ov);
}

ui::Row ModSettingRow(OverlayState& ov, std::size_t index, std::size_t setting,
                      const modding::v1::Setting& spec)
{
    auto get = [&ov, index, setting] { return ov.cfg.mod_setting(index, setting); };
    auto set = [&ov, index, setting](int value)
    { (void)ov.cfg.set_mod_setting(index, setting, value); };
    std::string label = spec.label;
    if (spec.type == modding::v1::SettingType::Int)
    {
        return ui::Slider(std::move(label), spec.min, spec.max, spec.step, spec.unit, get, set,
                          spec.help);
    }
    auto options = std::vector<std::string>{"Off", "On"};
    const bool is_choice = spec.type == modding::v1::SettingType::Choice;
    if (is_choice)
    {
        options = spec.labels.empty() ? spec.choices : spec.labels;
    }
    ui::Row row = ui::Choice(std::move(label), std::move(options), get, set, spec.help);
    row.toggle = !is_choice;
    return row;
}

void AddModToggle(OverlayState& ov, std::size_t i, ui::PageBuilder& builder,
                  const modding::v1::Manifest* info)
{
    std::string help =
        ov.cfg.mod_help ? ov.cfg.mod_help(i) : std::string("Changes take effect immediately.");
    const std::string badge = info && !info->internals.empty() ? "Game internals" : "";
    const bool consent = ov.cfg.mod_needs_consent && ov.cfg.mod_needs_consent(i);
    if (!ov.cfg.mod_enabled(i) && consent)
    {
        ui::Row row = ui::Action(
            ov.cfg.mod_name(i),
            [&ov, i]
            {
                if (ov.cfg.consent_mod(i))
                {
                    SetModEnabled(ov, i, true);
                }
            },
            [] { return std::string("Disabled"); },
            std::format("{} uses Game internals: it reads and changes the game's internal data and "
                        "functions. This access is unstable, may break when the game updates, and "
                        "can break the game or your save. Enable only mods you trust.",
                        ov.cfg.mod_name(i)),
            std::move(help), badge);
        row.id = std::format("mod.toggle.{}", i);
        builder.Add(std::move(row));
        return;
    }
    ui::Row row = ui::Action(
        ov.cfg.mod_name(i), [&ov, i] { SetModEnabled(ov, i, !ov.cfg.mod_enabled(i)); }, [&ov, i]
        { return ov.cfg.mod_enabled(i) ? "Enabled" : "Disabled"; }, {}, std::move(help), badge);
    row.id = std::format("mod.toggle.{}", i);
    builder.Add(std::move(row));
}

void AddWidget(OverlayState& ov, ui::PageBuilder& builder, std::size_t i, std::size_t s,
               const modding::v1::Setting& spec)
{
    using Type = modding::v1::SettingType;
    const auto test = [&](const auto& condition)
    { return !condition || ov.cfg.mod_setting(i, condition->index) == condition->value; };
    if (!test(spec.visible_when))
    {
        return;
    }
    if (!test(spec.enabled_when))
    {
        ui::Row row = ui::Header(spec.label + " (disabled)");
        row.id = std::format("mod.setting.{}.{}.disabled", i, s);
        builder.Add(std::move(row));
        return;
    }
    if (spec.type == Type::Section)
    {
        builder.Header(spec.label, std::format("mod.section.{}.{}", i, s));
        return;
    }
    if (spec.type == Type::Page)
    {
        builder.Link(spec.label, std::format("mod.{}.page.{}", i, spec.key), {}, spec.help);
        return;
    }
    if (spec.type == Type::Action)
    {
        ui::Row row = ui::Action(
            spec.label,
            [&ov, i, s]
            {
                if (ov.cfg.mod_action)
                {
                    ov.cfg.mod_action(i, s);
                }
            },
            {}, {}, spec.help);
        row.id = std::format("mod.setting.{}.{}", i, s);
        builder.Add(std::move(row));
        return;
    }
    ui::Row row = ModSettingRow(ov, i, s, spec);
    row.id = std::format("mod.setting.{}.{}", i, s);
    builder.Add(std::move(row));
}

void BuildModPage(OverlayState& ov, ui::PageBuilder& builder, std::size_t i, const std::string& key)
{
    if (i >= ov.cfg.mod_count())
    {
        return;
    }
    const auto* info = ov.cfg.mod_info ? ov.cfg.mod_info(i) : nullptr;
    if (key.empty())
    {
        AddModToggle(ov, i, builder, info);
    }
    if (!info || !ov.cfg.mod_enabled(i))
    {
        return;
    }
    for (std::size_t s = 0; s < info->settings.size(); ++s)
    {
        const auto& spec = info->settings[s];
        if (spec.parent == key)
        {
            AddWidget(ov, builder, i, s, spec);
        }
    }
    if (key.empty() && ov.cfg.reset_mod_settings)
    {
        ui::Row row = ui::Action(
            "Reset to defaults", [&ov, i] { ov.cfg.reset_mod_settings(i); }, {},
            "Reset all settings for " + ov.cfg.mod_name(i) + "?");
        row.id = std::format("mod.reset.{}", i);
        builder.Add(std::move(row));
    }
}

void RefreshModStoreCatalog(OverlayState& ov)
{
    if (ov.cfg.mod_store_refresh_async)
    {
        if (ov.cfg.mod_store_busy && ov.cfg.mod_store_busy())
        {
            PushToast(ov, "Mod store is busy; wait for the current job", ActiveTheme(ov).accent);
            return;
        }
        if (!ov.cfg.mod_store_refresh_async())
        {
            PushToast(ov, "Could not start catalog refresh", ActiveTheme(ov).danger);
            return;
        }
        ov.mod_store_status.clear();
        PushToast(ov, "Refreshing mod catalogs in background...", ActiveTheme(ov).accent);
        return;
    }
    if (!ov.cfg.mod_store_refresh)
    {
        return;
    }
    ov.mod_store_items.clear();
    ov.mod_store_status = ov.cfg.mod_store_refresh(ov.mod_store_items);
    ov.mod_store_loaded = true;
    if (!ov.mod_store_status.empty())
    {
        PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
    }
    else
    {
        PushToast(ov, std::format("Loaded {} pack(s)", ov.mod_store_items.size()),
                  ActiveTheme(ov).accent);
    }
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
        if (install || !entry.incompatible)
        {
            entry.badge.clear();
        }
    }
}

void ApplyStoreAction(OverlayState& ov, const std::string& id, bool install)
{
    if (install && ov.cfg.mod_store_install_async)
    {
        if (!ov.cfg.mod_store_install_async(id))
        {
            PushToast(ov, std::format("{} is not in the loaded catalog", id),
                      ActiveTheme(ov).danger);
            return;
        }
        PushToast(ov, std::format("Downloading {} in background...", id), ActiveTheme(ov).accent);
        return;
    }
    const auto& action = install ? ov.cfg.mod_store_install : ov.cfg.mod_store_remove;
    if (!action)
    {
        return;
    }
    const auto [ok, msg] = action(id);
    PushToast(ov, msg, ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
    if (ok)
    {
        MarkStoreItemState(ov, id, install);
    }
}

std::vector<std::string> UpdatableStoreIds(const OverlayState& ov)
{
    std::vector<std::string> ids;
    for (const ModStoreItem& entry : ov.mod_store_items)
    {
        if (entry.update_available && !entry.incompatible)
        {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

void QueueStoreUpdates(OverlayState& ov, const std::vector<std::string>& ids)
{
    std::size_t queued = 0U;
    for (const std::string& id : ids)
    {
        if (ov.cfg.mod_store_install_async(id))
        {
            ++queued;
        }
    }
    const std::string summary = std::format("Queued {} pack update(s) in background", queued);
    PushToast(ov, summary, queued == ids.size() ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void InstallStoreUpdatesSync(OverlayState& ov, const std::vector<std::string>& ids)
{
    std::size_t updated = 0U;
    std::size_t failed = 0U;
    for (const std::string& id : ids)
    {
        if (ov.cfg.mod_store_install(id).first)
        {
            ++updated;
            MarkStoreItemState(ov, id, true);
        }
        else
        {
            ++failed;
        }
    }
    const std::string summary = failed == 0U
                                    ? std::format("Updated {} pack(s)", updated)
                                    : std::format("Updated {} pack(s), {} failed", updated, failed);
    PushToast(ov, summary, failed == 0U ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
}

void UpdateAllStoreItems(OverlayState& ov)
{
    const std::vector<std::string> ids = UpdatableStoreIds(ov);
    if (ov.cfg.mod_store_install_async)
    {
        QueueStoreUpdates(ov, ids);
        return;
    }
    InstallStoreUpdatesSync(ov, ids);
}

std::string FormatStoreHelp(const ModStoreItem& item)
{
    std::string help =
        item.description.empty() ? std::string("Verified official PK4 pack.") : item.description;
    if (!item.version.empty())
    {
        help += item.installed && !item.installed_version.empty() &&
                        item.installed_version != item.version
                    ? std::format(" (v{} -> v{})", item.installed_version, item.version)
                    : std::format(" (v{})", item.version);
    }
    if (item.incompatible && !item.incompatible_reason.empty())
    {
        help += " — " + item.incompatible_reason;
    }
    return help;
}

void AppendStoreItem(OverlayState& ov, ui::PageBuilder& builder, const ModStoreItem& item)
{
    const std::string id = item.id;
    const std::string name = item.name;
    const bool installed = item.installed;
    const bool update = item.update_available;
    const std::string help = FormatStoreHelp(item);
    if (item.incompatible)
    {
        const std::string reason = item.incompatible_reason.empty()
                                       ? std::string("Incompatible pack")
                                       : item.incompatible_reason;
        ui::Row row = ui::Action(
            name, [&ov, reason] { PushToast(ov, reason, ActiveTheme(ov).danger); },
            [] { return std::string("Unavailable"); }, {}, help,
            item.badge.empty() ? std::string("Incompatible") : item.badge);
        row.id = "store.item:" + id;
        builder.Add(std::move(row));
        return;
    }
    const std::string_view verb_label = installed ? "Reinstall" : "Install";
    std::string verb(update ? "Update" : verb_label);
    const std::string confirm = std::format(
        "{} {} from GitHub? The download is verified against its SHA-256 digest.", verb, name);
    ui::Row row = ui::Action(
        name, [&ov, id] { ApplyStoreAction(ov, id, true); },
        [label = std::move(verb)] { return label; }, confirm, help, item.badge);
    row.id = "store.install:" + id;
    builder.Add(std::move(row));
    if (installed && ov.cfg.mod_store_remove)
    {
        ui::Row remove = ui::Action(
            std::format("Remove {}", name), [&ov, id] { ApplyStoreAction(ov, id, false); }, {},
            std::format("Remove {}.pk4 from the mods folder?", id),
            "Delete the downloaded .pk4 file from the mods folder.");
        remove.id = "store.remove:" + id;
        builder.Add(std::move(remove));
    }
}

void AppendNativeModsPermissionRow(OverlayState& ov, ui::PageBuilder& builder)
{
    if (ov.cfg.settings == nullptr || AssistsLocked(ov))
    {
        return;
    }
    Settings& st = *ov.cfg.settings;
    builder.Header("Mod Security", "group:mod_security");
    if (!st.allow_native_mods)
    {
        ui::Row row = ui::Action(
            "Allow Native Code Mods",
            [&ov, &st]
            {
                st.allow_native_mods = true;
                SaveCurrentSettings(ov);
                PushToast(ov, "Native code mods allowed", ActiveTheme(ov).accent);
            },
            [] { return std::string("Disabled"); },
            "Allow mods containing native code (.so/.dll) to run? Native code mods run with full "
            "system access and are not sandboxed. Enable only if you trust every installed mod.",
            "Allow native C/C++ mod plugins to load without passing a command-line flag.",
            "Caution");
        row.id = "mods.native_code";
        builder.Add(std::move(row));
        return;
    }
    ui::Row row = ui::Action(
        "Allow Native Code Mods",
        [&ov, &st]
        {
            st.allow_native_mods = false;
            SaveCurrentSettings(ov);
            PushToast(ov, "Native code mods disabled", ActiveTheme(ov).accent);
        },
        [] { return std::string("Enabled"); }, {},
        "Disable loading of unsandboxed native code (.so/.dll) mod plugins.", "Caution");
    row.id = "mods.native_code";
    builder.Add(std::move(row));
}

void ApplyCatalogUpdate(OverlayState& ov, ModStoreUpdate& update)
{
    ov.mod_store_loaded = true;
    if (!update.ok)
    {
        ov.mod_store_status =
            update.message.empty() ? "Catalog refresh failed" : std::move(update.message);
        PushToast(ov, ov.mod_store_status, ActiveTheme(ov).danger);
        return;
    }
    ov.mod_store_items = std::move(update.items);
    ov.mod_store_status.clear();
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

void ApplyInstallUpdate(OverlayState& ov, ModStoreUpdate& update)
{
    PushToast(ov, update.message, update.ok ? ActiveTheme(ov).accent : ActiveTheme(ov).danger);
    if (update.ok)
    {
        MarkStoreItemState(ov, update.id, true);
    }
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
    const bool busy = ov.cfg.mod_store_busy && ov.cfg.mod_store_busy();
    if (busy)
    {
        ui::Row working = ui::Header("Working in background...");
        working.help = "Downloads continue while you use the game; results appear when ready.";
        working.id = "store.working";
        builder.Add(std::move(working));
    }
    if (!ov.mod_store_loaded)
    {
        ui::Row hint = ui::Header(busy ? "Fetching catalog..." : "Offline until requested");
        hint.help = "Select Refresh Catalog to fetch official and custom packs.";
        hint.id = "store.hint";
        builder.Add(std::move(hint));
        return true;
    }
    if (!ov.mod_store_status.empty())
    {
        ui::Row err = ui::Header(ov.mod_store_status);
        err.help = "Check your connection and try Refresh Catalog again.";
        err.id = "store.error";
        builder.Add(std::move(err));
        return true;
    }
    if (ov.mod_store_items.empty())
    {
        ui::Row empty = ui::Header("No packs available");
        empty.id = "store.empty";
        builder.Add(std::move(empty));
        return true;
    }
    return false;
}

std::string ModKeywords(const OverlayState& ov, std::size_t i, const modding::v1::Manifest* info)
{
    std::string terms = ov.cfg.mod_name(i);
    if (ov.cfg.mod_help)
    {
        terms += " ";
        terms += ov.cfg.mod_help(i);
    }
    if (info != nullptr)
    {
        for (const modding::v1::Setting& setting : info->settings)
        {
            terms += " " + setting.label + " " + setting.help;
        }
    }
    return terms;
}

} // namespace

void AppendModStoreBrowseRow(ui::PageBuilder& builder, const OverlayState& ov)
{
    const bool available = (ov.cfg.mod_store_refresh || ov.cfg.mod_store_refresh_async) &&
                           (ov.cfg.mod_store_install || ov.cfg.mod_store_install_async);
    if (!available)
    {
        return;
    }
    builder.Link("Browse Mods (GitHub and custom sources)", "system.mod_store", {},
                 "Download and verify official packs from GitHub (connects only when opened).");
}

void AppendModRow(OverlayState& ov, ui::PageBuilder& builder, std::size_t i,
                  const modding::v1::Manifest* info)
{
    if (info == nullptr || info->settings.empty())
    {
        AddModToggle(ov, i, builder, info);
        return;
    }
    const std::string help =
        ov.cfg.mod_help ? ov.cfg.mod_help(i) : std::string("Changes take effect immediately.");
    const std::string badge = !info->internals.empty() ? "Game internals" : "";
    builder.Link(
        ov.cfg.mod_name(i), std::format("mod.{}", i),
        [&ov, i] { return ov.cfg.mod_enabled(i) ? "Enabled" : "Disabled"; }, help, badge);
}

void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || !CanManageMods(*context.overlay))
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    AppendModStoreBrowseRow(builder, ov);
    const std::size_t count = ov.cfg.mod_count();
    if (count == 0U)
    {
        builder.Empty("No mods installed",
                      "Place .pk4 files in the mods folder next to the executable, then restart.");
        AppendNativeModsPermissionRow(ov, builder);
        return;
    }
    for (std::size_t i = 0U; i < count; ++i)
    {
        AppendModRow(ov, builder, i, ov.cfg.mod_info ? ov.cfg.mod_info(i) : nullptr);
    }
    AppendNativeModsPermissionRow(ov, builder);
}

void BuildModStorePage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    if (AppendModStoreStatus(ov, builder))
    {
        return;
    }
    std::size_t update_count = 0U;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (item.update_available && !item.incompatible)
        {
            ++update_count;
        }
    }
    if (update_count > 0U && (ov.cfg.mod_store_install || ov.cfg.mod_store_install_async))
    {
        ui::Row row = ui::Action(
            std::format("Update All ({})", update_count), [&ov] { UpdateAllStoreItems(ov); }, {},
            std::format("Download and verify {} pack update(s)?", update_count),
            "Install every compatible pack update in one step.", "Update Available");
        row.id = "store.update_all";
        builder.Add(std::move(row));
    }
    builder.Header("Available Packs", "group:available_packs");
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        AppendStoreItem(ov, builder, item);
    }
}

bool ModIndexExists(const ui::MenuContext& context, std::size_t index)
{
    return context.overlay != nullptr && context.overlay->cfg.mod_count &&
           index < context.overlay->cfg.mod_count();
}

std::function<bool(const ui::MenuContext&)> ModPageVisible(std::size_t index)
{
    return [index](const ui::MenuContext& context) { return ModIndexExists(context, index); };
}

ui::Contribution MakeModInfoContribution(std::size_t index, const std::string& name,
                                         const std::string& help, const std::string& terms)
{
    ui::Contribution entry;
    entry.id = std::format("mod.info.{}", index);
    entry.page_id = "system.mods";
    entry.title = name;
    entry.help = help;
    entry.terms = terms;
    entry.owner = name;
    entry.order = kModContributionOrderBase + static_cast<int>(index);
    entry.visible = ModPageVisible(index);
    return entry;
}

ui::PageSpec MakeModRootPage(std::size_t index, const std::string& name, const std::string& help,
                             const std::string& terms)
{
    ui::PageSpec page;
    page.id = std::format("mod.{}", index);
    page.tab_id = "system";
    page.parent_id = "system.mods";
    page.title = name;
    page.help = help;
    page.keywords = terms;
    page.layout = ui::PageLayoutKind::List;
    page.order = kModRootPageOrderBase + static_cast<int>(index);
    page.visible = ModPageVisible(index);
    page.build = [index](ui::PageBuilder& builder, ui::MenuContext& context)
    {
        if (context.overlay != nullptr)
        {
            BuildModPage(*context.overlay, builder, index, {});
        }
    };
    return page;
}

ui::PageSpec MakeModChildPage(std::size_t index, const modding::v1::Setting& setting,
                              std::size_t order)
{
    ui::PageSpec page;
    page.id = std::format("mod.{}.page.{}", index, setting.key);
    page.tab_id = "system";
    page.parent_id = setting.parent.empty() ? std::format("mod.{}", index)
                                            : std::format("mod.{}.page.{}", index, setting.parent);
    page.title = setting.label;
    page.help = setting.help;
    page.keywords = setting.label + " " + setting.help;
    page.layout = ui::PageLayoutKind::List;
    page.order = kModChildPageOrderBase + static_cast<int>(order);
    page.visible = ModPageVisible(index);
    const std::string key = setting.key;
    page.build = [index, key](ui::PageBuilder& builder, ui::MenuContext& context)
    {
        if (context.overlay != nullptr)
        {
            BuildModPage(*context.overlay, builder, index, key);
        }
    };
    return page;
}

void RegisterModEntry(ui::PageRegistry& registry, OverlayState& ov, std::size_t i)
{
    const auto* info = ov.cfg.mod_info ? ov.cfg.mod_info(i) : nullptr;
    const std::string name = ov.cfg.mod_name(i);
    const std::string help =
        ov.cfg.mod_help ? ov.cfg.mod_help(i) : std::string("Changes take effect immediately.");
    const std::string terms = ModKeywords(ov, i, info);
    registry.Contribute(MakeModInfoContribution(i, name, help, terms));
    if (info == nullptr || info->settings.empty())
    {
        return;
    }
    registry.AddPage(MakeModRootPage(i, name, help, terms));
    for (std::size_t order = 0; order < info->settings.size(); ++order)
    {
        const modding::v1::Setting& setting = info->settings[order];
        if (setting.type == modding::v1::SettingType::Page)
        {
            registry.AddPage(MakeModChildPage(i, setting, order));
        }
    }
}

void RegisterModPages(ui::PageRegistry& registry, const ui::MenuContext& context, OverlayState& ov)
{
    (void)context;
    if (!CanManageMods(ov))
    {
        return;
    }
    const std::size_t count = ov.cfg.mod_count();
    for (std::size_t i = 0U; i < count; ++i)
    {
        RegisterModEntry(registry, ov, i);
    }
}

} // namespace engine::overlay_detail
