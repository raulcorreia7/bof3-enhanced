#include "engine/cheats/cheats.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/audio/audio_out.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/settings/options.h"
#include "engine/settings/paths.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/pocket_guide.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "psx/cdrom/disc.h"
#include "sdk/runtime/feedback.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

class OverlayMenuHost final : public ui::IMenuHost
{
public:
    explicit OverlayMenuHost(OverlayState& ov) noexcept : m_ov(ov) {}

    void Navigate(std::string_view page_id, std::string_view focus_row) override
    {
        NavigateMenuPage(m_ov, page_id, focus_row);
    }

    void Back() override
    {
        if (!m_ov.menu.PopPage())
        {
            if (!RequestExitLivePreview(m_ov))
            {
                CloseAllMenus(m_ov);
            }
        }
    }

    void Close() override
    {
        if (!RequestExitLivePreview(m_ov))
        {
            CloseAllMenus(m_ov);
        }
    }

    void Toast(std::string_view message, bool error) override
    {
        PushToast(m_ov, std::string(message),
                  error ? ActiveTheme(m_ov).danger : ActiveTheme(m_ov).accent);
    }

    void Confirm(std::string_view text, std::function<void()> on_confirm) override
    {
        m_ov.menu.OpenDialog(std::string(text), std::move(on_confirm));
    }

    void ApplySetting(std::string_view setting_id) override
    {
        (void)setting_id;
        SaveCurrentSettings(m_ov);
    }

    void Search(std::string_view query) override
    {
        NavigateMenuPage(m_ov, kSearchPageID);
        m_ov.menu.SearchQuery() = std::string(query);
    }

private:
    OverlayState& m_ov;
};

ui::UITheme OverlayPalette(const OverlayState& ov)
{
    if (ov.cfg.host.settings && ov.cfg.host.settings->neutral_overlay)
    {
        return ui::MakeNeutralTheme();
    }
    ui::UITheme base = ui::MakeGameTheme(&ov.skin_atlas, true, ov.ui_anim_sec);
    if (const auto mod = ui::ActiveModTheme())
    {
        ui::UITheme out = *mod;
        if (base.HasSkin())
        {
            out.game_skin = true;
            out.game_style = true;
            out.anim_time_sec = base.anim_time_sec;
            out.skin_tex = base.skin_tex;
            out.frame = base.frame;
            out.window_frame = base.window_frame;
            out.scrollbar_thumb = base.scrollbar_thumb;
            out.panel_tile = base.panel_tile;
            out.panel_tile_tex = base.panel_tile_tex;
            out.panel_tiles = base.panel_tiles;
            out.cursor = base.cursor;
            out.cursor_alt = base.cursor_alt;
            out.ps_buttons = base.ps_buttons;
            out.font_ascii = base.font_ascii;
            out.font_symbols = base.font_symbols;
            out.icons8 = base.icons8;
            out.icons16 = base.icons16;
        }
        out.mod_theme_active = true;
        return out;
    }
    return base;
}

bool ReadDiscFileForSkin(void* user, const char* path, std::size_t path_len,
                         runtime::AbiBufferSink out_bytes) noexcept
{
    auto* disc = static_cast<psx::IDiscSource*>(user);
    if (disc == nullptr || (path_len > 0U && path == nullptr))
    {
        return false;
    }
    const auto data =
        disc->ReadFile(path != nullptr ? std::string_view(path, path_len) : std::string_view{});
    if (!data)
    {
        return false;
    }
    return out_bytes.Write(data->data(), data->size());
}

}

void OpenConfigFolder(OverlayState& ov)
{
    const std::filesystem::path dir = ov.cfg.host.settings_file.has_parent_path()
                                          ? ov.cfg.host.settings_file.parent_path()
                                          : ov.cfg.host.save_dir;
    if (!dir.empty() && !platform::OpenDirectoryURL(dir))
    {
        PushToast(ov, "Could not open config folder", ui::kDanger);
    }
}

static void ReleaseSkin(OverlayState& ov)
{
    if (ov.rml_texture_bridge)
    {
        ov.rml_texture_bridge->SetBakedSkin(nullptr);
    }
    ov.rml_bound_skin = nullptr;
    ov.skin_atlas.Release(ov.active_backend);
    ov.skin_images.clear();
}

void EnsureSkinAtlasLoaded(OverlayState& ov)
{
    static const runtime::SkinImages empty;
    const auto& active =
        !ov.cfg.host.vanilla && ov.cfg.mods.skin_images ? ov.cfg.mods.skin_images() : empty;
    if (ov.skin_images != active)
    {
        ReleaseSkin(ov);
        ov.skin_images = active;
    }
    ov.skin_idle_sec = 0.0F;
    if (ov.skin_atlas.Loaded() || ov.skin_atlas.Attempted())
    {
        return;
    }
    const std::filesystem::path base =
        !ExecutableDir().empty() ? ExecutableDir() : ov.cfg.host.data_dir;
    const runtime::UISkinProviderApi* provider =
        ov.cfg.host.game != nullptr ? ov.cfg.host.game->ui_skin : nullptr;
    const runtime::AbiDiscReader disc_reader{
        .user = ov.cfg.host.disc,
        .read_file = ov.cfg.host.disc != nullptr ? &ReadDiscFileForSkin : nullptr,
    };
    (void)ov.skin_atlas.EnsureLoaded(ov.active_backend, disc_reader, provider,
                                     base.empty() ? std::filesystem::path{} : (base / "cache"),
                                     ov.skin_images);
}

void TickSkinIdleEviction(OverlayState& ov, float dt_sec)
{
    constexpr float kSkinIdleReleaseSec = 30.0F;
    if (!ov.skin_atlas.Loaded())
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const Settings* st = ov.cfg.host.settings;
    const bool busy = ov.mode != OverlayMode::Hidden || !ov.toasts.empty() ||
                      !ov.cfg.host.initial_surface.empty() ||
                      (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display));
    if (busy)
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    ov.skin_idle_sec += dt_sec;
    if (ov.skin_idle_sec >= kSkinIdleReleaseSec)
    {
        ReleaseSkin(ov);
        ov.skin_idle_sec = 0.0F;
    }
}

void PlayUISfx(OverlayState& ov, runtime::SkinSfxID id)
{
    if (ov.cfg.host.push_feedback)
    {
        const auto push = [&ov](runtime::FeedbackCueID cue)
        {
            ov.cfg.host.push_feedback(runtime::FeedbackEvent{
                .cue = cue,
                .category = runtime::FeedbackCategory::MenuUI,
                .style = 0U,
                .intensity = 1.0F,
            });
        };
        switch (id)
        {
        case runtime::SkinSfxID::Move:
            push(runtime::FeedbackCueID::UICursorMove);
            break;
        case runtime::SkinSfxID::Toggle:
            push(runtime::FeedbackCueID::UICursorTab);
            break;
        case runtime::SkinSfxID::Open:
            push(runtime::FeedbackCueID::UIPanelOpen);
            break;
        case runtime::SkinSfxID::Confirm:
            push(runtime::FeedbackCueID::UIConfirm);
            break;
        case runtime::SkinSfxID::Decide:
            push(runtime::FeedbackCueID::UIPrimaryConfirm);
            break;
        case runtime::SkinSfxID::Cancel:
            push(runtime::FeedbackCueID::UICancel);
            break;
        case runtime::SkinSfxID::Error:
            push(runtime::FeedbackCueID::UIError);
            break;
        case runtime::SkinSfxID::Count:
            break;
        }
    }
    const Settings* st = ov.cfg.host.settings;
    if (!ov.skin_atlas.Loaded() || ov.cfg.host.offscreen ||
        (st != nullptr && (st->muted || st->mute_output)))
    {
        return;
    }
    ov.skin_atlas.PlaySfx(ov.cfg.host.audio, id,
                          st != nullptr ? core::math::Clamp(st->volume * st->sfx_volume, 0.0F, 1.0F)
                                        : 1.0F);
}

