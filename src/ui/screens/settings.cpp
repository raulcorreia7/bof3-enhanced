#include "base/math.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/machine.h"
#include "runtime/ui_skin.h"
#include "ui/screens/console.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

std::string_view SubViewDisplayName(ui::SubViewKind kind) noexcept
{
    switch (kind)
    {
    case ui::SubViewKind::Boosters:
        return "Cheats";
    case ui::SubViewKind::Mods:
        return "Mods";
    case ui::SubViewKind::QualityOfLife:
        return "Quality of Life";
    case ui::SubViewKind::GameFixes:
        return "Game Fixes";
    default:
        return {};
    }
}

std::string BuildSubBreadcrumb(const OverlayState& ov, const ui::Model& m)
{
    if (ov.menu.sub_view == ui::SubViewKind::None ||
        ov.menu.sub_view == ui::SubViewKind::SearchSettings)
    {
        return {};
    }
    std::string trail;
    const int tab_idx = core::Clamp(ov.menu.tab, 0, std::max(0, m.tab_count - 1));
    if (tab_idx >= 0 && tab_idx < m.tab_count && !m[static_cast<std::size_t>(tab_idx)].name.empty())
    {
        trail = m[static_cast<std::size_t>(tab_idx)].name;
    }
    for (const ui::MenuState::SubViewFrame& frame : ov.menu.sub_stack)
    {
        const std::string_view fallback = SubViewDisplayName(frame.kind);
        if (fallback.empty())
        {
            continue;
        }
        const std::string_view label =
            ov.localization.Text(SubViewTextId(frame.kind) + ".label", fallback);
        if (!trail.empty())
        {
            trail += " > ";
        }
        trail.append(label);
    }
    return trail;
}

void BuildSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title.clear();
    m.sub_breadcrumb.clear();
    m.sub_rows.clear();
    switch (ov.menu.sub_view)
    {
    case ui::SubViewKind::SaveStates:
        BuildSaveStatesSubView(ov, m);
        break;
    case ui::SubViewKind::Boosters:
        BuildBoostersSubView(ov, st, m);
        break;
    case ui::SubViewKind::PartyEditor:
        BuildPartyEditorSubView(ov, m);
        break;
    case ui::SubViewKind::GamepadBindings:
    case ui::SubViewKind::KeyboardBindings:
        BuildBindingsSubView(ov, ov.menu.sub_view == ui::SubViewKind::GamepadBindings, m);
        break;
    case ui::SubViewKind::MemoryCards:
        BuildMemoryCardsSubView(ov, st, m);
        break;
    case ui::SubViewKind::Mods:
        BuildModsSubView(ov, m);
        break;
    case ui::SubViewKind::ModStore:
        BuildModStoreSubView(ov, m);
        break;
    case ui::SubViewKind::RadialSlots:
        m.sub_title = "Quick Wheel";
        AppendSectionRows(m.sub_rows, st, "radial", false, &ov.dynamic_choices);
        break;
    case ui::SubViewKind::SearchSettings:
        BuildSearchSubView(ov, st, m);
        break;
    case ui::SubViewKind::StickSettings:
        m.sub_title = "Sticks & Triggers";
        AddStickSliders(ov, m.sub_rows);
        break;
    default:
        BuildCategorySubView(ov, st, m);
        break;
    }
    m.sub_title =
        std::string(ov.localization.Text(SubViewTextId(ov.menu.sub_view) + ".label", m.sub_title));
    m.sub_breadcrumb = BuildSubBreadcrumb(ov, m);
}

void LocalizeSubView(const OverlayState& ov, ui::Model& model)
{
    if (!model.sub_title.empty() && ov.menu.sub_view != ui::SubViewKind::SearchSettings)
    {
        const std::string key = SubViewTextId(ov.menu.sub_view) + ".label";
        const auto title = ov.localization.Text(key, {});
        if (!title.empty())
        {
            model.sub_title.assign(title);
        }
    }
    if (ov.localization.HasTranslations())
    {
        LocalizeSettingRows(ov.localization, model.sub_rows);
    }
}

}

void OpenConfigFolder(OverlayState& ov)
{
    const std::filesystem::path dir =
        !ov.cfg.settings_file.empty() ? ov.cfg.settings_file.parent_path() : ov.cfg.save_dir;
    if (!dir.empty() && !frontend::OpenDirectoryUrl(dir))
    {
        PushToast(ov, "Could not open config folder", theme::kDanger);
    }
}

