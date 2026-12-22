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

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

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
        entry.install_pending = false;
        if (install || !entry.incompatible)
        {
            entry.badge.clear();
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
        MarkStoreInstallPending(ov, id, true);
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
            MarkStoreInstallPending(ov, id, true);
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
    if (const std::string size = FormatStoreBytes(item.bytes); !size.empty())
    {
        help += " — " + size;
    }
    if (item.category == "movie")
    {
        help += " — optional download, not bundled; restart to play";
    }
    else if (item.restart_required)
    {
        help += " — restart required";
    }
    if (item.incompatible && !item.incompatible_reason.empty())
    {
        help += " — " + item.incompatible_reason;
    }
    return help;
}

std::string StoreInstallVerb(const ModStoreItem& item, bool installed, bool update)
{
    if (item.install_pending)
    {
        return "Installing...";
    }
    if (update)
    {
        return "Update";
    }
    return installed ? "Reinstall" : "Install";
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
    std::string verb = StoreInstallVerb(item, installed, update);
    std::string confirm;
    if (!item.install_pending)
    {
        confirm = std::format(
            "{} {} from GitHub? The download is verified against its SHA-256 digest.", verb, name);
    }
    ui::Row row = ui::Action(
        name,
        [&ov, id, pending = item.install_pending]
        {
            if (pending)
            {
                PushToast(ov, std::format("{} is still downloading in the background", id),
                          ActiveTheme(ov).accent);
                return;
            }
            ApplyStoreAction(ov, id, true);
        },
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
    else
    {
        MarkStoreInstallPending(ov, update.id, false);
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
        (!ov.mod_store_loaded && state == ::ui::ViewState::Loading))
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

} // namespace

::ui::ViewState ResolveModStoreState(const OverlayState& ov) noexcept
{
    const bool busy = ov.cfg.mod_store_busy && ov.cfg.mod_store_busy();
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
        return {::ui::Tone::Info, "Installing"};
    }
    if (item.update_available)
    {
        return {::ui::Tone::Warning, "Update"};
    }
    if (item.installed)
    {
        return {::ui::Tone::Success, "Installed"};
    }
    return {::ui::Tone::Accent, std::string(::ui::ViewStateName(state))};
}

std::string FormatModCardSubtitle(const ModStoreItem& item)
{
    std::string subtitle = item.version.empty() ? std::string{} : ("v" + item.version);
    if (const std::string size = FormatStoreBytes(item.bytes); !size.empty())
    {
        subtitle += subtitle.empty() ? size : (" / " + size);
    }
    return subtitle;
}
} // namespace

::ui::UINode BuildModDetailCardNode(const ModStoreItem& item, ::ui::ViewState state)
{
    auto [tone, status_label] = ResolveModItemBadge(item, state);
    ::ui::UINode header = ::ui::HStack(
        {::ui::Badge(std::move(status_label), tone).ID("mod.status_badge")}, kModHeaderGapPx);
    if (!item.badge.empty())
    {
        header.Add(::ui::Badge(item.badge, ::ui::Tone::Accent).ID("mod.tag_badge"));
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

void AppendModStoreBrowseRow(ui::PageBuilder& builder, const OverlayState& ov)
{
    const bool available = (ov.cfg.mod_store_refresh || ov.cfg.mod_store_refresh_async) &&
                           (ov.cfg.mod_store_install || ov.cfg.mod_store_install_async);
    if (!available)
    {
        return;
    }
    builder.Link("Browse Mods (catalogs and custom sources)", "system.mod_store", {},
                 "Download and verify official packs from GitHub (connects only when opened).");
}

void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || !CanManageMods(*context.overlay))
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    AppendModStoreBrowseRow(builder, ov);
    if (ov.cfg.mod_count() == 0U)
    {
        builder.Empty("No mods installed",
                      "Place .pk4 files in the mods folder next to the executable, then restart.");
    }
}

namespace
{
void AppendStorePackGroups(OverlayState& ov, ui::PageBuilder& builder)
{
    builder.Header("Available Packs", "group:available_packs");
    bool has_optional_media = false;
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (item.category == "movie")
        {
            has_optional_media = true;
            continue;
        }
        AppendStoreItem(ov, builder, item);
    }
    if (!has_optional_media)
    {
        return;
    }
    builder.Header("Optional Media & 60fps Opening", "group:optional_media");
    for (const ModStoreItem& item : ov.mod_store_items)
    {
        if (item.category == "movie")
        {
            AppendStoreItem(ov, builder, item);
        }
    }
}
} // namespace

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
    AppendStorePackGroups(ov, builder);
}

} // namespace engine::overlay_detail