ui::UITheme ActiveTheme(const OverlayState& ov)
{
    const Settings* st = ov.cfg.host.settings;
    const bool outline =
        !ov.cfg.host.vanilla && (!ov.localization.ResolveOutlineFontRegular().empty() ||
                                 !ov.localization.ResolveOutlineFontBold().empty());
    const int mode =
        outline ? static_cast<int>(ui::UIFontMode::Modern) : (st != nullptr ? st->ui_font : 0);
    const auto font_mode = (mode >= 0 && mode <= static_cast<int>(ui::UIFontMode::GameHQ))
                               ? static_cast<ui::UIFontMode>(mode)
                               : ui::UIFontMode::Game;
    const auto motion_feel =
        ui::ClampUIMotionFeel(st != nullptr ? st->motion_feel : runtime::kDefaultUIMotionFeel);
    const bool flash_reduction = st != nullptr && st->flash_reduction;
    auto base = OverlayPalette(ov);
    base.ui_font = font_mode;
    base.motion_feel = motion_feel;
    base.flash_reduction = flash_reduction;
    return base;
}

void ResolveRowFocus(ui::PageFrame& frame, std::span<const ui::Row> rows)
{
    if (rows.empty())
    {
        frame.focus_index = 0;
        return;
    }
    if (!frame.focus_key.empty())
    {
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            if (rows[i].StableID() == frame.focus_key)
            {
                frame.focus_index = static_cast<int>(i);
                return;
            }
        }
    }
    int index = core::math::Clamp(frame.focus_index, 0, static_cast<int>(rows.size()) - 1);
    if (!rows[static_cast<std::size_t>(index)].Focusable())
    {
        const auto first =
            std::ranges::find_if(rows, [](const ui::Row& row) { return row.Focusable(); });
        index = first == rows.end() ? index : static_cast<int>(first - rows.begin());
    }
    frame.focus_index = index;
    if (rows[static_cast<std::size_t>(index)].Focusable())
    {
        frame.focus_key = std::string(rows[static_cast<std::size_t>(index)].StableID());
    }
    else
    {
        frame.focus_key.clear();
    }
}

void ResolveGridFocus(ui::PageFrame& frame, const ui::GridModel& grid)
{
    if (grid.cards.empty())
    {
        frame.focus_index = 0;
        return;
    }
    if (!frame.focus_key.empty())
    {
        for (std::size_t i = 0; i < grid.cards.size(); ++i)
        {
            if (grid.cards[i].id == frame.focus_key)
            {
                frame.focus_index = static_cast<int>(i);
                return;
            }
        }
    }
    frame.focus_index =
        core::math::Clamp(frame.focus_index, 0, static_cast<int>(grid.cards.size()) - 1);
    frame.focus_key = grid.cards[static_cast<std::size_t>(frame.focus_index)].id;
}

const ui::PageSpec* FindVisibleTabPage(const ui::PageRegistry& registry, std::string_view page_id,
                                       const ui::MenuContext& context, std::string_view tab_id)
{
    const ui::PageSpec* spec = registry.FindPage(page_id);
    if (spec == nullptr || !registry.IsPageVisible(*spec, context))
    {
        return nullptr;
    }
    if (!spec->tab_id.empty() && spec->tab_id != tab_id)
    {
        return nullptr;
    }
    return spec;
}

void PruneInvisibleFrames(const ui::PageRegistry& registry, std::vector<ui::PageFrame>& frames,
                          const ui::MenuContext& context, std::string_view tab_id)
{
    while (frames.size() > 1U)
    {
        if (FindVisibleTabPage(registry, frames.back().page_id, context, tab_id) != nullptr)
        {
            break;
        }
        frames.pop_back();
    }
}

ui::PageFrame EmptyFrame(std::string_view page_id)
{
    return ui::PageFrame{.page_id = std::string(page_id),
                         .focus_key = {},
                         .scroll = 0.0F,
                         .search_query = {},
                         .focus_index = 0};
}

std::vector<ui::PageFrame> RebuildFrameChain(const ui::PageRegistry& registry,
                                             const ui::PageSpec& top,
                                             const std::vector<ui::PageFrame>& frames)
{
    const std::vector<std::string> chain = registry.ParentChain(top.id);
    std::vector<ui::PageFrame> next;
    next.reserve(chain.size());
    for (const std::string& page_id : chain)
    {
        ui::PageFrame frame = EmptyFrame(page_id);
        for (const ui::PageFrame& existing : frames)
        {
            if (existing.page_id == page_id)
            {
                frame = existing;
                break;
            }
        }
        next.push_back(std::move(frame));
    }
    return next;
}

void NormalizePageStack(const ui::PageRegistry& registry, ui::MenuState& menu,
                        const ui::MenuContext& context, const ui::TabSpec& tab)
{
    std::vector<ui::PageFrame>& frames = menu.FramesFor(menu.tab_id);
    PruneInvisibleFrames(registry, frames, context, tab.id);
    std::string top_page = frames.empty() ? tab.root_page : frames.back().page_id;
    const ui::PageSpec* top_spec = FindVisibleTabPage(registry, top_page, context, tab.id);
    if (top_spec == nullptr || top_page.empty())
    {
        top_page = tab.root_page;
        top_spec = FindVisibleTabPage(registry, top_page, context, tab.id);
    }
    if (top_spec != nullptr && !top_spec->tab_id.empty())
    {
        frames = RebuildFrameChain(registry, *top_spec, frames);
        return;
    }
    if (frames.empty())
    {
        frames.push_back(EmptyFrame(tab.root_page));
    }
    else if (frames.front().page_id != tab.root_page)
    {
        frames.insert(frames.begin(), EmptyFrame(tab.root_page));
    }
}

void EnsureMenuHost(OverlayState& ov)
{
    if (!ov.menu_host)
    {
        ov.menu_host = std::make_unique<OverlayMenuHost>(ov);
    }
}

ui::MenuContext MakeMenuContext(OverlayState& ov, Settings& st)
{
    ui::MenuContext ctx = MakeNavigationContext(ov, st);
    ctx.host = ov.menu_host.get();
    ctx.modified_only = ov.menu.modified_only;
    ctx.expander_open = [&ov](std::string_view key, bool default_open)
    { return ov.menu.IsExpanderOpen(key, default_open); };
    ctx.expander_toggle = [&ov](std::string_view key, bool default_open)
    { ov.menu.ToggleExpander(key, default_open); };
    ctx.set_modified_only = [&ov](bool value) { ov.menu.modified_only = value; };
    return ctx;
}

void LocalizeBuiltRows(OverlayState& ov, std::vector<ui::Row>& rows)
{
    if (ov.localization.HasTranslations())
    {
        ui::LocalizeSettingRows(ov.localization, rows);
    }
}