void EnsureSkinAtlasLoaded(OverlayState& ov)
{
    ov.skin_idle_sec = 0.0F;
    if (ov.skin_atlas.Loaded() || ov.skin_atlas.Attempted())
    {
        return;
    }
    const std::filesystem::path base = !ExecutableDir().empty() ? ExecutableDir() : ov.cfg.data_dir;
    const machine::IUiSkinProvider* provider =
        ov.cfg.game != nullptr ? ov.cfg.game->ui_skin : nullptr;
    (void)ov.skin_atlas.EnsureLoaded(ov.active_backend, ov.cfg.disc, provider,
                                     base.empty() ? std::filesystem::path{} : (base / "cache"));
}

void TickSkinIdleEviction(OverlayState& ov, float dt_sec)
{
    constexpr float kSkinIdleReleaseSec = 30.0F;
    if (!ov.skin_atlas.Loaded())
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const Settings* st = ov.cfg.settings;
    const bool busy = ov.mode != OverlayMode::Hidden || !ov.toasts.empty() ||
                      !ov.cfg.initial_surface.empty() ||
                      (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display));
    if (busy)
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    ov.skin_idle_sec += dt_sec;
    if (ov.skin_idle_sec >= kSkinIdleReleaseSec)
    {
        ov.skin_atlas.Release(ov.active_backend);
        ov.skin_idle_sec = 0.0F;
    }
}

void PlayUiSfx(OverlayState& ov, machine::SkinSfxId id)
{
    const Settings* st = ov.cfg.settings;
    if (!ov.skin_atlas.Loaded() || ov.cfg.offscreen ||
        (st != nullptr && (st->muted || st->mute_output)))
    {
        return;
    }
    ov.skin_atlas.PlaySfx(ov.cfg.audio, id,
                          st != nullptr ? core::Clamp(st->volume * st->sfx_volume, 0.0F, 1.0F)
                                        : 1.0F);
}

theme::UiTheme ActiveTheme(const OverlayState& ov)
{
    if (const auto mod = theme::ActiveModTheme())
    {
        return *mod;
    }
    return theme::MakeGameTheme(&ov.skin_atlas, true, ov.ui_anim_sec);
}

struct MenuTabDef
{
    const char* id;
    const char* name;
    const char* help;
    void (*build)(OverlayState&, Settings&, ui::Tab&);
};

constexpr std::array<MenuTabDef, ui::kMaxMenuTabs> kMenuTabs = {{
    {"play", "Play", "Resume, quick save/load, rewind, soft reset and exit.", AddPlayTab},
    {"game", "Gameplay", "Pacing, saves, memory cards, fixes, mods, language and system.",
     AddGameplayTab},
    {"display", "Display", "Fullscreen, look preset, widescreen, rendering, filters and HUD.",
     AddDisplayTab},
    {"sound", "Sound", "Volume sliders, output device, latency and focus audio behavior.",
     AddSoundTab},
    {"controls", "Controls", "Button prompt style, bindings, stick tuning and radial slots.",
     AddControlsTab},
    {"developer", "Developer", "Debug console, log verbosity, VRAM inspection, and diagnostics.",
     AddDeveloperTab},
}};

void BuildMenuModel(OverlayState& ov, ui::Model& model)
{
    static Settings s_fallback;
    Settings& st = ov.cfg.settings != nullptr ? *ov.cfg.settings : s_fallback;
    if ((ov.menu.sub_view == ui::SubViewKind::Mods ||
         ov.menu.sub_view == ui::SubViewKind::ModStore) &&
        !CanManageMods(ov))
    {
        ov.menu.ShowSubView(ui::SubViewKind::None);
    }
    model.localization = &ov.localization;
    model.vanilla = ov.cfg.vanilla;
    model.tab_count = st.developer_mode ? static_cast<int>(ui::kMaxMenuTabs)
                                        : static_cast<int>(ui::kDefaultMenuTabs);
    model.open_search = [&ov]()
    {
        ov.menu.ShowSubView(ui::SubViewKind::SearchSettings);
        ov.menu.search_typing = !ov.last_input_gamepad;
    };
    for (int i = 0; i < model.tab_count; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const auto key = std::string("tab.") + kMenuTabs[idx].id;
        model[idx].name = ov.localization.Text(key + ".label", kMenuTabs[idx].name);
        model[idx].help = ov.localization.Text(key + ".help", kMenuTabs[idx].help);
        model[idx].rows.clear();
        kMenuTabs[idx].build(ov, st, model[idx]);
        if (ov.localization.HasTranslations())
        {
            LocalizeSettingRows(ov.localization, model[idx].rows);
        }
    }
    BuildSubView(ov, st, model);
    LocalizeSubView(ov, model);
}