void PreviewControls(OverlayState& ov, std::string_view page, std::vector<Row>& rows)
{
    const bool display = page == "display" || page.starts_with("display.");
    const bool active = ov.menu.live_preview;
    auto first = display && !active ? rows.end() : rows.begin();
    if (page == "system.mods" && first != rows.end() && first->id == "mods.summary")
    {
        ++first;
    }
    if (display && active)
    {
        // Preserve warnings and locks. Repeated disclosure tags crowd out the control names.
        for (Row& row : rows)
        {
            std::erase(row.badges, "Advanced");
            std::erase(row.badges, "Experimental");
        }
        Row preset = Action(
            "Preset", [&ov] { CyclePreviewPreset(ov, +1); },
            [&ov]
            {
                if (ov.preview_preset_index >= 0 &&
                    std::cmp_less(ov.preview_preset_index, kPreviewPresetLabels.size()))
                {
                    return std::string(
                        kPreviewPresetLabels[static_cast<std::size_t>(ov.preview_preset_index)]);
                }
                return std::string("Custom");
            },
            {}, "Tap to cycle Vanilla, Crisp HD, 2D HD, Modern HD, and Diorama. Hotkeys: [ / ].");
        preset.secondary_run = [&ov] { CyclePreviewPreset(ov, -1); };
        preset.secondary_label = "Prev Preset";
        preset.id = "preview.preset";
        first = rows.insert(first, std::move(preset));

        if (ov.compare_mode == ui::CompareMode::Split)
        {
            Row split = Slider(
                "Split Divider", 5, 95, 5, "%",
                [&ov] { return static_cast<int>(std::lround(ov.compare_split_x * kPercentF)); },
                [&ov](int v) { SetCompareSplitX(ov, static_cast<float>(v) / kPercentF); },
                "Move the vertical Before/After divider left or right, or drag on the viewport.");
            split.id = "preview.split";
            first = rows.insert(first, std::move(split));
        }

        Row compare = Action(
            "Compare",
            [&ov]
            {
                SetCompareMode(ov, ov.compare_mode == ui::CompareMode::Split
                                       ? ui::CompareMode::HoldFlip
                                       : ui::CompareMode::Split);
            },
            [&ov]
            {
                return std::string(ov.compare_mode == ui::CompareMode::Split ? "Split"
                                                                             : "Hold Flip");
            },
            {}, "Toggle between Hold-to-Compare and side-by-side Split wipe.");
        compare.id = "preview.compare";
        first = rows.insert(first, std::move(compare));

        Row revert = Action(
            "Revert Draft", [&ov] { FinishLivePreview(ov, false); }, {}, {},
            "Restore the display settings from before preview.");
        revert.id = "preview.revert";
        first = rows.insert(first, std::move(revert));
    }
    Row toggle = Action(
        active ? (display ? "Apply Draft" : "End Live Preview") : "Live Preview",
        [&ov, active]
        {
            if (active)
            {
                FinishLivePreview(ov, true);
            }
            else
            {
                StartLivePreview(ov);
            }
        },
        [active] { return std::string(active ? "ON" : "OFF"); }, {},
        display ? "Run the scene while editing. Apply saves changes. Revert discards them."
                : "Keep the game running while you toggle packs. Changes apply immediately.");
    if (active)
    {
        toggle.detail = {};
    }
    toggle.id = "preview.toggle";
    rows.insert(first, std::move(toggle));
}

void PopulateRootTabs(OverlayState& ov, ui::Model& model, const ui::PageRegistry& registry,
                      const std::vector<const ui::TabSpec*>& tabs, ui::MenuContext& ctx)
{
    model.tabs.clear();
    model.tabs.reserve(tabs.size());
    for (const ui::TabSpec* tab : tabs)
    {
        ui::Tab out;
        out.id = tab->id;
        out.root_page = tab->root_page;
        out.name = ui::PageRegistry::LocalizedTabTitle(*tab, ctx);
        out.help = ui::PageRegistry::LocalizedTabHelp(*tab, ctx);
        ctx.page_id = tab->root_page;
        const std::string advanced_key = tab->root_page + ":advanced";
        ctx.advanced_open = ov.menu.IsExpanderOpen(advanced_key, false);
        ctx.toggle_advanced = [&ov, advanced_key]()
        { ov.menu.ToggleExpander(advanced_key, false); };
        ui::BuiltPage root_page = registry.BuildPage(tab->root_page, ctx);
        if (tab->root_page == "display")
        {
            PreviewControls(ov, tab->root_page, root_page.rows);
        }
        LocalizeBuiltRows(ov, root_page.rows);
        out.rows = std::move(root_page.rows);
        model.tabs.push_back(std::move(out));
    }
    model.tab_count = static_cast<int>(model.tabs.size());
}

std::string SearchTypingTitle(const OverlayState& ov)
{
    return ov.last_input_gamepad ? std::string(ov.localization.Text("search.browse_gamepad",
                                                                    "Confirm to browse results"))
                                 : std::string(ov.localization.Text("search.browse_keyboard",
                                                                    "Enter to browse results"));
}

void PopulateSubpageContent(OverlayState& ov, ui::Model& model, const ui::PageRegistry& registry,
                            ui::MenuContext& ctx, const ui::PageSpec& page)
{
    const std::string advanced_key = page.id + ":advanced";
    ctx.advanced_open = ov.menu.IsExpanderOpen(advanced_key, false);
    ctx.toggle_advanced = [&ov, advanced_key]() { ov.menu.ToggleExpander(advanced_key, false); };
    ui::BuiltPage built = registry.BuildPage(page.id, ctx);
    if (ov.menu.SupportsPreview())
    {
        PreviewControls(ov, page.id, built.rows);
    }
    LocalizeBuiltRows(ov, built.rows);
    model.sub_rows = std::move(built.rows);
    model.grid = std::move(built.grid);
    model.page_layout = built.layout;
    model.apply_changes_on_action = built.apply_changes_on_action;
    model.sub_title = ui::PageRegistry::LocalizedTitle(page, ctx);
    if (page.id == kSearchPageID && ov.menu.search_typing)
    {
        model.sub_title = SearchTypingTitle(ov);
    }
    model.sub_breadcrumb =
        page.tab_id.empty() ? std::string{} : registry.Breadcrumb(page.id, ctx, false);
}

void PopulateSubpage(OverlayState& ov, ui::Model& model, const ui::PageRegistry& registry,
                     ui::MenuContext& ctx, ui::PageFrame& frame, bool in_subpage)
{
    model.page_layout = ui::PageLayoutKind::List;
    model.apply_changes_on_action = true;
    if (in_subpage)
    {
        if (const ui::PageSpec* page = registry.FindPage(model.page_id); page != nullptr)
        {
            PopulateSubpageContent(ov, model, registry, ctx, *page);
        }
        if (model.page_layout == ui::PageLayoutKind::Grid)
        {
            ResolveGridFocus(frame, model.grid);
            if (!std::cmp_less(ov.menu.grid_action, model.grid.actions.size()))
            {
                ov.menu.grid_action = 0;
            }
        }
        else
        {
            ResolveRowFocus(frame, model.sub_rows);
        }
        return;
    }
    const int idx = model.TabIndex(model.tab_id);
    const std::span<const ui::Row> rows =
        idx >= 0 ? std::span<const ui::Row>(model.tabs[static_cast<std::size_t>(idx)].rows)
                 : std::span<const ui::Row>{};
    ResolveRowFocus(frame, rows);
}

static std::uint64_t RegistryKey(const OverlayState& ov, const ui::MenuContext& ctx,
                                 const Settings& st)
{
    std::uint64_t reg_key = core::hash::kFnv1a64OffsetBasis;
    auto mix = [&](std::uint64_t v) noexcept
    { reg_key = (reg_key ^ v) * core::hash::kFnv1a64Prime; };
    mix(static_cast<std::uint64_t>(ctx.conditions.vanilla));
    mix(static_cast<std::uint64_t>(ctx.conditions.developer));
    mix(static_cast<std::uint64_t>(ctx.conditions.mods_manageable));
    mix(static_cast<std::uint64_t>(ctx.conditions.mod_store));
    mix(static_cast<std::uint64_t>(ctx.conditions.party_editor));
    mix(static_cast<std::uint64_t>(ctx.conditions.language));
    mix(static_cast<std::uint64_t>(ctx.conditions.open_card_save));
    mix(static_cast<std::uint64_t>(ctx.conditions.touch_first));
    const std::size_t mod_count = ov.cfg.mods.count ? ov.cfg.mods.count() : 0U;
    mix(mod_count);
    mix(static_cast<std::uint64_t>(st.allow_native_mods));
    for (std::size_t i = 0U; i < mod_count; ++i)
    {
        mix(ov.cfg.mods.enabled ? static_cast<std::uint64_t>(ov.cfg.mods.enabled(i)) : 0U);
        mix(ov.cfg.mods.info ? reinterpret_cast<std::uintptr_t>(ov.cfg.mods.info(i)) : 0U);
    }
    return reg_key;
}