void ApplyMenuChanges(OverlayState& ov)
{
    if (ov.cfg.cheats != nullptr && ov.cfg.settings != nullptr)
    {
        if (AssistsLocked(ov))
        {
            ov.cfg.cheats->SetHardcoreLocked(true);
        }
        else
        {
            ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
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
    const int style = ov.cfg.settings != nullptr ? ov.cfg.settings->glyph_style : 0;
    return style >= 1 && std::cmp_less_equal(style, kForced.size())
               ? kForced[static_cast<std::size_t>(style - 1)]
               : ov.pad_device;
}

ui::Rect GameViewportRect(const ui::Vec2& disp, float dpi, SDL_Window* window)
{
    ui::Rect game_rect{0.0F, 0.0F, disp.x, disp.y};
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    if (vp.w <= 0 || vp.h <= 0)
    {
        return game_rect;
    }
    float sx = dpi > 0.0F ? dpi : 1.0F;
    float sy = sx;
    if (window != nullptr && disp.x > 0.0F && disp.y > 0.0F)
    {
        int px_w = 0;
        int px_h = 0;
        SDL_GetWindowSizeInPixels(window, &px_w, &px_h);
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

ui::Rect WindowSafeArea(ui::Vec2 disp, const frontend::SafeFraction& f)
{
    return ui::Rect{f.x0 * disp.x, f.y0 * disp.y, f.x1 * disp.x, f.y1 * disp.y};
}

ui::UiFrame CurrentFrame(const OverlayState& ov)
{
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    const float dpi = ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F;
    return ui::MakeFrame(disp, dpi, GameViewportRect(disp, dpi, ov.window),
                         WindowSafeArea(disp, frontend::WindowSafeFraction()));
}

void ExecuteSoftReset(OverlayState& ov)
{
    if (!ov.cfg.reset_machine)
    {
        return;
    }
    if (machine::Machine* next = ov.cfg.reset_machine(); next != nullptr)
    {
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->Flush();
            ov.cfg.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Soft Reset failed", theme::kDanger);
}

void ExecuteReturnToTitle(OverlayState& ov)
{
    const auto reset = ov.cfg.reset_to_title ? ov.cfg.reset_to_title : ov.cfg.reset_machine;
    if (!reset)
    {
        return;
    }
    if (machine::Machine* next = reset(); next != nullptr)
    {
        next->SetSkipLogo(true);
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->Flush();
            ov.cfg.audio->ArmSmoothRamp();
        }
        ClearRewindHistory(ov, 0U);
        CloseAllMenus(ov);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Return to title failed", theme::kDanger);
}

void OpenSoftResetDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, OverlayTab::Play);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
    ov.menu.dialog_run = [&ov] { DispatchCommand(ov, OverlayCommand::SoftReset); };
}

void OpenReturnToTitleDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, OverlayTab::Play);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Return to the title screen? Unsaved progress is lost.";
    ov.menu.dialog_run = [&ov] { DispatchCommand(ov, OverlayCommand::ReturnToTitle); };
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
        CloseAllMenus(ov);
        return;
    }
    ui::DrawConsole(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.console, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

void OpenPocketGuide(OverlayState& ov)
{
    EnsureSkinAtlasLoaded(ov);
    std::vector<std::filesystem::path> dirs;
    if (!ov.cfg.guides_dir.empty())
    {
        dirs.push_back(ov.cfg.guides_dir);
    }
    const std::filesystem::path& data_dir = OverlayDataDir(ov);
    if (!data_dir.empty())
    {
        dirs.push_back(data_dir / "guides");
    }
    if (!ov.cfg.settings_file.empty())
    {
        const std::filesystem::path cfg_dir = ov.cfg.settings_file.parent_path();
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
    std::filesystem::path bookmarks = ov.cfg.guide_bookmarks_file;
    if (bookmarks.empty() && !data_dir.empty())
    {
        bookmarks = data_dir / "guide_bookmarks.toml";
    }
    ov.pocket_guide.Open(std::move(dirs), std::move(bookmarks));
    SetMode(ov, OverlayMode::PocketGuide);
    if (ov.active_backend != nullptr)
    {
        ov.pocket_guide.last_mouse = ov.active_backend->Input().mouse_pos;
        ov.active_backend->SetTextInputActive(ov.pocket_guide.search_active);
    }
}

void DrawPocketGuideMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::PocketGuide || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const theme::UiTheme ui_theme = ActiveTheme(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel, in.mouse_press_pos};
    machine::SkinSfxId sfx = machine::SkinSfxId::Count;
    const bool close =
        ui::UpdatePocketGuide(canvas, ov.pocket_guide, ov.active_backend->ConsumeTextInput(),
                              ov.nav_fired, mouse, ui_theme, &sfx);
    if (sfx != machine::SkinSfxId::Count)
    {
        PlayUiSfx(ov, sfx);
    }
    if (close)
    {
        CloseAllMenus(ov);
        return;
    }
    ov.active_backend->SetTextInputActive(ov.pocket_guide.search_active);
    ui::DrawPocketGuide(canvas, ov.pocket_guide, ActiveDevice(ov), ov.bindings, ui_theme);
}

static void PlayMenuResultSfx(OverlayState& ov, machine::SkinSfxId sfx, ui::Result result,
                              bool title_settings_open)
{
    const bool title_close =
        title_settings_open && (result == ui::Result::Close || ov.mode == OverlayMode::Hidden);
    if (sfx != machine::SkinSfxId::Count && !title_close)
    {
        PlayUiSfx(ov, sfx);
    }
}

static void UpdateMenuFromInput(OverlayState& ov, const ui::Canvas& canvas, ui::Model& model,
                                const theme::UiTheme& ui_theme)
{
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel, in.mouse_press_pos};
    machine::SkinSfxId sfx = machine::SkinSfxId::Count;
    const auto previous_view = ov.menu.sub_view;
    const bool had_dialog = ov.menu.dialog;
    const bool title_settings_open = ov.title_settings.opened;
    const int previous_language = ov.cfg.language_index ? ov.cfg.language_index() : 0;
    const ui::Result res = ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse, ui_theme, &sfx);
    const bool changed_view = previous_view != ov.menu.sub_view;
    if (changed_view || had_dialog != ov.menu.dialog)
    {
        ov.nav.Rearm();
    }
    PlayMenuResultSfx(ov, sfx, res, title_settings_open);
    if (res == ui::Result::Close)
    {
        CloseAllMenus(ov);
    }
    else if (changed_view || res == ui::Result::Changed)
    {
        const bool changed_language =
            ov.cfg.language_index && ov.cfg.language_index() != previous_language;
        // Language selection handles its own persistence.
        if (!changed_view && !changed_language && previous_view != ui::SubViewKind::Mods &&
            previous_view != ui::SubViewKind::ModStore)
        {
            ApplyMenuChanges(ov);
        }
        BuildMenuModel(ov, model);
    }
}