void BuildMenuModel(OverlayState& ov, ui::Model& model)
{
    static Settings s_fallback;
    Settings& st = ov.cfg.host.settings != nullptr ? *ov.cfg.host.settings : s_fallback;
    EnsureMenuHost(ov);
    ui::MenuContext ctx = MakeMenuContext(ov, st);
    const std::uint64_t reg_key = RegistryKey(ov, ctx, st);
    if (!ov.cached_registry || ov.cached_registry_key != reg_key)
    {
        ov.cached_registry = std::make_shared<ui::PageRegistry>(BuildOverlayPageRegistry(ov, ctx));
        ov.cached_registry_key = reg_key;
    }
    const auto& registry = *static_cast<const ui::PageRegistry*>(ov.cached_registry.get());
    const std::vector<const ui::TabSpec*> tabs = registry.Tabs(ctx);
    if (tabs.empty())
    {
        model.tabs.clear();
        model.tab_count = 0;
        model.sub_rows.clear();
        return;
    }
    if (std::ranges::none_of(tabs,
                             [&](const ui::TabSpec* tab) { return tab->id == ov.menu.tab_id; }))
    {
        ov.menu.tab_id = tabs.front()->id;
    }
    const ui::TabSpec* current_tab = *std::ranges::find(tabs, ov.menu.tab_id, &ui::TabSpec::id);
    NormalizePageStack(registry, ov.menu, ctx, *current_tab);
    PopulateRootTabs(ov, model, registry, tabs, ctx);
    model.tab_id = ov.menu.tab_id;
    model.vanilla = ov.cfg.host.vanilla;
    model.touch_first = ctx.conditions.touch_first;
    model.capturing_binding = ov.rebind.active;
    model.localization = &ov.localization;
    model.page_id = std::string(ov.menu.CurrentPageID());
    model.in_subpage = ov.menu.HasSubPage();
    model.sub_title.clear();
    model.sub_breadcrumb.clear();
    model.sub_rows.clear();
    model.grid = {};
    PopulateSubpage(ov, model, registry, ctx, ov.menu.CurrentFrame(), model.in_subpage);
    model.open_search = [&ov] { OpenSettingsSearch(ov); };
}

static void SwapDisplayDraft(OverlayState& ov)
{
    Settings& settings = *ov.cfg.host.settings;
    auto& previous = *ov.display_before;
    const bool resize = settings.window_width != previous.video.window_width ||
                        settings.window_height != previous.video.window_height;
    const int width = previous.window_w;
    const int height = previous.window_h;
    previous.window_w = ov.cached_window_px_w;
    previous.window_h = ov.cached_window_px_h;
    std::swap(previous.video, static_cast<VideoSettings&>(settings));
    std::swap(previous.hud, static_cast<UISettings&>(settings));
    std::swap(previous.movie, settings.opening_movie_tier);
    std::swap(previous.input, settings.input_display);
    std::swap(previous.info, settings.info_panel);
    ApplyOverlayRuntimeSettings(ov);
    if (resize && ov.window && !settings.fullscreen && width > 0 && height > 0)
    {
        platform::SetHostWindowSizeInPixels(width, height);
    }
}

namespace
{
struct PreviewPresetSpec
{
    LookPreset look;
    int scene_preset;
};

constexpr std::array<PreviewPresetSpec, kPreviewPresetLabels.size()> kPreviewPresetSpecs = {{
    {LookPreset::Vanilla, 0},
    {LookPreset::Enhanced, 1},
    {LookPreset::Enhanced, 2},
    {LookPreset::ModernHd, 3},
    {LookPreset::ModernHd, 5},
}};

void SyncCompareStateToMenu(OverlayState& ov) noexcept
{
    ov.menu.compare_mode = ov.compare_mode;
    ov.menu.compare_split_x = ov.compare_split_x;
    ov.menu.compare_ref_label = ov.compare_ref_label;
    ov.menu.compare_draft_label = ov.compare_draft_label;
}
} // namespace

int DetectPreviewPresetIndex(const runtime::Settings& settings) noexcept
{
    const auto* spec = FindSetting("video.scene_preset");
    if (!spec || !spec->get_int)
    {
        return -1;
    }
    const int scene = spec->get_int(settings);
    for (std::size_t i = 0U; i < kPreviewPresetSpecs.size(); ++i)
    {
        if (kPreviewPresetSpecs[i].scene_preset == scene)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool HasUnsavedDisplayDraft(const OverlayState& ov) noexcept
{
    if (!ov.display_before || !ov.cfg.host.settings)
    {
        return false;
    }
    const Settings& s = *ov.cfg.host.settings;
    const DisplayDraft& d = *ov.display_before;
    return static_cast<const VideoSettings&>(s) != d.video ||
           static_cast<const UISettings&>(s) != d.hud || s.opening_movie_tier != d.movie ||
           s.input_display != d.input || s.info_panel != d.info;
}

void SetCompareMode(OverlayState& ov, ui::CompareMode mode)
{
    if (!ov.display_before)
    {
        ov.compare_mode = ui::CompareMode::Off;
        SyncCompareStateToMenu(ov);
        platform::gfx::SetCompareSplitOverlay(false, ov.compare_split_x);
        return;
    }
    if (mode == ui::CompareMode::Split && ov.menu.showing_before)
    {
        ov.menu.showing_before = false;
        SwapDisplayDraft(ov);
    }
    ov.compare_mode = mode;
    SyncCompareStateToMenu(ov);
    platform::gfx::SetCompareSplitOverlay(mode == ui::CompareMode::Split, ov.compare_split_x);
}

void CycleCompareMode(OverlayState& ov)
{
    if (!ov.display_before)
    {
        SetCompareMode(ov, ui::CompareMode::Off);
        return;
    }
    const auto next = ov.compare_mode == ui::CompareMode::Off        ? ui::CompareMode::HoldFlip
                      : ov.compare_mode == ui::CompareMode::HoldFlip ? ui::CompareMode::Split
                                                                     : ui::CompareMode::Off;
    SetCompareMode(ov, next);
}

void SetCompareSplitX(OverlayState& ov, float split_x) noexcept
{
    ov.compare_split_x = std::clamp(split_x, 0.05F, 0.95F);
    ov.menu.compare_split_x = ov.compare_split_x;
    if (ov.compare_mode == ui::CompareMode::Split)
    {
        platform::gfx::SetCompareSplitOverlay(true, ov.compare_split_x);
    }
}

void ApplyPreviewPreset(OverlayState& ov, int preset_index)
{
    if (!ov.cfg.host.settings)
    {
        return;
    }
    const int n = static_cast<int>(kPreviewPresetSpecs.size());
    const int wrapped = ((preset_index % n) + n) % n;
    if (ov.menu.showing_before)
    {
        ov.menu.showing_before = false;
        SwapDisplayDraft(ov);
    }
    Settings& st = *ov.cfg.host.settings;
    const PreviewPresetSpec& entry = kPreviewPresetSpecs[static_cast<std::size_t>(wrapped)];
    ApplyLookPreset(st, static_cast<int>(entry.look));
    if (const auto* spec = FindSetting("video.scene_preset"); spec && spec->set_int)
    {
        spec->set_int(st, entry.scene_preset);
    }
    ov.preview_preset_index = wrapped;
    ov.compare_draft_label =
        "After: " + std::string(kPreviewPresetLabels[static_cast<std::size_t>(wrapped)]);
    SyncCompareStateToMenu(ov);
    ApplyOverlayRuntimeSettings(ov);
}

void CyclePreviewPreset(OverlayState& ov, int delta)
{
    const int base = ov.preview_preset_index >= 0 ? ov.preview_preset_index : 0;
    ApplyPreviewPreset(ov, base + delta);
}

bool RequestExitLivePreview(OverlayState& ov, std::function<void()> on_done)
{
    if (!ov.display_before || !HasUnsavedDisplayDraft(ov))
    {
        FinishLivePreview(ov, false);
        return false;
    }
    const auto finish = [&ov, on_done = std::move(on_done)](bool apply)
    {
        FinishLivePreview(ov, apply);
        if (on_done)
        {
            on_done();
        }
        else
        {
            CloseAllMenus(ov);
        }
    };
    ov.menu.OpenConfirmChoiceDialog(
        "Apply display changes?", {"No", "Yes"}, true, [finish] { finish(true); },
        [finish] { finish(false); });
    return true;
}

void StartLivePreview(OverlayState& ov)
{
    if (ov.menu.live_preview || !ov.menu.SupportsPreview())
    {
        return;
    }
    if (const auto* st = ov.cfg.host.settings; st && ov.menu.tab_id == "display")
    {
        FlushPendingSettingsSave(ov, true, 0U);
        ov.display_before = DisplayDraft{*st,
                                         *st,
                                         st->opening_movie_tier,
                                         st->input_display,
                                         st->info_panel,
                                         ov.cached_window_px_w,
                                         ov.cached_window_px_h};
        ov.compare_mode = ui::CompareMode::HoldFlip;
        ov.preview_preset_index = DetectPreviewPresetIndex(*st);
        const std::string name =
            ov.preview_preset_index >= 0 &&
                    std::cmp_less(ov.preview_preset_index, kPreviewPresetLabels.size())
                ? std::string(
                      kPreviewPresetLabels[static_cast<std::size_t>(ov.preview_preset_index)])
                : std::string{};
        ov.compare_ref_label = name.empty() ? "Before" : ("Before: " + name);
        ov.compare_draft_label = name.empty() ? "After" : ("After: " + name);
        SyncCompareStateToMenu(ov);
        platform::gfx::CaptureCompareRefFrame();
        platform::gfx::SetCompareSplitOverlay(false, ov.compare_split_x);
    }
    ov.menu.live_preview = true;
    SyncEffectiveAudio(ov);
}

void FinishLivePreview(OverlayState& ov, bool apply)
{
    if (!ov.menu.live_preview && !ov.display_before)
    {
        return;
    }
    ov.menu.live_preview = false;
    if (ov.display_before)
    {
        // A held comparison already has the original values in the live settings.
        const bool keep_original = !apply;
        if (ov.menu.showing_before != keep_original)
        {
            SwapDisplayDraft(ov);
        }
        ov.display_before.reset();
        if (apply)
        {
            SaveCurrentSettings(ov);
        }
    }
    ov.menu.showing_before = false;
    ov.compare_mode = ui::CompareMode::Off;
    ov.compare_ref_label.clear();
    ov.compare_draft_label.clear();
    ov.prev_preset_prev_held = false;
    ov.prev_preset_next_held = false;
    SyncCompareStateToMenu(ov);
    platform::gfx::ReleaseCompareRefFrame();
    SyncEffectiveAudio(ov);
}

void ApplyMenuChanges(OverlayState& ov)
{
    if (ov.cfg.host.cheats != nullptr && ov.cfg.host.settings != nullptr)
    {
        if (AssistsLocked(ov))
        {
            ov.cfg.host.cheats->SetHardcoreLocked(true);
        }
        else
        {
            ov.cfg.host.cheats->SetSettings(ov.cfg.host.settings->cheats);
        }
    }
    SaveCurrentSettings(ov);
    if (std::exchange(ov.bindings_dirty, false))
    {
        SaveCurrentKeybindings(ov);
    }
}

ui::Device ActiveDevice(const OverlayState& ov)
{
    if (!ov.last_input_gamepad)
    {
        return ui::Device::Keyboard;
    }
    constexpr std::array<ui::Device, 3> kForced = {ui::Device::PlayStation, ui::Device::Xbox,
                                                   ui::Device::Switch};
    const int style = ov.cfg.host.settings != nullptr ? ov.cfg.host.settings->glyph_style : 0;
    return style >= 1 && std::cmp_less_equal(style, kForced.size())
               ? kForced[static_cast<std::size_t>(style - 1)]
               : ov.pad_device;
}

ui::Rect GameViewportRect(const ui::Vec2& disp, float dpi, const OverlayState& ov)
{
    ui::Rect game_rect{0.0F, 0.0F, disp.x, disp.y};
    const platform::gfx::DisplayViewport vp = platform::gfx::GetDisplayViewport();
    if (vp.w <= 0 || vp.h <= 0)
    {
        return game_rect;
    }
    float sx = dpi > 0.0F ? dpi : 1.0F;
    float sy = sx;
    if (ov.window && disp.x > 0.0F && disp.y > 0.0F)
    {
        int px_w = ov.cached_window_px_w;
        int px_h = ov.cached_window_px_h;
        if (px_w <= 0 || px_h <= 0)
        {
            platform::HostOs().WindowSizeInPixels(ov.window, px_w, px_h);
        }
        if (px_w > 0 && px_h > 0)
        {
            sx = static_cast<float>(px_w) / disp.x;
            sy = static_cast<float>(px_h) / disp.y;
        }
    }
    const float x0 = static_cast<float>(vp.x) / sx;
    const float y0 = static_cast<float>(vp.y) / sy;
    return ui::Rect{x0, y0, x0 + (static_cast<float>(vp.w) / sx),
                    y0 + (static_cast<float>(vp.h) / sy)};
}

ui::Rect WindowSafeArea(ui::Vec2 disp, const platform::SafeFraction& f)
{
    return ui::Rect{f.x0 * disp.x, f.y0 * disp.y, f.x1 * disp.x, f.y1 * disp.y};
}

ui::UIFrame CurrentFrame(const OverlayState& ov)
{
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    const float dpi =
        ov.window ? (ov.cached_window_dpi > 0.0F ? ov.cached_window_dpi
                                                 : platform::HostOs().WindowDisplayScale(ov.window))
                  : 1.0F;
    const Settings* st = ov.cfg.host.settings;
    const auto pct_to_scale = [](int pct) noexcept
    { return static_cast<float>(pct) / static_cast<float>(runtime::kDefaultUIScalePercent); };
    const ui::UIScaleParams scales =
        st != nullptr ? ui::UIScaleParams{.x = pct_to_scale(st->ui_scale_x_percent),
                                          .y = pct_to_scale(st->ui_scale_y_percent),
                                          .font = pct_to_scale(st->ui_font_scale_percent)}
                      : ui::UIScaleParams{};
    return ui::MakeFrame(disp, dpi, GameViewportRect(disp, dpi, ov),
                         WindowSafeArea(disp, platform::WindowSafeFraction()), scales);
}

void ExecuteSoftReset(OverlayState& ov)
{
    if (!ov.cfg.host.reset_machine)
    {
        return;
    }
    if (runtime::Machine* next = ov.cfg.host.reset_machine(); next != nullptr)
    {
        ov.cfg.host.machine = next;
        if (ov.cfg.host.audio != nullptr)
        {
            ov.cfg.host.audio->Flush();
            ov.cfg.host.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.host.machine = nullptr;
    PushToast(ov, "Soft Reset failed", ui::kDanger);
}

void ExecuteReturnToTitle(OverlayState& ov)
{
    const auto reset =
        ov.cfg.host.reset_to_title ? ov.cfg.host.reset_to_title : ov.cfg.host.reset_machine;
    if (!reset)
    {
        return;
    }
    if (runtime::Machine* next = reset(); next != nullptr)
    {
        next->SetSkipLogo(true);
        ov.cfg.host.machine = next;
        if (ov.cfg.host.audio != nullptr)
        {
            ov.cfg.host.audio->Flush();
            ov.cfg.host.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.host.machine = nullptr;
    PushToast(ov, "Return to title failed", ui::kDanger);
}

void OpenSoftResetDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, "play");
    ov.menu.OpenDialog(std::string(ov.localization.Text(
                           "action.soft_reset.confirm",
                           "Restart the game from the beginning? Unsaved progress is lost.")),
                       [&ov] { DispatchCommand(ov, OverlayCommand::SoftReset); });
}

void OpenReturnToTitleDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, "play");
    ov.menu.OpenDialog("Return to the title screen? Unsaved progress is lost.",
                       [&ov] { DispatchCommand(ov, OverlayCommand::ReturnToTitle); });
}

void CloseMenuTool(OverlayState& ov)
{
    if (!ov.return_to_menu)
    {
        CloseAllMenus(ov);
        return;
    }
    if (ov.active_backend)
    {
        ov.menu.last_mouse = ov.active_backend->Input().mouse_pos;
    }
    SetMode(ov, OverlayMode::MainMenu);
    ov.menu_alpha = 1.0F;
}

void OpenConsole(OverlayState& ov)
{
    EnsureSkinAtlasLoaded(ov);
    SetMode(ov, OverlayMode::Console);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawConsoleMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::Console || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const float wheel = ov.active_backend->Input().mouse_wheel;
    if (wheel != 0.0F)
    {
        constexpr int kConsoleWheelLines = 3;
        const int delta = wheel > 0.0F ? kConsoleWheelLines : -kConsoleWheelLines;
        ov.console.scroll = std::max(0, ov.console.scroll + delta);
    }
    if (ui::UpdateConsole(ov.console, ov.active_backend->ConsumeTextInput(), ov.nav_fired, ov))
    {
        CloseMenuTool(ov);
        return;
    }
    ui::DrawConsole(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.console, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

void OpenPocketGuide(OverlayState& ov)
{
    EnsureSkinAtlasLoaded(ov);
    std::vector<std::filesystem::path> dirs;
    if (!ov.cfg.host.guides_dir.empty())
    {
        dirs.push_back(ov.cfg.host.guides_dir);
    }
    const std::filesystem::path& data_dir = OverlayDataDir(ov);
    if (!data_dir.empty())
    {
        dirs.push_back(data_dir / "guides");
    }
    if (!ov.cfg.host.settings_file.empty())
    {
        const std::filesystem::path cfg_dir = ov.cfg.host.settings_file.parent_path();
        if (!cfg_dir.empty())
        {
            dirs.push_back(cfg_dir / "guides");
        }
    }
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    if (!ec && !cwd.empty())
    {
        dirs.push_back(cwd / "guides");
    }
    std::filesystem::path bookmarks = ov.cfg.host.guide_bookmarks_file;
    if (bookmarks.empty() && !data_dir.empty())
    {
        bookmarks = data_dir / "guide_bookmarks.toml";
    }
    ov.pocket_guide->Open(std::move(dirs), std::move(bookmarks));
    SetMode(ov, OverlayMode::PocketGuide);
    if (ov.active_backend != nullptr)
    {
        ov.pocket_guide->last_mouse = ov.active_backend->Input().mouse_pos;
        ov.active_backend->SetTextInputActive(ov.pocket_guide->search_active);
    }
}

void DrawPocketGuideMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::PocketGuide || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::UITheme ui_theme = ActiveTheme(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos,   in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel, in.mouse_press_pos,    in.touch_scroll};
    runtime::SkinSfxID sfx = runtime::SkinSfxID::Count;
    const bool close =
        ui::UpdatePocketGuide(canvas, *ov.pocket_guide, ov.active_backend->ConsumeTextInput(),
                              ov.nav_fired, mouse, ui_theme, &sfx);
    if (sfx != runtime::SkinSfxID::Count)
    {
        PlayUISfx(ov, sfx);
    }
    if (close)
    {
        CloseMenuTool(ov);
        return;
    }
    ov.active_backend->SetTextInputActive(ov.pocket_guide->search_active);
    ui::DrawPocketGuide(canvas, *ov.pocket_guide, ActiveDevice(ov), ov.bindings, ui_theme);
}

static void PlayMenuResultSfx(OverlayState& ov, runtime::SkinSfxID sfx, ui::Result result,
                              bool title_settings_open)
{
    const bool title_close =
        title_settings_open && (result == ui::Result::Close || ov.mode == OverlayMode::Hidden);
    if (sfx != runtime::SkinSfxID::Count && !title_close)
    {
        PlayUISfx(ov, sfx);
    }
}

static void UpdateMenuFromInput(OverlayState& ov, const ui::Canvas& canvas, ui::Model& model,
                                const ui::UITheme& ui_theme)
{
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos,   in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel, in.mouse_press_pos,    in.touch_scroll};
    runtime::SkinSfxID sfx = runtime::SkinSfxID::Count;
    const std::string previous_page(ov.menu.CurrentPageID());
    const bool had_dialog = ov.menu.dialog;
    const bool was_preview = ov.menu.live_preview;
    if (ov.display_before && !had_dialog)
    {
        if (!ov.menu.search_typing && !ov.rebind.active)
        {
            const auto key_state = platform::HostOs().KeyboardState();
            static const int prev_key = platform::HostOs().ResolveKeyScancode("[");
            static const int next_key = platform::HostOs().ResolveKeyScancode("]");
            const auto key_down = [&](int sc)
            {
                return sc > 0 && std::cmp_less(sc, key_state.size()) &&
                       key_state[static_cast<std::size_t>(sc)];
            };
            const auto pad = ActivePadState(ov);
            const bool prev_held =
                key_down(prev_key) ||
                pad.buttons[static_cast<std::size_t>(psx::PadToken::LeftTrigger)];
            const bool next_held =
                key_down(next_key) ||
                pad.buttons[static_cast<std::size_t>(psx::PadToken::RightTrigger)];
            if (prev_held && !ov.prev_preset_prev_held)
            {
                CyclePreviewPreset(ov, -1);
                BuildMenuModel(ov, model);
            }
            else if (next_held && !ov.prev_preset_next_held)
            {
                CyclePreviewPreset(ov, +1);
                BuildMenuModel(ov, model);
            }
            ov.prev_preset_prev_held = prev_held;
            ov.prev_preset_next_held = next_held;
        }
        const auto& layout = ov.menu.cached_layout.layout;
        const bool compare = ov.compare_held || (in.mouse_left_down && layout &&
                                                 layout->preview.Contains(in.mouse_press_pos));
        if (compare != ov.menu.showing_before)
        {
            ov.menu.showing_before = compare;
            SwapDisplayDraft(ov);
        }
        if (compare)
        {
            return;
        }
        if (ov.compare_mode == ui::CompareMode::Split && in.mouse_left_down &&
            in.mouse_press_pos.x >= 0.0F &&
            (!layout || (!layout->panel.Contains(in.mouse_press_pos) &&
                         !layout->preview.Contains(in.mouse_press_pos))))
        {
            const ui::Rect game =
                canvas.Frame().game.Empty() ? canvas.Frame().Window() : canvas.Frame().game;
            if (game.W() > 0.0F)
            {
                SetCompareSplitX(ov, (in.mouse_pos.x - game.x0) / game.W());
                return;
            }
        }
    }
    const bool title_settings_open = ov.title_settings.opened;
    const int previous_language = ov.cfg.host.language_index ? ov.cfg.host.language_index() : 0;
    const ui::Result res = ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse, ui_theme, &sfx);
    const bool changed_view = previous_page != ov.menu.CurrentPageID();
    if (was_preview &&
        (!ov.menu.SupportsPreview() || (ov.display_before && ov.menu.tab_id != "display")))
    {
        if (ov.display_before && ov.menu.tab_id != "display" && HasUnsavedDisplayDraft(ov))
        {
            const std::string target_tab = ov.menu.tab_id;
            ov.menu.tab_id = "display";
            if (RequestExitLivePreview(ov, [&ov, target_tab]
                                       { ov.menu.SetTab(target_tab, target_tab); }))
            {
                ov.nav.RearmForTransition();
            }
            BuildMenuModel(ov, model);
            return;
        }
        FinishLivePreview(ov, false);
    }
    if (changed_view || had_dialog != ov.menu.dialog)
    {
        ov.nav.RearmForTransition();
    }
    PlayMenuResultSfx(ov, sfx, res, title_settings_open);
    if (res == ui::Result::Close)
    {
        if (RequestExitLivePreview(ov))
        {
            ov.nav.RearmForTransition();
        }
        else
        {
            CloseAllMenus(ov);
        }
    }
    else if (ov.mode != OverlayMode::MainMenu)
    {
        return;
    }
    else if (changed_view || res == ui::Result::Changed)
    {
        const bool changed_language =
            ov.cfg.host.language_index && ov.cfg.host.language_index() != previous_language;
        // Pages that own their persistence opt out of the generic settings apply step.
        if (was_preview == ov.menu.live_preview && !changed_view && !changed_language &&
            model.apply_changes_on_action)
        {
            ApplyMenuChanges(ov);
        }
        BuildMenuModel(ov, model);
    }
}

static void FocusFirstSearchResult(ui::MenuState& menu, const ui::Model& model)
{
    const auto first = std::ranges::find_if(model.sub_rows, [](const ui::Row& row)
                                            { return row.IsLink() && row.Focusable(); });
    if (first != model.sub_rows.end())
    {
        menu.FocusIndex() = static_cast<int>(first - model.sub_rows.begin());
        menu.CurrentFrame().focus_key = std::string(first->StableID());
    }
}

static std::string_view TabIconClassForIndex(std::size_t idx) noexcept
{
    constexpr std::array<std::string_view, ui::kMaxMenuTabs> kClasses = {
        "ui-tab-icon-play",  "ui-tab-icon-gameplay", "ui-tab-icon-display",
        "ui-tab-icon-audio", "ui-tab-icon-controls", "ui-tab-icon-system",
    };
    return kClasses[idx % kClasses.size()];
}

static std::string SettingsFooter(bool touch, ui::Device device,
                                  const ui::Localization& localization)
{
    const auto loc = [&localization](std::string_view key, std::string_view fallback)
    { return localization.Text(key, fallback); };
    if (touch)
    {
        return std::string(loc("menu.hint.back", "Back"));
    }
    else if (device == ui::Device::Keyboard)
    {
        return std::string("Enter: ") + std::string(loc("menu.hint.select", "Select")) +
               " | Esc: " + std::string(loc("menu.hint.back", "Back")) +
               " | Left/Right: " + std::string(loc("menu.hint.adjust", "Adjust")) +
               " | Tab: " + std::string(loc("menu.hint.category", "Category"));
    }
    else
    {
        return std::string(loc("menu.hint.confirm", "Confirm")) + ": " +
               std::string(loc("menu.hint.select", "Select")) + " | " +
               std::string(loc("menu.hint.cancel", "Cancel")) + ": " +
               std::string(loc("menu.hint.back", "Back")) +
               " | D-Pad: " + std::string(loc("menu.hint.adjust", "Adjust")) +
               " | L1/R1: " + std::string(loc("menu.hint.tabs", "Tabs"));
    }
}

static void PopulateSettingsTabs(ui::OverlaySettingsViewState& out, const ui::Model& model,
                                 const ui::MenuState& st, const ui::Layout& lay, int active_tab,
                                 ui::Vec2 mouse, const ui::Localization& localization)
{
    const int tab_count = std::min(model.tab_count, static_cast<int>(ui::kMaxMenuTabs));
    if (!model.in_subpage)
    {
        out.tabs.reserve(static_cast<std::size_t>(tab_count));
        for (int i = 0; i < tab_count; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const ui::Tab& tab = model[idx];
            out.tabs.push_back(ui::OverlaySettingsTabItem{
                .id = tab.id,
                .label = tab.name,
                .icon_class = std::string(TabIconClassForIndex(idx)),
                .active = i == active_tab,
                .focused = i == active_tab && st.in_tabs,
                .hovered = !st.dialog && lay.tabs[idx].Contains(mouse),
                .bounds = lay.tabs[idx],
            });
        }
    }
    else
    {
        if (!out.touch && active_tab < tab_count)
        {
            out.title = model[static_cast<std::size_t>(active_tab)].name;
        }
        if (!out.touch)
        {
            out.tabs.push_back(ui::OverlaySettingsTabItem{
                .id = "back",
                .label = std::string(localization.Text("menu.hint.back", "Back")),
                .icon_class = {},
                .hovered = !st.dialog && lay.back.Contains(mouse),
                .bounds = lay.back,
            });
        }
        std::array<char, 256> crumb_buf{};
        const std::string_view crumb = ui::FormatSubpageBreadcrumb(model, crumb_buf);
        out.breadcrumb = !crumb.empty() ? std::string(crumb) : model.sub_title;
    }
}

static void PopulateRowValue(ui::OverlaySettingsRowItem& item, const ui::Row& r,
                             const ui::RowBox& box, bool show_controls)
{
    if (r.kind == ui::Row::Kind::Value && r.get)
    {
        const int val = r.get();
        item.value_text = r.ValueText(val);
        item.show_arrows =
            r.enabled && show_controls && r.IsEditableValue() && r.HardMax() > r.HardMin();
        if (r.slider && !box.track.Empty() && r.max > r.min)
        {
            item.slider_fraction = core::math::Clamp(
                static_cast<float>(val - r.min) / static_cast<float>(r.max - r.min), 0.0F, 1.0F);
        }
    }
    else if (box.has_detail_text)
    {
        item.value_text = box.detail_text;
    }
    else if (r.detail)
    {
        item.value_text = r.detail();
    }
}

static void PopulateSettingsRows(ui::OverlaySettingsViewState& out, const ui::Model& model,
                                 const ui::MenuState& st, const ui::Layout& lay, int active_tab,
                                 ui::Vec2 mouse)
{
    const std::vector<ui::Row>& all_rows =
        model.in_subpage
            ? model.sub_rows
            : (active_tab < model.tab_count ? model[static_cast<std::size_t>(active_tab)].rows
                                            : model.sub_rows);
    const int focus_idx = st.CurrentFrame().focus_index;
    if (st.in_tabs && !model.in_subpage && active_tab < model.tab_count)
    {
        out.help_text = model[static_cast<std::size_t>(active_tab)].help;
    }
    else if (focus_idx >= 0 && std::cmp_less(focus_idx, all_rows.size()))
    {
        out.help_text = all_rows[static_cast<std::size_t>(focus_idx)].help;
    }

    out.rows.reserve(lay.rows.size());
    for (const ui::RowBox& box : lay.rows)
    {
        if (box.index < 0 || !std::cmp_less(box.index, all_rows.size()))
        {
            continue;
        }
        const ui::Row& r = all_rows[static_cast<std::size_t>(box.index)];
        const bool is_focused = !st.in_tabs && (box.index == focus_idx) && r.Focusable();
        const bool is_editing = is_focused && st.IsEditingRow(box.index);
        ui::OverlaySettingsRowItem item{};
        item.bounds = box.row;
        if (out.touch)
        {
            item.label_box = box.label;
            if (box.badge_right > box.label.x1 && !r.badges.empty())
            {
                item.label_box.x1 = box.badge_right;
            }
        }
        item.track = box.track;
        item.value = box.value;
        item.label = r.label;
        item.is_header = (r.kind == ui::Row::Kind::Header);
        item.is_link = r.IsLink();
        item.is_expander = (r.kind == ui::Row::Kind::Expander);
        item.expanded = r.expanded;
        item.is_value = (r.kind == ui::Row::Kind::Value);
        item.focused = is_focused;
        item.editing = is_editing;
        item.enabled = r.enabled;
        item.indent = r.indent;
        if (!r.badges.empty())
        {
            item.badge_text = r.badges.front();
        }
        const bool hovered = !st.dialog && box.row.Contains(mouse);
        PopulateRowValue(item, r, box, out.touch || is_editing || hovered);
        out.rows.push_back(std::move(item));
    }
}

static ui::OverlaySettingsViewState
BuildRmlSettingsViewState(const ui::Canvas& canvas, const ui::Model& model, const ui::MenuState& st,
                          const ui::Layout& lay, std::string_view title, float alpha,
                          ui::Device device, const ui::Localization& localization)
{
    const auto loc = [&localization](std::string_view key, std::string_view fallback)
    { return localization.Text(key, fallback); };
    ui::OverlaySettingsViewState out{};
    out.title = std::string(title);
    out.help_bar_rect = lay.help_bar;
    out.rail_rect = lay.rail;
    out.list_frame_rect = lay.list_frame;
    out.footer_rect = lay.footer;
    out.font = lay.font;
    out.row_area = lay.row_area;
    out.breadcrumb_rect = {lay.list.x0, lay.list.y0, lay.list.x1, lay.row_area.y0};
    out.scrollbar_rect = lay.scrollbar;
    out.touch = lay.touch_target > 0.0F;
    out.footer_text = SettingsFooter(out.touch, device, localization);
    out.in_subpage = model.in_subpage;
    out.in_tabs = st.in_tabs;
    out.opacity = alpha;

    const int active_tab = std::max(0, model.TabIndex(st.tab_id));
    const ui::Vec2 mouse = canvas.Input().mouse_pos;
    PopulateSettingsTabs(out, model, st, lay, active_tab, mouse, localization);
    PopulateSettingsRows(out, model, st, lay, active_tab, mouse);
    const float list_h = lay.row_area.H();
    const float rows_h = lay.content_h - out.breadcrumb_rect.H();
    if (!lay.scrollbar.Empty() && rows_h > list_h + 1.0F && list_h > 0.0F)
    {
        out.show_scrollbar = true;
        out.visible_fraction = core::math::Clamp(list_h / rows_h, 0.12F, 1.0F);
        const float max_scroll = std::max(1.0F, rows_h - list_h);
        out.scroll_fraction = core::math::Clamp(st.CurrentFrame().scroll / max_scroll, 0.0F, 1.0F);
    }

    if (st.dialog)
    {
        out.dialog_rect = lay.dialog;
        out.dialog_buttons = lay.dialog_btn;
        out.dialog_open = true;
        out.dialog_title = std::string(loc("menu.hint.confirm", "Confirm"));
        out.dialog_body = st.dialog_text;
        out.dialog_cancel_label = st.dialog_labels[0].empty()
                                      ? std::string(loc("menu.hint.cancel", "Cancel"))
                                      : st.dialog_labels[0];
        out.dialog_confirm_label = st.dialog_labels[1].empty()
                                       ? std::string(loc("menu.hint.confirm", "Confirm"))
                                       : st.dialog_labels[1];
        out.dialog_focused_btn = st.dialog_btn;
    }
    return out;
}

static bool ReadOverlayOverride(void* ctx, std::string_view path, std::string& bytes)
{
    if (path != ui::kSettingsOverlayRmlPath && path != ui::kOverlaySkinRcssPath &&
        path != ui::kConfirmModalRmlPath)
    {
        return false;
    }
    constexpr std::size_t kMaxDocumentBytes = 1024U * 1024U;
    const auto& root = *static_cast<const std::filesystem::path*>(ctx);
    auto file = core::fs::ReadTextFile(root / path, nullptr, kMaxDocumentBytes);
    if (!file || file->empty())
    {
        return false;
    }
    bytes = std::move(*file);
    return true;
}

static bool PrepareSettingsDocument(OverlayState& ov, const ui::Canvas& canvas)
{
    if (!ov.rml_texture_bridge)
    {
        ov.rml_texture_bridge = std::make_unique<ui::GameUiTextureBridge>();
    }
    const runtime::BakedUISkin* baked = ov.skin_atlas.BakedSkin();
    if (ov.rml_bound_skin != baked)
    {
        ov.rml_texture_bridge->SetBakedSkin(baked);
        ov.rml_bound_skin = baked;
    }
    if (!ov.rml_overlay_host)
    {
        ov.rml_overlay_host = std::make_unique<ui::OverlayHost>();
    }
    if (!ov.rml_overlay_host->IsInitialized())
    {
        if (!ov.cfg.dev.ui_root.empty())
        {
            ov.rml_overlay_host->SetFileLoader({&ov.cfg.dev.ui_root, &ReadOverlayOverride});
        }
        ov.rml_overlay_host->SetTextureBridge(ov.rml_texture_bridge.get());
        ov.rml_overlay_host->SetLocalization(&ov.localization);
        if (ov.rml_overlay_host->Initialize(canvas.Frame(), "settings_overlay"))
        {
            ov.rml_settings_loaded = ov.rml_overlay_host->LoadDocument(ui::kSettingsOverlayRmlPath);
        }
    }
    return ov.rml_overlay_host->IsInitialized() && ov.rml_settings_loaded;
}

static bool UseSettingsDocument(const OverlayState& ov, const ui::Model& model,
                                const ui::UITheme& theme)
{
    // Canvas owns the monochrome fallback, custom palettes and native bitmap metrics.
    return ui::IsRmlUiOverlayAvailable() && theme.HasSkin() && !theme.mod_theme_active &&
           !theme.HasGameFont() && !model.IsGridPage() && !ov.menu.Previewing() &&
           !ov.menu.search_typing;
}

static bool UpdateSettingsModel(OverlayState& ov, const ui::Canvas& canvas, ui::Model& model)
{
    const bool sharing = ov.editing_share;
    if (sharing)
    {
        EditSaveShare(ov);
    }
    const bool typing = ov.mode == OverlayMode::MainMenu && EditingSearch(ov);
    bool clicked_cancel = false;
    if (typing && canvas.Input().mouse_left_clicked)
    {
        BuildMenuModel(ov, model);
        const ui::Layout lay = ui::ComputeLayout(canvas, model, ov.menu, ActiveTheme(ov));
        clicked_cancel = lay.back.Contains(canvas.Input().mouse_pos);
    }
    const bool submitted = typing && UpdateSearchText(ov, clicked_cancel);
    const bool select_result = typing && !clicked_cancel && canvas.Input().mouse_left_clicked;
    if (select_result)
    {
        ov.menu.search_typing = false;
    }
    BuildMenuModel(ov, model);
    const OverlayMode mode_before = ov.mode;
    if (submitted)
    {
        FocusFirstSearchResult(ov.menu, model);
    }
    else if (mode_before == OverlayMode::MainMenu && (!typing || select_result) && !sharing &&
             !ov.rebind.active)
    {
        UpdateMenuFromInput(ov, canvas, model, ActiveTheme(ov));
    }
    if (ov.mode == OverlayMode::MainMenu)
    {
        ov.active_backend->SetTextInputActive(EditingSearch(ov) || ov.editing_share);
    }
    else if (mode_before == OverlayMode::MainMenu || ov.mode != OverlayMode::Hidden)
    {
        return false;
    }
    return true;
}

void DrawMainMenuShell(OverlayState& ov)
{
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    ui::Model model;
    if (!UpdateSettingsModel(ov, canvas, model))
    {
        return;
    }
    const ui::UITheme ui_theme = ActiveTheme(ov);
    const core::EnhancementPolicy policy = OverlayPolicy(ov);
    const std::string_view title = ov.localization.Text("title.settings", "Settings");
    if (policy.allow_rmlui_overlay && UseSettingsDocument(ov, model, ui_theme) &&
        PrepareSettingsDocument(ov, canvas))
    {
        ov.rml_overlay_host->SetPolicy(policy);
        ov.rml_overlay_host->SetActive(true);
        const ui::Layout lay = ui::ComputeLayout(canvas, model, ov.menu, ui_theme);
        const ui::OverlaySettingsViewState view = BuildRmlSettingsViewState(
            canvas, model, ov.menu, lay, title, ov.menu_alpha, ActiveDevice(ov), ov.localization);
        ov.rml_overlay_host->SyncSettingsOverlay(view);
        ov.rml_overlay_host->Render(*ov.active_backend, canvas.Frame(), ov.window_focused);
        return;
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(ov), ov.bindings, ov.menu_alpha, title, ui_theme);
}

namespace
{
std::vector<DynamicChoice> RadialSlotChoices()
{
    std::vector<DynamicChoice> out;
    for (const OverlayCommandInfo& info : OverlayCommandCatalog())
    {
        if (info.radial_assignable)
        {
            out.push_back({std::string(info.name), std::string(info.label)});
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!IsRadialSetting(spec))
        {
            continue;
        }
        const bool dup_cmd = std::ranges::any_of(out, [&spec](const DynamicChoice& c)
                                                 { return c.label == spec.label; });
        if (!dup_cmd)
        {
            out.push_back(
                {std::string("setting:") + std::string(spec.id), std::string(spec.label)});
        }
    }
    return out;
}

} // namespace

void RegisterOverlayDynamicChoices(DynamicChoicesRegistry& registry)
{
    registry.Register("audio.device",
                      []()
                      {
                          std::vector<DynamicChoice> out{{"", "Default"}};
                          for (std::string& name : platform::audio::AudioOut::PlaybackDevices())
                          {
                              out.push_back({name, name});
                          }
                          return out;
                      });
    constexpr std::array<std::string_view, 6> kRadialIds = {
        "radial.slot_1", "radial.slot_2", "radial.slot_3",
        "radial.slot_4", "radial.slot_5", "radial.slot_6",
    };
    for (const std::string_view id : kRadialIds)
    {
        registry.Register(id, &RadialSlotChoices);
    }
}

} // namespace ui::detail