static void FocusFirstSearchResult(ui::MenuState& menu, const ui::Model& model)
{
    const auto first = std::ranges::find(model.sub_rows, ui::Row::Kind::Value, &ui::Row::kind);
    if (first != model.sub_rows.end())
    {
        menu.sub_focus = static_cast<int>(first - model.sub_rows.begin());
    }
}

void DrawMainMenuShell(OverlayState& ov)
{
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    const bool typing = ov.mode == OverlayMode::MainMenu && EditingSearch(ov);
    ui::Model model;
    bool clicked_cancel = false;
    if (typing && canvas.Input().mouse_left_clicked)
    {
        BuildMenuModel(ov, model);
        const ui::Layout lay = ui::ComputeLayout(canvas, model, ov.menu, ActiveTheme(ov));
        clicked_cancel = lay.back.Contains(canvas.Input().mouse_pos);
    }
    const bool submitted = typing && UpdateSearchText(ov, clicked_cancel);
    BuildMenuModel(ov, model);
    if (submitted)
    {
        FocusFirstSearchResult(ov.menu, model);
    }
    else if (ov.mode == OverlayMode::MainMenu && !typing)
    {
        UpdateMenuFromInput(ov, canvas, model, ActiveTheme(ov));
    }
    if (ov.mode == OverlayMode::MainMenu)
    {
        ov.active_backend->SetTextInputActive(EditingSearch(ov));
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(ov), ov.bindings, ov.menu_alpha,
             ov.localization.Text("title.settings", "Settings"), ActiveTheme(ov));
}

}
