#include "../test_util.h"
#include "engine/cheats/cheats.h"
#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/diagnostics/metrics.h"
#include "engine/features/registry.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/api/events.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/window/sdl_convert.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/mod_menu_contributor.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/dev_hud.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/mod_theme.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/skin_atlas.h"
#include "engine/ui/toolkit/theme.h"
#include "overlay_ui_test_common.h"
#include "psx/memcard/memcard.h"
#include "sdk/runtime/gameplay.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{

std::optional<std::size_t> FindRowByID(const std::vector<ui::Row>& rows, std::string_view id)
{
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        if (rows[i].id == id)
        {
            return i;
        }
    }
    return std::nullopt;
}

const ui::Row* FindRow(const std::vector<ui::Row>& rows, std::string_view id)
{
    const auto index = FindRowByID(rows, id);
    return index ? &rows[*index] : nullptr;
}

#ifdef ENGINE_MOD_MANAGER
void TestModSettingsPage()
{
    modding::Manifest info;
    InnSettings(info);
    int value = 0;
    bool rest = false;
    OverlayState ov;
    ov.cfg.mods.count = [] { return std::size_t{1}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string("Inn"); };
    ov.cfg.mods.info = [&](std::size_t) { return &info; };
    ov.cfg.mods.enabled = [](std::size_t) { return true; };
    ov.cfg.mods.toggle = [](std::size_t) { return false; };
    ov.cfg.mods.setting = [&](std::size_t, std::size_t) { return value; };
    ov.cfg.mods.set_setting = [&](std::size_t, std::size_t, int v)
    {
        value = v;
        return true;
    };
    ov.cfg.mods.action = [&](std::size_t, std::size_t s) { rest = s == 2; };
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "gameplay");
    ui::detail::NavigateMenuPage(ov, "system.mods");
    FocusSubRowByPad(canvas, ov, "Configure Inn");
    StepMenuPad(canvas, ov, kOk);
    FocusSubRowByPad(canvas, ov, "Rules");
    StepMenuPad(canvas, ov, kOk);
    FocusSubRowByPad(canvas, ov, "Free rest");
    StepMenuPad(canvas, ov, kR);
    CHECK(value == 0);
    StepMenuPad(canvas, ov, kOk);
    CHECK(value == 1);
    FocusSubRowByPad(canvas, ov, "Rest");
    StepMenuPad(canvas, ov, kOk);
    CHECK(rest);
    gui.End();
}

struct ModContributorFixture
{
    OverlayState ov;
    Settings settings;
    modding::Manifest alpha;
    modding::Manifest beta;
    std::array<bool, 2> enabled{true, true};
    std::array<std::array<int, 8>, 2> values{};
    std::size_t count = 2U;
    std::array<const modding::Manifest*, 2> infos{&alpha, &beta};
};

void AddModSetting(modding::Manifest& manifest, std::string_view text)
{
    CHECK(modding::AppendSetting(manifest, text));
}

void ConfigureModContributorToggle(ModContributorFixture& fx)
{
    fx.ov.cfg.mods.enabled = [&fx](std::size_t i) { return i < 2U && fx.enabled[i]; };
    fx.ov.cfg.mods.toggle = [&fx](std::size_t i)
    {
        if (i >= 2U)
        {
            return false;
        }
        fx.enabled[i] = !fx.enabled[i];
        return true;
    };
}

void ConfigureModContributorValues(ModContributorFixture& fx)
{
    fx.ov.cfg.mods.setting = [&fx](std::size_t i, std::size_t s)
    { return i < 2U && s < 8U ? fx.values[i][s] : 0; };
    fx.ov.cfg.mods.set_setting = [&fx](std::size_t i, std::size_t s, int value)
    {
        if (i >= 2U || s >= 8U)
        {
            return false;
        }
        fx.values[i][s] = value;
        return true;
    };
    fx.ov.cfg.mods.reset_settings = [](std::size_t) {};
    fx.ov.cfg.mods.action = [](std::size_t, std::size_t) {};
}

void ConfigureModContributor(ModContributorFixture& fx)
{
    fx.ov.cfg.host.settings = &fx.settings;
    fx.ov.cfg.mods.count = [&fx] { return fx.count; };
    fx.ov.cfg.mods.name = [](std::size_t i) { return i == 0U ? "Alpha Mod" : "Beta Mod"; };
    fx.ov.cfg.mods.help = [](std::size_t i) { return i == 0U ? "Alpha help" : "Beta help"; };
    fx.ov.cfg.mods.info = [&fx](std::size_t i) { return i < 2U ? fx.infos[i] : nullptr; };
    ConfigureModContributorToggle(fx);
    ConfigureModContributorValues(fx);
}

void FillAlphaBaseSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="local"
type="toggle"
label="Alpha Local"
default=false)");
    AddModSetting(fx.alpha, R"(key="audio_toggle"
type="toggle"
label="Alpha Audio Row"
default=false
placement="page:audio"
section="Mod Extras"
order=5
help="Alpha audio help")");
    AddModSetting(fx.alpha, R"(key="page_tools"
type="page"
label="Alpha Tools"
help="Alpha tools help"
placement="tab:audio"
section="Mod Extras"
order=10)");
}

void FillAlphaToolSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="child_row"
type="toggle"
label="Arcane Child"
default=false
parent="page_tools"
order=1)");
    AddModSetting(fx.alpha, R"(key="hidden_row"
type="toggle"
label="Hidden Row"
default=false
parent="page_tools"
visible_when={local=true}
order=2)");
    AddModSetting(fx.alpha, R"(key="disabled_row"
type="toggle"
label="Disabled Row"
default=false
placement="page:audio"
enabled_when={audio_toggle=true}
section="Mod Extras"
order=2)");
}

void FillAlphaAdvancedSettings(ModContributorFixture& fx)
{
    AddModSetting(fx.alpha, R"(key="privileged"
type="toggle"
label="Privileged Row"
default=false
placement="page:system.updates"
order=1)");
    AddModSetting(fx.alpha, R"(key="subpage"
type="page"
label="Alpha Subpage"
help="Alpha subpage help"
parent="page_tools"
order=20)");
}

void FillAlphaContributorManifest(ModContributorFixture& fx)
{
    FillAlphaBaseSettings(fx);
    FillAlphaToolSettings(fx);
    FillAlphaAdvancedSettings(fx);
}

void FillBetaContributorManifest(ModContributorFixture& fx)
{
    AddModSetting(fx.beta, R"(key="local"
type="toggle"
label="Beta Local"
default=false)");
    AddModSetting(fx.beta, R"(key="audio_toggle"
type="toggle"
label="Beta Audio Row"
default=false
placement="menu_group:audio"
section="Mod Extras"
order=5
help="Beta audio help")");
    AddModSetting(fx.beta, R"(key="page_tools"
type="page"
label="Beta Tools"
help="Beta tools help"
placement="page:display"
order=2)");
    AddModSetting(fx.beta, R"(key="beta_child"
type="toggle"
label="Beta Child"
default=false
parent="page_tools"
order=1)");
}

void FillModContributorManifests(ModContributorFixture& fx)
{
    FillAlphaContributorManifest(fx);
    FillBetaContributorManifest(fx);
}

ui::MenuContext ModContributorContext(ModContributorFixture& fx)
{
    ui::MenuContext ctx;
    ctx.settings = &fx.settings;
    ctx.localization = &fx.ov.localization;
    ctx.choices = &fx.ov.dynamic_choices;
    ctx.overlay = &fx.ov;
    ctx.conditions.mods_manageable = true;
    return ctx;
}

void CheckUpdatesAndModRootPages(const ui::PageRegistry& registry, ui::MenuContext& ctx)
{
    auto& updater = ctx.overlay->cfg.updater;
    updater = {};
    const auto unavailable = registry.BuildPage("system.updates", ctx);
    CHECK(FindRow(unavailable.rows, "action:updates_check") == nullptr);
    updater.check_async = [] {};
    updater.apply_now_async = [] {};
    updater.stage_next_launch_async = [] {};
    updater.verify_files_async = [] {};
    updater.force_reinstall_async = [] {};
    const ui::BuiltPage updates = registry.BuildPage("system.updates", ctx);
    CHECK(FindRow(updates.rows, "mod.setting.0.6") == nullptr);
    CHECK(FindRow(updates.rows, "updates.channel_selector") != nullptr);
    CHECK(FindRow(updates.rows, "updates.status") != nullptr);
    CHECK(FindRow(updates.rows, "action:updates_check") != nullptr);
    CHECK(FindRow(updates.rows, "action:updates_apply_now") != nullptr);
    CHECK(FindRow(updates.rows, "action:updates_stage_next_launch") != nullptr);
    CHECK(FindRow(updates.rows, "action:updates_clear_skip") == nullptr);
    CHECK(FindRow(updates.rows, "action:updates_force_reinstall") == nullptr);
    CHECK(FindRow(updates.rows, "action:updates_verify_files") == nullptr);
    ui::MenuContext updates_adv_ctx = ctx;
    updates_adv_ctx.expander_open = [](std::string_view key, bool fallback)
    { return key == "system.updates:advanced" ? true : fallback; };
    const ui::BuiltPage updates_adv = registry.BuildPage("system.updates", updates_adv_ctx);
    CHECK(FindRow(updates_adv.rows, "action:updates_verify_files") != nullptr);
    CHECK(FindRow(updates_adv.rows, "action:updates_force_reinstall") != nullptr);
    const ui::Row* version_row = FindRow(updates.rows, "updates.version");
    CHECK(version_row != nullptr);
    if (version_row != nullptr)
    {
        const core::BuildInfo& build = core::GetBuildInfo();
        CHECK(version_row->label.find(core::FormatDisplayVersion(
                  build.version, build.git_commit)) != std::string::npos);
    }
    const ui::BuiltPage root = registry.BuildPage("mod.0", ctx);
    CHECK(FindRow(root.rows, "mod.toggle.0") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.0") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.6") != nullptr);
    CHECK(FindRow(root.rows, "mod.setting.0.1") == nullptr);
}

void CheckPlacedAudioAndCollision(const ui::PageRegistry& registry, ui::MenuContext& ctx)
{
    const ui::BuiltPage audio = registry.BuildPage("audio", ctx);
    const auto index_of = [&](std::string_view id)
    {
        const auto index = FindRowByID(audio.rows, id);
        CHECK(index.has_value());
        return index.value_or(audio.rows.size());
    };
    const std::size_t disabled = index_of("mod.setting.0.5.disabled");
    const std::size_t alpha_row = index_of("mod.setting.0.1");
    const std::size_t alpha_page = index_of("link:mod.0.page.page_tools");
    const std::size_t beta_row = index_of("mod.setting.1.1");
    const std::size_t header_alpha = index_of("mod.section.0.0.group");
    const std::size_t header_beta = index_of("mod.section.1.0.group");
    CHECK((header_alpha < disabled && disabled < alpha_row && alpha_row < alpha_page &&
           alpha_page < header_beta && header_beta < beta_row));
    CHECK(!FindRowByID(audio.rows, "mod.setting.0.4"));
    CHECK(FindRow(audio.rows, "mod.setting.0.5.disabled")->label == "Disabled Row (disabled)");
    CHECK(FindRow(audio.rows, "mod.setting.0.1")->help == "Alpha audio help");
    CHECK(FindRow(audio.rows, "link:mod.0.page.page_tools")->help == "Alpha tools help");
    const ui::PageSpec* alpha_tools = registry.FindPage("mod.0.page.page_tools");
    const ui::PageSpec* beta_tools = registry.FindPage("mod.1.page.page_tools");
    const ui::PageSpec* alpha_sub = registry.FindPage("mod.0.page.subpage");
    CHECK((alpha_tools && alpha_tools->parent_id == "audio" && alpha_tools->tab_id == "audio"));
    CHECK((beta_tools && beta_tools->parent_id == "display" && beta_tools->tab_id == "display"));
    CHECK((alpha_sub && alpha_sub->parent_id == "mod.0.page.page_tools" &&
           alpha_sub->tab_id == "audio"));
    const ui::BuiltPage tools = registry.BuildPage("mod.0.page.page_tools", ctx);
    CHECK(FindRow(tools.rows, "mod.setting.0.3") != nullptr);
    CHECK(FindRow(tools.rows, "mod.setting.0.4") == nullptr);
    CHECK(FindRow(tools.rows, "link:mod.0.page.subpage") != nullptr);
    CheckUpdatesAndModRootPages(registry, ctx);
}

void CheckModVisibilityDisableAndRemoval(ModContributorFixture& fx)
{
    ui::MenuContext ctx = ModContributorContext(fx);
    fx.values[0][0] = 1;
    fx.values[0][1] = 1;
    ui::PageRegistry visible = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    const ui::BuiltPage tools = visible.BuildPage("mod.0.page.page_tools", ctx);
    CHECK(FindRow(tools.rows, "mod.setting.0.4") != nullptr);
    const ui::BuiltPage audio = visible.BuildPage("audio", ctx);
    CHECK(FindRow(audio.rows, "mod.setting.0.5.disabled") == nullptr);
    CHECK(FindRow(audio.rows, "mod.setting.0.5") != nullptr);
    fx.values[0][0] = 0;
    fx.values[0][1] = 0;

    fx.enabled[0] = false;
    ui::PageRegistry disabled = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    const ui::BuiltPage muted_audio = disabled.BuildPage("audio", ctx);
    CHECK(FindRow(muted_audio.rows, "mod.setting.0.1") == nullptr);
    CHECK(FindRow(muted_audio.rows, "link:mod.0.page.page_tools") == nullptr);
    const ui::BuiltPage root = disabled.BuildPage("mod.0", ctx);
    CHECK(FindRow(root.rows, "mod.toggle.0") != nullptr);
    const auto* staged = FindRow(root.rows, "mod.setting.0.0");
    CHECK(staged != nullptr);
    if (!staged)
    {
        return;
    }
    staged->set(1);
    CHECK((!fx.enabled[0] && fx.values[0][0] == 1));
    staged->set(0);
    CHECK(!disabled.IsPageVisible(*disabled.FindPage("mod.0.page.page_tools"), ctx));
    CHECK(disabled.FindPage("mod.1.page.page_tools") != nullptr);
    fx.enabled[0] = true;

    fx.count = 1U;
    ui::PageRegistry removed = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    CHECK(removed.FindPage("mod.1") == nullptr);
    CHECK(removed.FindPage("mod.1.page.page_tools") == nullptr);
    const ui::BuiltPage mods = removed.BuildPage("system.mods", ctx);
    Gui gui;
    constexpr Vec2 kSize{1280.0F, 720.0F};
    gui.Begin(kSize);
    const Canvas canvas(gui.backend.get(), MakeFrame(kSize, 1.0F, {}));
    ui::detail::OpenMenuOnTab(fx.ov, "system");
    ui::detail::NavigateMenuPage(fx.ov, "system.mods");
    Model model;
    ui::detail::BuildMenuModel(fx.ov, model);
    const Layout layout = ComputeLayout(canvas, model, fx.ov.menu);
    const auto box = std::ranges::find_if(
        layout.rows, [&](const RowBox& row)
        { return model.sub_rows.at(static_cast<std::size_t>(row.index)).id == "mod.toggle.0"; });
    CHECK(box != layout.rows.end());
    if (box != layout.rows.end())
    {
        const auto pill = box->value;
        const Vec2 point{std::midpoint(pill.x0, pill.x1), std::midpoint(pill.y0, pill.y1)};
        const Mouse click{.pos = point, .clicked = true, .press_pos = point};
        CHECK(Update(canvas, model, fx.ov.menu, 0U, click) == Result::Changed);
        CHECK((!fx.enabled[0] && OnPage(fx.ov.menu, "system.mods")));
        ui::detail::BuildMenuModel(fx.ov, model);
        CHECK(Update(canvas, model, fx.ov.menu, 0U, click) == Result::Changed);
        CHECK(fx.enabled[0]);
    }
    gui.End();
    CHECK(FindRow(mods.rows, "link:mod.0") != nullptr);
    CHECK(FindRow(mods.rows, "link:mod.1") == nullptr);
    const ui::BuiltPage display = removed.BuildPage("display", ctx);
    CHECK(FindRow(display.rows, "link:mod.1.page.page_tools") == nullptr);
}

void TestModPlacementContributions()
{
    ModContributorFixture fx;
    ConfigureModContributor(fx);
    FillModContributorManifests(fx);
    ui::MenuContext ctx = ModContributorContext(fx);
    ui::ModMenuContributor contributor(fx.ov);
    CHECK(contributor.ID() == "mods");
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(fx.ov, ctx);
    CheckPlacedAudioAndCollision(registry, ctx);
    const std::vector<ui::SearchHit> hits = registry.Search("Alpha audio help", ctx);
    CHECK(std::ranges::any_of(hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "audio" && hit.title == "Alpha Mod"; }));
    CheckModVisibilityDisableAndRemoval(fx);
    fx.count = 2U;
    CheckPlacedAudioAndCollision(ui::detail::BuildOverlayPageRegistry(fx.ov, ctx), ctx);
}

#endif

void TestInternalsModDisclosure()
{
    bool enabled = false;
    bool accepted = false;
    modding::Manifest info;
    info.internals = {"party.gold"};
    OverlayState ov;
    ov.cfg.mods.count = [] { return std::size_t{1}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string("Internals Mod"); };
    ov.cfg.mods.enabled = [&](std::size_t) { return enabled; };
    ov.cfg.mods.toggle = [&](std::size_t) { return accepted && (enabled = !enabled, true); };
    ov.cfg.mods.info = [&](std::size_t) { return &info; };
    ov.cfg.mods.needs_consent = [&](std::size_t) { return !accepted; };
    ov.cfg.mods.consent = [&](std::size_t) { return accepted = true; };

    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "system");
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    StepMenuPad(canvas, ov, kOk);
    FocusSubRowByPad(canvas, ov, "Internals Mod");
    StepMenuPad(canvas, ov, kOk);
    CHECK((ov.menu.dialog && !accepted && !enabled));
    CHECK(ov.menu.dialog_text.find("internal data") != std::string::npos);
    StepMenuPad(canvas, ov, kBack);
    CHECK((!ov.menu.dialog && !accepted && !enabled));
    StepMenuPad(canvas, ov, kOk);
    ov.menu.dialog_btn = 1;
    StepMenuPad(canvas, ov, kOk);
    CHECK((accepted && enabled));
    gui.End();
}

void TestModsMenuAvailability()
{
    OverlayState ov;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((!HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabGameplay], "Mods") &&
           !HasRowLabel(model[kTabSystem], "Mods")));

    ov.cfg.mods.count = [] { return std::size_t{0}; };
    ov.cfg.mods.name = [](std::size_t /*index*/) { return std::string{}; };
    ov.cfg.mods.enabled = [](std::size_t /*index*/) { return false; };
    ov.cfg.mods.toggle = [](std::size_t /*index*/) { return false; };
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "system");
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Mods");
    const auto* empty = FindRow(model.sub_rows, "empty:No mods installed");
    CHECK(empty != nullptr);
    if (!empty)
    {
        return;
    }
    CHECK((empty->label == "No mods installed" && !empty->Focusable()));
    CHECK((empty->help.contains(".zip") && empty->help.contains(".pk4")));
    const auto* summary = FindRow(model.sub_rows, "mods.summary");
    CHECK((summary && summary->label == "0 Active / 0 Installed"));

    ov.cfg.host.vanilla = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK((!HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabGameplay], "Mods")));
    CHECK((!ov.menu.HasSubPage() && model.sub_rows.empty()));
    gui.End();
}

void TestEmptyPaneNavigation()
{
    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    Gui gui;
    gui.Begin(kSize);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}), &probe);
    const auto bindings = DefaultKeybindings();
    MenuFixture fx;
    fx.model.sub_rows.push_back(ui::Header("No mods installed"));
    ui::MenuState st;
    SetTabFocus(st, kTabPlay, 2);

    constexpr std::array kCases = {
        std::pair<std::string_view, ui::Device>{"system.mods", ui::Device::Keyboard},
        std::pair<std::string_view, ui::Device>{"display.filters", ui::Device::PlayStation},
    };
    fx.model.in_subpage = true;
    for (const auto& [pane, device] : kCases)
    {
        ShowTestPage(st, pane);
        const auto layout = ui::ComputeLayout(canvas, fx.model, st);
        CHECK((!layout.back.Empty() && layout.focused_rect.Empty()));
        probe.items.clear();
        ui::Draw(canvas, fx.model, st, device, bindings, 1.0F, "Menu");
        CHECK(std::ranges::count(probe.items, "hint-label", &ui::ProbeItem::name) == 1);

        CHECK(ui::Update(canvas, fx.model, st, kD, {}) == ui::Result::None);
        CHECK(ui::Update(canvas, fx.model, st, kOk, {}) == ui::Result::None);
        CHECK((OnPage(st, pane) && st.FocusIndex() == 0));
        CHECK(ui::Update(canvas, fx.model, st, kL, {}) == ui::Result::None);
        CHECK((!st.HasSubPage() && TabFocus(st, kTabPlay) == 2));

        ShowTestPage(st, pane);
        CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::None);
        CHECK((!st.HasSubPage() && TabFocus(st, kTabPlay) == 2));

        ShowTestPage(st, pane);
        const ui::Mouse back{.pos = {layout.back.x0 + 1.0F, layout.back.y0 + 1.0F},
                             .clicked = true};
        CHECK(ui::Update(canvas, fx.model, st, 0U, back) == ui::Result::None);
        CHECK((!st.HasSubPage() && TabFocus(st, kTabPlay) == 2));
        fx.model.sub_rows.clear();
    }
    gui.End();
}

void ConfigureTestMod(OverlayConfig& cfg, Settings& settings, bool& enabled, int& applied)
{
    cfg.mods.count = [] { return std::size_t{1}; };
    cfg.mods.name = [](std::size_t) { return std::string("Test Profile"); };
    cfg.mods.help = [](std::size_t) { return std::string("Changes video settings."); };
    cfg.mods.enabled = [&](std::size_t) { return enabled; };
    cfg.mods.toggle = [&](std::size_t)
    {
        enabled = !enabled;
        settings.motion_interpolation = enabled ? 1 : 0;
        return true;
    };
    cfg.host.on_settings_changed = [&] { ++applied; };
}

void TestModsRuntimeSettings()
{
    const auto temp = test_util::MakeTempDir("bof3-mod-runtime");
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.settings_file = temp / "bof3.toml";
    cfg.host.offscreen = true;
    bool enabled = false;
    int applied = 0;
    ConfigureTestMod(cfg, settings, enabled, applied);
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;
    ui::detail::OpenMenuOnTab(ov, "system");

    constexpr ui::Vec2 kSize{640.0F, 360.0F};
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(kSize, 1.0F, {}));
    FocusRowByPad(canvas, ov, kTabSystem, "Mods");
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin(kSize);
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };

    const int startup_applies = applied;
    step(kOk);
    CHECK((OnPage(ov.menu, "system.mods") && applied == startup_applies));
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto* toggle = FindRow(model.sub_rows, "mod.toggle.0");
    CHECK(toggle != nullptr);
    if (!toggle)
    {
        return;
    }
    CHECK(toggle->help == "Changes video settings.");
    FocusSubRowByPad(canvas, ov, "Test Profile");
    step(kOk);
    CHECK((enabled && applied == startup_applies + 1));
    CHECK(settings.motion_interpolation > 0);
    step(kOk);
    CHECK((!enabled && applied == startup_applies + 2 && !ov.settings_save_deadline_ns));
    CHECK(settings.motion_interpolation == 0);
    ov.active_backend = nullptr;
    controller.Close();
    CHECK(!std::filesystem::exists(cfg.host.settings_file));
    std::filesystem::remove_all(temp);
}

TEST_CASE("Live preview runs the scene and compares display changes without committing a draft")
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;
    ui::detail::OpenMenuOnTab(ov, "display");
    constexpr ui::Vec2 kSize{1280.0F, 720.0F};
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin(kSize);
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };
    CHECK(controller.IsPaused());
    ui::detail::NavigateMenuPage(ov, "display", "preview.toggle");
    step(kOk);
    CHECK_FALSE(controller.IsPaused());
    CHECK(ov.display_before.has_value());
    step(0U);
    CHECK(
        (ov.menu.cached_layout.layout && ov.menu.cached_layout.layout->panel.x1 < kSize.x / 2.0F));
    const bool original = settings.fullscreen;
    ui::detail::NavigateMenuPage(ov, "display", "video.fullscreen");
    step(kOk);
    CHECK(settings.fullscreen != original);
    CHECK_FALSE(ov.settings_save_deadline_ns.has_value());
    ov.compare_held = true;
    step(0U);
    CHECK(settings.fullscreen == original);
    ov.compare_held = false;
    step(0U);
    CHECK(settings.fullscreen != original);
    ui::detail::NavigateMenuPage(ov, "display", "preview.revert");
    step(kOk);
    CHECK(controller.IsPaused());
    CHECK(settings.fullscreen == original);
    CHECK_FALSE(ov.settings_save_deadline_ns.has_value());
    ui::detail::NavigateMenuPage(ov, "display", "preview.toggle");
    step(kOk);
    ui::detail::NavigateMenuPage(ov, "display", "video.fullscreen");
    step(kOk);
    ui::detail::NavigateMenuPage(ov, "display", "preview.toggle");
    step(kOk);
    CHECK(controller.IsPaused());
    CHECK(settings.fullscreen != original);
    CHECK(ov.settings_save_deadline_ns.has_value());
    ov.active_backend = nullptr;
    controller.Close();
}

TEST_CASE("Live preview prompts before closing dirty drafts and closes clean drafts immediately")
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;
    constexpr ui::Vec2 kSize{1280.0F, 720.0F};
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin(kSize);
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };
    const auto kRight = ui::Bit(ui::NavKey::Right);

    // Clean draft closes immediately with zero prompt.
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::detail::StartLivePreview(ov);
    CHECK(ov.display_before.has_value());
    CHECK_FALSE(ui::detail::HasUnsavedDisplayDraft(ov));
    step(kBack);
    CHECK_FALSE(ov.menu.dialog);
    CHECK_FALSE(ov.display_before.has_value());
    CHECK(ov.mode == OverlayMode::Hidden);

    // Dirty draft: Back opens confirmation modal; Back on modal returns to preview keeping draft.
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::detail::StartLivePreview(ov);
    const bool original = settings.fullscreen;
    settings.fullscreen = !original;
    CHECK(ui::detail::HasUnsavedDisplayDraft(ov));
    step(kBack);
    CHECK(ov.menu.dialog);
    CHECK(ov.menu.dialog_text == "Apply display changes?");
    CHECK(ov.menu.dialog_labels[0] == "No");
    CHECK(ov.menu.dialog_labels[1] == "Yes");
    CHECK(ov.menu.dialog_primary_confirm);
    // Modal centers on the full viewport, not inside the compact left preview drawer.
    step(0U);
    CHECK(ov.menu.cached_layout.layout != nullptr);
    if (ov.menu.cached_layout.layout != nullptr)
    {
        const ui::Rect& dlg = ov.menu.cached_layout.layout->dialog;
        CHECK(std::abs(((dlg.x0 + dlg.x1) * 0.5F) - (kSize.x * 0.5F)) <= 2.0F);
    }
    step(kBack);
    CHECK_FALSE(ov.menu.dialog);
    CHECK(ov.mode == OverlayMode::MainMenu);
    CHECK(ov.display_before.has_value());
    CHECK(settings.fullscreen != original);

    // Choose No (button 0): reverts draft and closes cleanly without persisting.
    ov.settings_save_deadline_ns.reset();
    step(kBack);
    CHECK(ov.menu.dialog);
    step(kOk);
    CHECK_FALSE(ov.display_before.has_value());
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(settings.fullscreen == original);
    CHECK_FALSE(ov.settings_save_deadline_ns.has_value());

    // Choose Yes (button 1): commits & persists draft and closes cleanly.
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::detail::StartLivePreview(ov);
    settings.fullscreen = !original;
    step(kBack);
    CHECK(ov.menu.dialog);
    step(kRight);
    CHECK(ov.menu.dialog_btn == 1);
    step(kOk);
    CHECK_FALSE(ov.display_before.has_value());
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(settings.fullscreen != original);
    CHECK(ov.settings_save_deadline_ns.has_value());

    // The game skin is the default when disc assets are available.
    const ui::UITheme default_theme = ui::detail::ActiveTheme(ov);
    CHECK(default_theme.game_style == default_theme.HasSkin());

    // UI motion edits participate in DisplayDraft dirty check & Yes/No confirm.
    const int orig_motion = settings.motion_feel;
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::detail::StartLivePreview(ov);
    CHECK_FALSE(ui::detail::HasUnsavedDisplayDraft(ov));
    settings.motion_feel = runtime::kUIMotionInstant;
    CHECK(ui::detail::HasUnsavedDisplayDraft(ov));
    const ui::UITheme instant_theme = ui::detail::ActiveTheme(ov);
    CHECK(instant_theme.motion_feel == ui::UIMotionFeel::Instant);
    // Explicit mod theme override retains palette precedence.
    constexpr std::string_view kModTheme = R"toml(
[ui]
style = "modern"
backdrop = 0x111111
rail = 0x121212
card = 0x131313
card_active = 0x141414
border = 0x222222
accent = 0x336699
text_primary = 0xEEEEEE
text_secondary = 0xCCCCCC
text_muted = 0x999999
danger = 0xCC4444
)toml";
    CHECK(ui::ApplyModTheme(kModTheme));
    const ui::UITheme mod_active = ui::detail::ActiveTheme(ov);
    CHECK(mod_active.mod_theme_active);
    settings.neutral_overlay = true;
    const auto neutral = ui::detail::ActiveTheme(ov);
    CHECK_FALSE(neutral.mod_theme_active);
    CHECK_FALSE(neutral.HasSkin());
    CHECK(neutral.accent.r == neutral.accent.b);
    settings.neutral_overlay = false;
    CHECK(std::abs(mod_active.accent.r - (0x33 / 255.0F)) < 0.01F);
    CHECK(ui::ApplyModTheme(""));
    // Choosing No reverts motion_feel cleanly.
    step(kBack);
    CHECK(ov.menu.dialog);
    CHECK(ov.menu.dialog_text == "Apply display changes?");
    step(kOk);
    CHECK(settings.motion_feel == orig_motion);

    ov.active_backend = nullptr;
    controller.Close();
}

TEST_CASE("Live preview supports CompareMode Split, preset cycling, and compact viewport ratios")
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::detail::StartLivePreview(ov);

    CHECK(ov.compare_mode == ui::CompareMode::HoldFlip);
    ui::detail::CycleCompareMode(ov);
    CHECK(ov.compare_mode == ui::CompareMode::Split);
    CHECK(ov.menu.compare_mode == ui::CompareMode::Split);
    ui::detail::SetCompareSplitX(ov, 0.01F);
    CHECK(ov.compare_split_x == doctest::Approx(0.05F));
    ui::detail::SetCompareSplitX(ov, 0.99F);
    CHECK(ov.compare_split_x == doctest::Approx(0.95F));
    ui::detail::SetCompareSplitX(ov, 0.40F);

    ui::Model model;
    ui::detail::BuildMenuModel(ov, model);
    const auto* disp_tab = model.TabIndex("display") >= 0
                               ? &model[static_cast<std::size_t>(model.TabIndex("display"))]
                               : nullptr;
    CHECK(disp_tab != nullptr);
    if (disp_tab != nullptr)
    {
        CHECK(FindRow(disp_tab->rows, "preview.compare") != nullptr);
        CHECK(FindRow(disp_tab->rows, "preview.split") != nullptr);
        CHECK(FindRow(disp_tab->rows, "preview.preset") != nullptr);
    }

    // 5-step preset cycling wraps cleanly and marks the draft dirty.
    ui::detail::ApplyPreviewPreset(ov, 0);
    CHECK(ov.preview_preset_index == 0);
    CHECK(ov.compare_draft_label == "After: Vanilla");
    for (int expected = 1; expected < 5; ++expected)
    {
        ui::detail::CyclePreviewPreset(ov, +1);
        CHECK(ov.preview_preset_index == expected);
        CHECK(ov.compare_draft_label ==
              ("After: " +
               std::string(ui::detail::kPreviewPresetLabels[static_cast<std::size_t>(expected)])));
    }
    ui::detail::CyclePreviewPreset(ov, +1);
    CHECK(ov.preview_preset_index == 0);
    ui::detail::CyclePreviewPreset(ov, -1);
    CHECK(ov.preview_preset_index == 4);
    CHECK(ov.compare_draft_label == "After: Diorama");

    // Verify compact Live Preview drawer (<= 28% width) and balanced regular menu ratios.
    const ui::UITheme theme = ui::MakeNeutralTheme();
    for (const ui::Vec2 size : {ui::Vec2{1024.0F, 768.0F}, ui::Vec2{1280.0F, 800.0F},
                                ui::Vec2{1280.0F, 720.0F}, ui::Vec2{2560.0F, 1080.0F}})
    {
        gui.Begin(size);
        const ui::Rect full{0.0F, 0.0F, size.x, size.y};
        const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, full, full, 1.0F));
        const ui::Layout preview_lay = ui::ComputeLayout(canvas, model, ov.menu, theme);
        CHECK(preview_lay.panel.W() <= size.x * 0.281F);
        gui.End();
    }

    ui::detail::CycleCompareMode(ov);
    CHECK(ov.compare_mode == ui::CompareMode::Off);
    ui::detail::FinishLivePreview(ov, false);
    CHECK(ov.compare_mode == ui::CompareMode::Off);

    for (const ui::Vec2 size : {ui::Vec2{1280.0F, 720.0F}, ui::Vec2{1920.0F, 1080.0F}})
    {
        gui.Begin(size);
        const ui::Rect full{0.0F, 0.0F, size.x, size.y};
        const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, full, full, 1.0F));
        const ui::Layout regular_lay = ui::ComputeLayout(canvas, model, ov.menu, theme);
        CHECK(regular_lay.panel.W() <= size.x * 0.78F);
        CHECK(regular_lay.panel.H() <= size.y * 0.86F);
        gui.End();
    }

    ov.active_backend = nullptr;
    controller.Close();
}

TEST_CASE("Visual FX and weather actions emit live particles without a battle")
{
    OverlayState ov;
    Settings settings;
    ov.cfg.host.settings = &settings;
    ui::detail::OpenMenuOnTab(ov, "display");
    ui::Model model;
    for (const auto& [page, action] : {std::pair{"display.fx", "preview.spell"},
                                       std::pair{"display.atmosphere", "preview.weather"}})
    {
        ui::detail::NavigateMenuPage(ov, page);
        settings.flash_reduction = true;
        ui::detail::BuildMenuModel(ov, model);
        const auto* blocked = FindRow(model.sub_rows, action);
        CHECK(blocked != nullptr);
        if (!blocked)
        {
            return;
        }
        CHECK_FALSE(blocked->enabled);
        settings.flash_reduction = false;
        ui::detail::BuildMenuModel(ov, model);
        const auto* burst = FindRow(model.sub_rows, action);
        CHECK(burst != nullptr);
        if (!burst)
        {
            return;
        }
        CHECK(burst->enabled);
        platform::gfx::ClearParticles();
        burst->run();
        CHECK(ov.menu.Previewing());
        CHECK(platform::gfx::ActiveParticleCount() > 0U);
        ui::detail::FinishLivePreview(ov, false);
        platform::gfx::ClearParticles();
    }
    for (const auto id : {"video.combat_particles", "video.status_aura_fx", "video.spell_impact_fx",
                          "video.battle_modern_fx", "video.ambient_particles",
                          "video.spell_particles", "video.experimental_spell_aura_mode",
                          "video.radiance_all_lighting", "video.experimental_pbr_mode"})
    {
        const auto* spec = FindSetting(id);
        CHECK(spec != nullptr);
        if (!spec)
        {
            return;
        }
        CHECK_FALSE(spec->restart_required);
        CHECK(EvaluateSettingCondition(spec->visible_when, {}));
        CHECK(spec->apply_mode == ApplyMode::Immediate);
        CHECK(SettingConfigSection(*spec).starts_with("display."));
    }
}

TEST_CASE("Mod switches reflect runtime state independently of saved selection")
{
    OverlayState ov;
    std::array<modding::ModPack, 2> packs;
    packs.front().id = "test";
    packs.front().mod.emplace();
    packs.front().scripts.emplace("control", "");
    packs.back().id = "media";
    packs.back().session_media = true;
    std::array<bool, 2> selected{true, false};
    bool started = false;
    ov.cfg.mods.enabled = [&](std::size_t i) { return selected.at(i); };
    ov.cfg.mods.count = [&] { return packs.size(); };
    ov.cfg.mods.name = [&](std::size_t i) { return packs.at(i).id; };
    ov.cfg.mods.toggle = [&](std::size_t i)
    {
        selected.at(i) = !selected.at(i);
        return true;
    };
    ov.cfg.mods.lookup = [&](std::size_t i)
    {
        const auto& pack = packs.at(i);
        return OverlayModLookup::View{.manifest = pack.mod ? &*pack.mod : nullptr,
                                      .pack = &pack,
                                      .started = started,
                                      .media_mounted = pack.session_media};
    };
    ov.cfg.mods.info = OverlayModLookup{ov.cfg.mods.lookup};
    const auto script = ui::detail::DescribeMod(ov, 0U);
    CHECK((script.on && script.type == "Scripts" && script.status == PackStatusLabel::Error));
    const auto media = ui::detail::DescribeMod(ov, 1U);
    CHECK((!media.on && media.status == PackStatusLabel::NeedsRestart));
    started = true;
    CHECK(ui::detail::DescribeMod(ov, 0U).status == PackStatusLabel::Active);
    packs.front().order.dependencies.push_back({"media", modding::DependencyKind::Required});
    CHECK(ui::detail::DescribeMod(ov, 0U).status == PackStatusLabel::Conflict);
    selected.front() = false;
    CHECK(ui::detail::DescribeMod(ov, 0U).status == PackStatusLabel::Disabled);
    packs.front().order.dependencies.front().id = "missing";
    CHECK(ui::detail::DescribeMod(ov, 0U).status == PackStatusLabel::Conflict);
}

void CheckPresets(const ui::Row& preset)
{
    CHECK(preset.get() == 0);
    for (int i = 1; i <= preset.max; ++i)
    {
        preset.set(i);
        CHECK(preset.get() == i);
    }
}

std::vector<DynamicChoice> MockAudioDevices()
{
    return {
        {"", "Default"},
        {"Headphones", "Headphones"},
        {"Speakers", "Speakers"},
    };
}

std::vector<DynamicChoice> MockDefaultAudioDeviceOnly()
{
    return {{"", "Default"}};
}

void CheckFilterChoices()
{
    const auto* looks = FindSetting("video.look_preset");
    CHECK(looks != nullptr);
    if (looks != nullptr)
    {
        Settings profile;
        const auto row = ui::MakeSettingRow(*looks, profile);
        CHECK(row.options.back() == "Custom");
        CHECK(row.max + 2 == static_cast<int>(looks->choices.size()));
        for (int i = row.min; i <= row.max; ++i)
        {
            row.set(i);
            CHECK(row.get() == i);
        }
        profile.internal_res = 7U;
        CHECK(row.ValueText(row.get()) == "Custom");
    }
    // Every option is reachable and maps to the original config IDs.
    const auto* post = FindSetting("video.post_aa");
    CHECK(post != nullptr);
    if (post != nullptr)
    {
        Settings profile;
        const auto simple = ui::MakeSettingRow(*post, profile);
        CHECK((simple.options.size() == 4U && simple.options[1] == "FXAA" &&
               simple.options[2] == "SMAA" && simple.options.back() == "CMAA2"));
        simple.set(1);
        CHECK(profile.post_aa_mode == 1);
        profile.post_aa_mode = 1;
        const auto legacy = ui::MakeSettingRow(*post, profile);
        CHECK(legacy.ValueText(legacy.get()) == "FXAA");
        profile.post_aa_mode = 2;
        const auto smaa = ui::MakeSettingRow(*post, profile);
        CHECK(smaa.ValueText(smaa.get()) == "SMAA");
        profile.post_aa_mode = 3;
        const auto cmaa2 = ui::MakeSettingRow(*post, profile);
        CHECK(cmaa2.ValueText(cmaa2.get()) == "CMAA2");
    }
}

void CheckSoundTabPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ui::Model model;
    InitManualTabs(model);
    // Sound tab (tab 3) is flat: Output Device, Latency Target, and Low-Pass Filter live directly
    // on it.
    ov.dynamic_choices.Register("audio.device", &MockDefaultAudioDeviceOnly);
    ov.menu.expanders["audio:advanced"] = true;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!HasRowLabel(model[kTabSound], "Output Device"));
    CHECK(HasRowLabel(model[kTabSound], "Low-Pass Filter"));
    CHECK(HasRowLabel(model[kTabSound], "Sound Character"));
    CHECK(!HasRowLabel(model[kTabSound], "Pause When Unfocused"));
    CHECK(HasRowLabel(model[kTabGameplay], "Pause When Unfocused"));
    ov.dynamic_choices.Register("audio.device", &MockAudioDevices);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(HasRowLabel(model[kTabSound], "Output Device"));
    FocusRowByPad(canvas, ov, kTabSound, "Output Device");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.audio_device == "Headphones");
    settings.audio_device = "Old USB DAC";
    ui::detail::BuildMenuModel(ov, model);
    const auto dev = std::ranges::find_if(model[kTabSound].rows, [](const ui::Row& r)
                                          { return r.label == "Output Device"; });
    CHECK((dev != model[kTabSound].rows.end() && dev->options.size() == 4U));
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kL);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.audio_device == "Speakers");
}

void CheckChoiceRowFullScroll(const ui::Canvas& canvas, OverlayState& ov, std::string_view label,
                              std::size_t expected_count)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    FocusSubRowByPad(canvas, ov, label);
    ui::detail::BuildMenuModel(ov, model);
    const auto it = std::ranges::find_if(model.sub_rows,
                                         [label](const ui::Row& r) { return r.label == label; });
    CHECK(it != model.sub_rows.end());
    if (it == model.sub_rows.end())
    {
        return;
    }
    const auto count = it->options.size();
    CHECK((count == expected_count && count >= 3U));
    CHECK((it->min == 0 && it->max == static_cast<int>(count) - 1));
    const int initial = it->get();
    StepMenuPad(canvas, ov, kOk);
    for (std::size_t i = 0U; i < count; ++i)
    {
        StepMenuPad(canvas, ov, kL);
    }
    CHECK(it->get() == it->min);
    for (int expected = it->min + 1; expected <= it->max; ++expected)
    {
        StepMenuPad(canvas, ov, kR);
        CHECK(it->get() == expected);
    }
    StepMenuPad(canvas, ov, kR);
    CHECK(it->get() == it->max);
    for (int expected = it->max - 1; expected >= it->min; --expected)
    {
        StepMenuPad(canvas, ov, kL);
        CHECK(it->get() == expected);
    }
    StepMenuPad(canvas, ov, kOk);
    it->set(initial);
}

void CheckRenderingChoicesScroll(const ui::Canvas& canvas, OverlayState& ov)
{
    CheckChoiceRowFullScroll(canvas, ov, "Texture Filter", 5U);
    CheckChoiceRowFullScroll(canvas, ov, "Pixel Art Smoothing", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Texture Scaling", 5U);
    CheckChoiceRowFullScroll(canvas, ov, "Texture Policy", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Anti-Aliasing", 4U);
    CheckChoiceRowFullScroll(canvas, ov, "Motion Smoothing", 4U);
}

void CheckDisplayRootByPad(const ui::Canvas& canvas, OverlayState& ov, ui::Model& model)
{
    ui::detail::BuildMenuModel(ov, model);
    const auto& rows = model[kTabDisplay].rows;
    CHECK((!rows.empty() && rows.front().id == "video.look_preset" &&
           rows.front().label == "Look Preset"));
    CHECK(!HasRowLabel(model[kTabDisplay], "Screen Scaling"));
    FocusRowByPad(canvas, ov, kTabDisplay, "Advanced");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    for (const auto* label :
         {"Screen Scaling", "Viewport (Widescreen)", "Color & HDR", "VSync",
          "Rendering & Anti-Aliasing", "Atmosphere & Lighting", "HUD & Overlays"})
    {
        CHECK_MSG(HasRowLabel(model[kTabDisplay], label), label);
    }
}

void CheckDisplayAndAudioDevicePad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ui::Model model;
    InitManualTabs(model);
    CheckDisplayRootByPad(canvas, ov, model);
    const auto has_sub = [&model](std::string_view label)
    {
        return std::ranges::any_of(model.sub_rows,
                                   [label](const ui::Row& r) { return r.label == label; });
    };
    settings.texture_scale = 2;
    FocusRowByPad(canvas, ov, kTabDisplay, "Rendering & Anti-Aliasing");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(HasRowLabel(model[kTabDisplay], "VSync"));
    CHECK(HasRowLabel(model[kTabDisplay], "Frame Limit"));
    CHECK(has_sub("Edge Smoothing"));
    CHECK(has_sub("Display Effect"));
    CHECK((has_sub("Texture Filter") && !has_sub("Texture Policy") && has_sub("Motion Smoothing")));
    FocusSubRowByPad(canvas, ov, "Advanced");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((has_sub("Output Filter") && has_sub("Precise Geometry") && has_sub("Texture Policy")));
    settings.texture_scale = 0;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!has_sub("Texture Policy"));
    settings.texture_scale = 2;
    ui::detail::BuildMenuModel(ov, model);
    CheckChoiceRowFullScroll(canvas, ov, "Output Filter", 9U);
    CheckRenderingChoicesScroll(canvas, ov);
    settings.texture_scale = 0;
    StepMenuPad(canvas, ov, kBack);
    FocusRowByPad(canvas, ov, kTabDisplay, "Atmosphere & Lighting");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((has_sub("Scene Preset") && !has_sub("Radiance Cascades")));
    CHECK(!has_sub("Diorama Details"));
    FocusSubRowByPad(canvas, ov, "Color & Surfaces");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Diorama Details"));
    FocusSubRowByPad(canvas, ov, "Lighting & Shadows");
    StepMenuPad(canvas, ov, kOk);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((has_sub("Scene Preset") && has_sub("Radiance Cascades")));
    settings.radiance_cascades = 0;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!has_sub("Light Intensity"));
    settings.radiance_cascades = 1;
    ui::detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Light Intensity"));
    StepMenuPad(canvas, ov, kBack);
    CheckSoundTabPad(canvas, ov, settings);
}

void CheckMemoryCardsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    const std::filesystem::path mc_dir =
        std::filesystem::temp_directory_path() / "bof3-ui-memcards-pad-test";
    std::filesystem::remove_all(mc_dir);
    std::filesystem::create_directories(mc_dir);
    ov.cfg.host.save_dir = mc_dir;
    FocusRowByPad(canvas, ov, kTabPlay, "Memory Cards");
    StepMenuPad(canvas, ov, kOk);
    CHECK(OnPage(ov.menu, "play.memory_cards"));

    ui::Model cards;
    ui::detail::BuildMenuModel(ov, cards);
    CHECK(FindRow(cards.sub_rows, "share.scope") != nullptr);
    FocusSubRowByPad(canvas, ov, "Share via Paste URL");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.dialog);
    CHECK(FindRow(cards.sub_rows, "memcard.copy1") == nullptr);
    CHECK(FindRow(cards.sub_rows, "group:card_images") == nullptr);
    FocusSubRowByPad(canvas, ov, "Create New Card");
    StepMenuPad(canvas, ov, kOk);
    CHECK(std::filesystem::exists(mc_dir / "card3.mcr"));
    std::filesystem::copy_file(mc_dir / "card3.mcr", mc_dir / "card2.mcr");

    FocusSubRowByPad(canvas, ov, "Slot 1 Card");
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.memcard_slot1 == "card2.mcr");

    FocusSubRowByPad(canvas, ov, "Copy Slot 1");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(std::filesystem::exists(mc_dir / "card2_copy1.mcr"));
    CHECK(std::filesystem::file_size(mc_dir / "card2_copy1.mcr") ==
          std::filesystem::file_size(mc_dir / "card2.mcr"));

    FocusSubRowByPad(canvas, ov, "Delete card2_copy1.mcr");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(!std::filesystem::exists(mc_dir / "card2_copy1.mcr"));

    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.HasSubPage());
    ov.menu.expanders.erase("play:advanced");
    ov.cfg.host.save_dir.clear();
    std::filesystem::remove_all(mc_dir);
}

void CheckRadialSlotsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    FocusRowByPad(canvas, ov, kTabControls, "Quick Wheel");
    StepMenuPad(canvas, ov, kOk);
    CHECK(OnPage(ov.menu, "controls.radial"));
    const std::string slot0_before = settings.radial_slots[0];
    StepMenuPad(canvas, ov, kOk);
    while (settings.radial_slots[0] != "no_encounters")
    {
        const std::string prev = settings.radial_slots[0];
        StepMenuPad(canvas, ov, kR);
        if (settings.radial_slots[0] == prev)
        {
            break;
        }
    }
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.radial_slots[0] == "no_encounters");
    StepMenuPad(canvas, ov, kBack);
    CHECK(!ov.menu.HasSubPage());
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);

    RouterOutput r{};
    r.radial_held = true;
    ui::detail::UpdateRadial(ov, r);
    r.radial_held = false;
    ui::detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 0;
    ov.nav_fired = kOk;
    ui::detail::DrawRadialMode(ov);
    ui::detail::UpdateRadial(ov, r);
    CHECK(settings.cheats.no_random_encounters);

    ui::ExecuteConsoleCommand(ov.console, "no_encounters", ov);
    CHECK(!settings.cheats.no_random_encounters);

    const ui::detail::OverlayCommandInfo* fast_run_info =
        ui::detail::FindOverlayCommand("fast_run");
    CHECK((fast_run_info != nullptr && fast_run_info->radial_assignable &&
           fast_run_info->vanilla_disabled));
    ui::ExecuteConsoleCommand(ov.console, "fast_run", ov);
    CHECK(settings.cheats.fast_run);
    ui::ExecuteConsoleCommand(ov.console, "fast_run", ov);
    CHECK(!settings.cheats.fast_run);
    settings.radial_slots[0] = slot0_before;
}

void CheckCheatMultiplierCommands(OverlayState& ov, Settings& settings)
{
    for (const std::string_view name : {"cycle_leveling_speed", "cycle_zenny_multiplier",
                                        "cycle_drop_rate_multiplier", "cycle_item_multiplier"})
    {
        const ui::detail::OverlayCommandInfo* info = ui::detail::FindOverlayCommand(name);
        CHECK((info != nullptr && info->radial_assignable && info->vanilla_disabled));
    }
    ui::ExecuteConsoleCommand(ov.console, "cycle_leveling_speed", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_zenny_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_drop_rate_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_item_multiplier", ov);
    CHECK((settings.cheats.leveling_speed == 175 && settings.cheats.zenny_multiplier == 2 &&
           settings.cheats.drop_rate_multiplier == 2 && settings.cheats.item_multiplier == 2));
    settings.cheats.leveling_speed = 150;
    settings.cheats.zenny_multiplier = 1;
    settings.cheats.drop_rate_multiplier = 1;
    settings.cheats.item_multiplier = 1;
}

void CheckNewViewsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    CheckFilterChoices();
    CheckDisplayAndAudioDevicePad(canvas, ov, settings);
    CheckMemoryCardsPad(canvas, ov, settings);
    CheckRadialSlotsPad(canvas, ov, settings);
    CheckCheatMultiplierCommands(ov, settings);
}

void CheckPadSearch(const Gui& gui, OverlayState& ov, const auto& step)
{
    ov.last_input_gamepad = true;
    step(kOk);
    step(kOk);
    CHECK((!ov.menu.search_typing && ov.menu.FocusIndex() == 2));
    step(kU);
    step(kU);
    step(kOk);
    platform::HostEvent text{};
    text.type = platform::HostEventType::TextInput;
    text.text = "zzz";
    gui.backend->ProcessEvent(text);
    step(kOk);
    CHECK((!ov.menu.search_typing && ov.menu.FocusIndex() == 0));
    CHECK(ov.menu.SearchQuery() == "Output filterzzz");
    step(kOk);
    step(kBack);
    CHECK((!ov.menu.search_typing && ov.menu.FocusIndex() == 0));
    CHECK(ov.menu.SearchQuery() == "Output filterzzz");
}

void CheckSearchInput(const Gui& gui, OverlayState& ov)
{
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin({1280.0F, 720.0F});
        ov.nav_fired = nav;
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };
    step(ui::Bit(ui::NavKey::Search));
    CHECK(OnPage(ov.menu, "ui.search"));
    CHECK(ov.menu.search_typing);

    platform::HostEvent text{};
    text.type = platform::HostEventType::TextInput;
    text.text = "Output filter";
    gui.backend->ProcessEvent(text);
    step(kD);
    CHECK(ov.menu.SearchQuery() == "Output filter");
    CHECK((ov.menu.search_typing && ov.menu.FocusIndex() == 0));

    platform::HostEvent key{};
    key.type = platform::HostEventType::KeyDown;
    key.key.key = platform::KeyCode::Return;
    gui.backend->ProcessEvent(key);
    step(kOk);
    CHECK(!ov.menu.search_typing);
    CHECK(ov.menu.FocusIndex() == 2);
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::any_of(model.sub_rows,
                              [](const ui::Row& r) { return r.label == "Output Filter"; }));
    CHECK(!std::ranges::any_of(model.sub_rows,
                               [](const ui::Row& r) { return r.label == "Master Volume"; }));

    step(kU);
    step(kU);
    step(kOk);
    CHECK(ov.menu.search_typing);
    key.key.key = platform::KeyCode::Escape;
    gui.backend->ProcessEvent(key);
    step(kBack);
    CHECK((!ov.menu.search_typing && OnPage(ov.menu, "ui.search")));
    CHECK(ov.menu.SearchQuery() == "Output filter");
    CHECK(ov.menu.FocusIndex() == 0);

    CheckPadSearch(gui, ov, step);
    step(kBack);
    CHECK((!ov.menu.HasSubPage() && ov.mode == OverlayMode::MainMenu));
}

void TestSearchInput()
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ui::detail::OpenMenuOnTab(ov, "play");
    ov.menu_alpha = 1.0F;

    const auto filter = settings.present_shader;
    CheckSearchInput(gui, ov);
    CHECK(settings.present_shader == filter);
    ui::detail::OpenMenuOnTab(ov, "system");
    ui::Model system;
    ui::detail::BuildMenuModel(ov, system);
    const auto* guide = FindRow(system[test::kTabSystem].rows, "action.pocket_guide");
    CHECK((guide && guide->run));
    if (guide && guide->run)
    {
        guide->run();
    }
    CHECK(ov.mode == OverlayMode::PocketGuide);
    ui::detail::CloseMenuTool(ov);
    CHECK((ov.mode == OverlayMode::MainMenu && ov.menu.tab_id == "system"));
    ui::detail::NavigateMenuPage(ov, "system.diagnostics", "action:console");
    ui::detail::BuildMenuModel(ov, system);
    const int focus = ov.menu.FocusIndex();
    ui::detail::OpenConsole(ov);
    ui::detail::CloseMenuTool(ov);
    CHECK((ov.mode == OverlayMode::MainMenu && ov.menu.CurrentPageID() == "system.diagnostics" &&
           ov.menu.FocusIndex() == focus && ov.menu.CurrentFrame().focus_key == "action:console"));
    ui::detail::CloseAllMenus(ov);
    ui::detail::OpenConsole(ov);
    ui::detail::CloseMenuTool(ov);
    CHECK(ov.mode == OverlayMode::Hidden);
    ov.active_backend = nullptr;
    controller.Close();
}

void TestSubviewBackRearmsHeldNavigation()
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.offscreen = true;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ui::detail::OpenMenuOnTab(ov, "display");
    ov.menu_alpha = 1.0F;
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    FocusRowByPad(canvas, ov, kTabDisplay, "Rendering & Anti-Aliasing");
    ov.nav.Rearm(0);

    const auto step = [&](ui::NavMask held)
    {
        gui.Begin({1280.0F, 720.0F});
        ov.nav_fired = ov.nav.Update(ui::NavSample{.digital = held}, 0.1F);
        ui::detail::DrawMainMenuShell(ov);
        gui.End();
    };

    step(kOk);
    CHECK(OnPage(ov.menu, "display.rendering"));
    const int parent_focus = TabFocus(ov.menu, kTabDisplay);
    step(kD);
    step(kD | kBack);
    CHECK(!ov.menu.HasSubPage());
    step(kD);
    step(kD);
    CHECK(TabFocus(ov.menu, kTabDisplay) == parent_focus);
    step(0);
    step(kD);
    CHECK(TabFocus(ov.menu, kTabDisplay) == parent_focus + 1);

    ov.active_backend = nullptr;
    controller.Close();
}

void WalkSubView(const ui::Canvas& canvas, OverlayState& ov, int tab, int row_idx)
{
    ui::Model model;
    InitManualTabs(model);
    ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
    ov.menu.in_tabs = false;
    RootPage(ov.menu);
    SetTabFocus(ov.menu, tab, row_idx);
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, kOk, ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(ov.menu.HasSubPage());
    ui::detail::BuildMenuModel(ov, model);
    CHECK(!model.sub_title.empty());
    if (!OnPage(ov.menu, "play.save_states"))
    {
        int focusable = 0;
        for (const ui::Row& r : model.sub_rows)
        {
            focusable += r.Focusable() ? 1 : 0;
        }
        std::set<int> seen;
        for (int step = 0; step < focusable + 1; ++step)
        {
            ui::detail::BuildMenuModel(ov, model);
            (void)ui::Update(canvas, model, ov.menu, kD, ui::Mouse{}, ui::detail::ActiveTheme(ov));
            seen.insert(ov.menu.FocusIndex());
        }
        CHECK(std::cmp_equal(seen.size(), focusable));
    }
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, kBack, ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK((!ov.menu.HasSubPage() && ov.menu.tab_id == kTabIds[static_cast<std::size_t>(tab)] &&
           TabFocus(ov.menu, tab) == row_idx));
}

void CheckWholeTreeWalk(const ui::Canvas& canvas, OverlayState& ov)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    for (int tab = 0; tab < model.tab_count; ++tab)
    {
        const auto& rows = model[static_cast<std::size_t>(tab)].rows;
        for (std::size_t i = 0U; i < rows.size(); ++i)
        {
            if (rows[i].kind == ui::Row::Kind::Link)
            {
                WalkSubView(canvas, ov, tab, static_cast<int>(i));
            }
        }
    }
    ui::detail::OpenMenuOnTab(ov, "play");
}

void CheckPadOnlyTabRows(OverlayState& ov)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(ui::detail::FindOverlayCommand("return_to_title") != nullptr);
    CHECK(ui::detail::FindOverlayCommand("prompt_reset")->radial_assignable);
    CHECK(ui::detail::FindOverlayCommand("prompt_title")->radial_assignable);
    if constexpr (core::kSaveStatesEnabled)
    {
        CHECK(HasRowLabel(model[kTabPlay], "Quick Save"));
        CHECK(!HasRowLabel(model[kTabPlay], "Quick Load"));
        auto& slot = ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary;
        slot.occupied = true;
        ui::detail::BuildMenuModel(ov, model);
        CHECK(HasRowLabel(model[kTabPlay], "Quick Load"));
        slot.occupied = false;
    }
    CHECK(HasRowLabel(model[kTabPlay], "Soft Reset"));
    CHECK(HasRowLabel(model[kTabPlay], "Return to Title"));
    CHECK(!HasRowLabel(model[kTabPlay], "Reset All Settings"));
    if constexpr (core::kSaveStatesEnabled)
    {
        CHECK(HasRowLabel(model[kTabGameplay], "Saves & Recovery"));
    }
    CHECK(HasRowLabel(model[kTabGameplay], "Fast-Forward Speed"));
    CHECK(HasRowLabel(model[kTabGameplay], "Message Speed"));
    CHECK(HasRowLabel(model[kTabGameplay], "Reset Gameplay Settings"));
    CHECK(HasRowLabel(model[kTabDisplay], "Advanced"));
    CHECK(HasRowLabel(model[kTabDisplay], "Frame Limit"));
    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.tab_count == 6);
    for (int t = 0; t < model.tab_count; ++t)
    {
        constexpr int kMaxBasicTabRows = 15;
        CHECK_MSG(CountBasicFocusableRows(model[static_cast<std::size_t>(t)]) <= kMaxBasicTabRows,
                  "tab " + std::to_string(t) + " basic row budget");
    }
}

void RunPadOnlySimulation()
{
    Gui native;
    Settings settings;
    FakeInputController input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.input = &input;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    auto baked = MakeTestBakedSkin();
    baked.rgba[0] = 17U;
    baked.rgba[1] = 24U;
    baked.rgba[2] = 43U;
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), baked));
    const auto* retained = ov.skin_atlas.BakedSkin();
    CHECK((retained != nullptr && retained->rgba == baked.rgba));

    const auto game = ui::detail::ActiveTheme(ov);
    CHECK(game.HasSkin());
    CHECK(game.accent.r > game.accent.b);
    settings.neutral_overlay = true;
    CHECK_FALSE(ui::detail::ActiveTheme(ov).HasSkin());
    settings.neutral_overlay = false;
    const ui::Vec2 win(1280.0F, 720.0F);
    native.Begin(win);
    const ui::Canvas canvas(native.backend.get(), ui::MakeFrame(win, 1.0F, {}));
    ui::detail::OpenMenuOnTab(ov, "play");
    ov.menu_alpha = 1.0F;

    CheckPadOnlyTabRows(ov);
    CheckWholeTreeWalk(canvas, ov);
    CheckMenuPadChanges(canvas, ov, settings);
    CheckNewViewsPad(canvas, ov, settings);
    CheckRadialPad(ov, settings);
    CheckVanillaPad(ov, settings);
    native.End();

    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

void TestPadOnlySimulation()
{
    RunPadOnlySimulation();
}

void DrawRadialStep(const Gui& gui, OverlayState& ov, ui::NavMask nav)
{
    gui.Begin({640, 360});
    ov.nav_fired = nav;
    ui::detail::DrawRadialMode(ov);
    gui.End();
}

void CheckRadialAdjustment(const Gui& gui, OverlayState& ov, const Settings& settings,
                           const int& changed)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    constexpr std::array<std::pair<ui::NavMask, int>, 8> kSteps{{
        {kNext, 2},
        {kNext, 4},
        {kNext, kInstantMessageSpeed},
        {kPrev, 4},
        {kNext, kInstantMessageSpeed},
        {kNext, 1},
        {kPrev, kInstantMessageSpeed},
        {kPrev, 4},
    }};
    const int initial_changes = changed;
    for (const auto& [nav, speed] : kSteps)
    {
        DrawRadialStep(gui, ov, nav);
        CHECK(settings.message_speed == speed);
    }
    CHECK(changed == initial_changes + 8);
    DrawRadialStep(gui, ov, kBack);
    CHECK((ov.mode == OverlayMode::Hidden && settings.message_speed == 4 &&
           changed == initial_changes + 8));

    // Confirming Text Speed twice should recover the speed selected with the shoulders.
    for (const int expected : {kInstantMessageSpeed, 4})
    {
        ui::detail::SetMode(ov, OverlayMode::Radial);
        ov.radial.hovered = 4;
        DrawRadialStep(gui, ov, kOk);
        CHECK((ov.mode == OverlayMode::Hidden && settings.message_speed == expected));
    }
    CHECK(changed == initial_changes + 10);

    // Adjust the default text wedge. Confirm keeps the chosen speed.
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 4;
    DrawRadialStep(gui, ov, kPrev);
    DrawRadialStep(gui, ov, kOk);
    CHECK((ov.mode == OverlayMode::Hidden && settings.message_speed == 2));
    CHECK(changed == initial_changes + 11);
}

void CheckRadialFastForward(const Gui& gui, OverlayState& ov, Settings& settings,
                            const int& changed)
{
    const int initial_changes = changed;
    const int slot = ov.active_slot;
    settings.fast_forward_speed = 2U;
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 3;
    PadDeviceState pad{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftShoulder)] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample(pad).Held());
    CHECK(settings.fast_forward_speed == kUncappedFastForwardSpeed);
    CHECK((!ov.fast_forward_active && ov.active_slot == slot));
    CHECK((ov.mode == OverlayMode::Radial && ov.radial.hovered == 3));

    ov.last_input_gamepad = false;
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_E] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample({}, keys).Held());
    CHECK((settings.fast_forward_speed == 2U && changed == initial_changes + 2));
    CHECK((!ov.fast_forward_active && ov.active_slot == slot));
    DrawRadialStep(gui, ov, kOk);
    CHECK((ov.mode == OverlayMode::Hidden && ov.fast_forward_active));

    std::swap(settings.radial_slots[3], settings.radial_slots[5]);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 5;
    keys[SDL_SCANCODE_E] = false;
    keys[SDL_SCANCODE_Q] = true;
    DrawRadialStep(gui, ov, ui::NavSampler{}.Sample({}, keys).Held());
    CHECK(settings.fast_forward_speed == kUncappedFastForwardSpeed);
    CHECK((ov.fast_forward_active && ov.active_slot == slot));
    ov.last_input_gamepad = true;
    pad = {};
    pad.buttons[static_cast<std::size_t>(PadToken::RightShoulder)] = true;
    const auto next = ui::NavSampler{}.Sample(pad).Held();
    DrawRadialStep(gui, ov, next);
    DrawRadialStep(gui, ov, next);
    CHECK((settings.fast_forward_speed == 3U && changed == initial_changes + 5));
    DrawRadialStep(gui, ov, kOk);
    CHECK((ov.mode == OverlayMode::Hidden && !ov.fast_forward_active));
    std::swap(settings.radial_slots[3], settings.radial_slots[5]);

    ov.cfg.host.vanilla = true;
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 3;
    DrawRadialStep(gui, ov, next);
    DrawRadialStep(gui, ov, kOk);
    CHECK((settings.fast_forward_speed == 3U && changed == initial_changes + 5));
    CHECK((!ov.fast_forward_active && ov.active_slot == slot));
    ov.cfg.host.vanilla = false;
}

void CheckRadialSettingBounds(const Gui& gui, OverlayState& ov, Settings& settings)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    settings.radial_slots[1] = "setting:audio.muted";
    ov.radial.hovered = 1;
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(!settings.muted);
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);

    settings.radial_slots[2] = "setting:audio.volume";
    settings.volume = 1.0F;
    ov.radial.hovered = 2;
    DrawRadialStep(gui, ov, kNext);
    CHECK(std::fabs(settings.volume - 1.0F) < 0.01F);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume - 0.95F) < 0.01F);
    settings.volume = 0.02F;
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume) < 0.01F);

    const SettingSpec* spec = FindSetting("gameplay.crash_backup_minutes");
    if (spec != nullptr && ui::detail::IsRadialSetting(*spec))
    {
        const int hard_max = static_cast<int>(SettingHardIntMax(*spec));
        settings.radial_slots[3] = "setting:gameplay.crash_backup_minutes";
        settings.crash_backup_minutes = spec->int_max;
        ov.radial.hovered = 3;
        DrawRadialStep(gui, ov, kNext);
        CHECK(settings.crash_backup_minutes == spec->int_max + 1);
        settings.crash_backup_minutes = hard_max;
        DrawRadialStep(gui, ov, kNext);
        CHECK(settings.crash_backup_minutes == hard_max);
        DrawRadialStep(gui, ov, kPrev);
        CHECK(settings.crash_backup_minutes == hard_max - 1);
    }
    DrawRadialStep(gui, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);
}

void CheckRadialBackCancels(const Gui& gui, OverlayState& ov)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 5;
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::Back));
    ui::detail::UpdateRadial(ov, {});
    CHECK(ov.mode == OverlayMode::Hidden);
    ov.nav_fired = 0;
}

void CheckRadialPointer(const Gui& gui, OverlayState& ov, Settings& settings)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = 320.0F;
    event.motion.y = 280.0F;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
    DrawRadialStep(gui, ov, 0);
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
    DrawRadialStep(gui, ov, 0);
    // A real click/wheel targets the pointer even if it has not moved since opening.
    settings.radial_slots[3] = "fast_forward";
    settings.fast_forward_speed = 2U;
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.mouse_x = 320.0F;
    event.wheel.mouse_y = 280.0F;
    event.wheel.y = 1.0F;
    event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
    DrawRadialStep(gui, ov, 0);
    CHECK((ov.radial.hovered == 3 && settings.fast_forward_speed == 3U));
    CHECK(ov.mode == OverlayMode::Radial);
    DrawRadialStep(gui, ov, kR);
    CHECK(ov.radial.hovered == 4);
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.radial.hovered == 4); // Stationary mouse does not undo keyboard selection.
    // A neutral stick must keep the selection until the player confirms.
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.radial.hovered == 4);
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = 320.0F;
    event.button.y = 180.0F;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
    DrawRadialStep(gui, ov, 0);
    CHECK(ov.mode == OverlayMode::Hidden);
    ui::detail::UpdateRadial(ov, {});
}

void CheckRadialClick(const Gui& gui, OverlayState& ov)
{
    const auto click_at = [&](float x, float y)
    {
        SDL_Event ev{};
        ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.x = x;
        ev.button.y = y;
        gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(ev)));
        ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
        gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(ev)));
        DrawRadialStep(gui, ov, 0);
    };
    ui::detail::SetMode(ov, OverlayMode::Radial);
    const bool before = ov.fast_forward_active;
    click_at(320.0F, 280.0F);
    CHECK((ov.mode == OverlayMode::Hidden && ov.fast_forward_active != before));
    ui::detail::SetMode(ov, OverlayMode::Radial);
    const bool after = ov.fast_forward_active;
    click_at(5.0F, 5.0F);
    CHECK((ov.mode == OverlayMode::Hidden && ov.fast_forward_active == after));
    ui::detail::UpdateRadial(ov, {});
}

void CheckRadialConfirm(const Gui& gui, OverlayState& ov, Settings& settings)
{
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 0;
    settings.message_speed = 1;
    DrawRadialStep(gui, ov, kOk);
    CHECK((settings.message_speed == 2 && ov.mode == OverlayMode::Radial));
    ov.radial.hovered = 3;
    const bool before = ov.fast_forward_active;
    DrawRadialStep(gui, ov, kOk);
    CHECK((ov.mode == OverlayMode::Hidden && ov.fast_forward_active != before));
    RouterOutput held;
    held.radial_held = true;
    for (int i = 0; i < 6; ++i)
    {
        ui::detail::UpdateRadial(ov, held);
    }
    CHECK(ov.mode == OverlayMode::Hidden); // Confirm does not reopen while R3 is still held.
    ui::detail::UpdateRadial(ov, {});
}

void TestRadialCheatsWithoutToasts()
{
    using ui::detail::OverlayCommand;
    Settings settings;
    CheatSystem cheats;
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ov.cfg.host.cheats = &cheats;
    static runtime::CheatFrame s_applied;
    cheats.BindApply([](const runtime::CheatFrame& frame) { s_applied = frame; });

    for (const auto command :
         {OverlayCommand::ToggleNoEncounters, OverlayCommand::ToggleFastRun,
          OverlayCommand::RestoreParty, OverlayCommand::GrantMaxZenny,
          OverlayCommand::CycleLevelingSpeed, OverlayCommand::CycleZennyMultiplier,
          OverlayCommand::CycleDropRateMultiplier, OverlayCommand::CycleItemMultiplier})
    {
        ui::detail::DispatchCommand(ov, command);
    }
    cheats.BeforeFrame();

    CHECK((s_applied.no_random_encounters && s_applied.fast_run && s_applied.restore_party &&
           s_applied.max_currency));
    CHECK((s_applied.leveling_speed == 175 && s_applied.currency_multiplier == 2 &&
           s_applied.drop_rate_multiplier == 2 && s_applied.item_multiplier == 2));
    CHECK_MSG(ov.toasts.empty(), std::to_string(ov.toasts.size()) + " cheat toasts");
}

void TestFastRunControls()
{
    Gui gui;
    Settings settings{};
    CheatSystem cheats;
    cheats.BindApply([](const runtime::CheatFrame&) {});
    const auto temp = test_util::MakeTempDir("bof3-fast-run");
    FakeInputController input;
    input.Install({});
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.cheats = &cheats;
    config.host.input = &input;
    config.host.settings_file = temp / "bof3.toml";
    config.host.offscreen = true;
    OverlayController controller;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));

    settings.cheats.fast_run = true;
    settings.cheats.fast_run_speed = 150;
    settings.radial_slots[4] = "fast_run";
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 4;
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabNext));
    CHECK(settings.cheats.fast_run_speed == 155);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabPrev));
    CHECK(settings.cheats.fast_run_speed == 150);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::TabNext));
    CHECK(settings.cheats.fast_run_speed == 155);
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::Confirm));
    CHECK((ov.mode == OverlayMode::Hidden && settings.cheats.fast_run));

    ov.skin_atlas.Release(gui.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    std::filesystem::remove_all(temp);
}

void TestRadialSettingsAndBounds()
{
    Gui gui;
    Settings settings;
    settings.radial_slots[0] = "setting:qol.message_speed";
    int changed = 0;
    const auto temp = test_util::MakeTempDir("bof3-radial-settings");
    FakeInputController input;
    input.Install({});
    OverlayConfig cfg;
    cfg.host.settings_file = temp / "bof3.toml";
    cfg.host.settings = &settings;
    cfg.host.input = &input;
    cfg.host.offscreen = true;
    cfg.host.on_settings_changed = [&] { ++changed; };
    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec != nullptr)
    {
        const auto choices = ov.dynamic_choices.Resolve(*slot_spec);
        CHECK(std::ranges::any_of(choices, [](const DynamicChoice& c)
                                  { return c.config_name == "setting:qol.message_speed"; }));
        const bool has_save = std::ranges::any_of(choices, [](const DynamicChoice& c)
                                                  { return c.config_name == "save"; });
        CHECK(has_save == core::kSaveStatesEnabled);
    }
    ov.active_backend = gui.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    ui::detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 0;
    CheckRadialAdjustment(gui, ov, settings, changed);
    CheckRadialFastForward(gui, ov, settings, changed);
    ui::detail::SetMode(ov, OverlayMode::Radial);
    CheckRadialSettingBounds(gui, ov, settings);
    CheckRadialBackCancels(gui, ov);
    CheckRadialPointer(gui, ov, settings);
    CheckRadialClick(gui, ov);
    CheckRadialConfirm(gui, ov, settings);
    ov.skin_atlas.Release(gui.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    CHECK(ReadSettings(cfg.host.settings_file).message_speed == 2);
    CHECK(ReadSettings(cfg.host.settings_file).fast_forward_speed == 3U);
    std::filesystem::remove_all(temp);
}

void VerifyStructuralProbe(ui::Backend* backend, int w, int h, const ui::Probe& probe,
                           bool expect_focus, const std::string& tag)
{
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), tag + " empty draw data");
    CheckProbe(probe, ui::Rect{0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)}, tag,
               false);
    bool has_focus = false;
    bool has_text = false;
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.name == "focus" && !item.rect.Empty())
        {
            has_focus = true;
        }
        if (item.kind == ui::ProbeKind::Label || item.kind == ui::ProbeKind::Value)
        {
            has_text = true;
        }
    }
    CHECK_MSG(has_text, tag + " missing text");
    if (expect_focus)
    {
        CHECK_MSG(has_focus, tag + " missing focus rect");
    }
}

void CheckProbeContained(const ui::Probe& probe, std::string_view region_name,
                         const std::string& tag)
{
    const auto container = std::ranges::find(probe.items, region_name, &ui::ProbeItem::name);
    CHECK_MSG(container != probe.items.end(),
              tag + " missing container " + std::string(region_name));
    if (container == probe.items.end())
    {
        return;
    }
    constexpr float kSlack = 1.0F;
    const ui::Rect& card = container->rect;
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.rect.Empty())
        {
            continue;
        }
        const bool inside = item.rect.x0 >= card.x0 - kSlack && item.rect.y0 >= card.y0 - kSlack &&
                            item.rect.x1 <= card.x1 + kSlack && item.rect.y1 <= card.y1 + kSlack;
        CHECK_MSG(inside, tag + " outside " + std::string(region_name) + ": " + Describe(item));
    }
}

ui::Rect ProbeRegion(const ui::Probe& probe, std::string_view name)
{
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name == name)
        {
            return item.rect;
        }
    }
    return {};
}

void CheckHUDStructural(ui::Backend* backend, const RuntimeMetrics& metrics,
                        const Keybindings& bindings, const ui::UIFrame& frame, int w, int h,
                        int level, bool banner, const std::string& tag, const ui::UITheme& ui_theme)
{
    backend->BeginFrame({static_cast<float>(w), static_cast<float>(h)});
    ui::Probe probe;
    const ui::Canvas canvas(backend, frame, &probe);
    const std::vector<OsdToast> toasts = {{"Saved Slot 1", ui_theme.accent, 2.0F, 2.55F}};
    HUDScene scene;
    scene.metrics = &metrics;
    scene.level = level;
    scene.banner = banner;
    scene.input_display = true;
    scene.toasts = toasts;
    scene.bindings = &bindings;
    scene.ui_theme = &ui_theme;
    runtime::InfoPanel panel{.line_count = 2U, .lines = {"Encounter 3/40", "Water 120/240"}};
    scene.info_panel = &panel;
    DrawHUDScene(canvas, scene);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, false, tag);
    CHECK_MSG(std::ranges::count(probe.items, "Water 120/240", &ui::ProbeItem::name) == 1,
              tag + " missing info panel");
    if (level > kMetricsHUDSimple)
    {
        const auto shown = [&probe](std::string_view label)
        { return std::ranges::count(probe.items, label, &ui::ProbeItem::name) > 0; };
        CHECK_MSG(shown("1% low") == (metrics.summary.one_pct_low_fps > 0.0F),
                  tag + " 1% low without samples");
        CHECK_MSG(shown("Audio delay") == (metrics.audio.total_latency_ms > 0.0F),
                  tag + " audio delay without samples");
    }
}

void CheckStructuralSubview(ui::Backend* backend, OverlayState& ov, const Keybindings& bindings,
                            const ui::UIFrame& frame, int w, int h, const std::string& tag,
                            const ui::UITheme& ui_theme, std::string_view page)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ui::Probe probe;
    const ui::Canvas c(backend, frame, &probe);
    ui::detail::OpenMenuOnTab(ov, "play");
    ui::detail::NavigateMenuPage(ov, page);
    ov.menu.dialog = false;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, true, tag);
}

void CheckStepExtraStructuralSurfaces(ui::Backend* backend, OverlayState& ov,
                                      const RuntimeMetrics& metrics, const Keybindings& bindings,
                                      const ui::UIFrame& frame, int w, int h,
                                      const std::string& pfx, const ui::UITheme& ui_theme)
{
    RootPage(ov.menu);
    CheckHUDStructural(backend, metrics, bindings, frame, w, h, 1, false, pfx + "hud_simple_toast",
                       ui_theme);
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ov.radial.hovered = 0;
    ui::detail::DrawRadialMode(ov);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "radial");
}

void CheckBootCardSurfaces(ui::Backend* backend, OverlayState& ov, int w, int h,
                           const std::string& pfx)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ov.boot.sub_view = DiscPickerSubView::Browse;
    ov.boot.focused_btn = 2;
    ui::detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                  "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot");

    backend->BeginFrame(win);
    ov.boot.sub_view = DiscPickerSubView::PathInput;
    ov.boot.path_input = "/games/bof3/Breath of Fire III (USA).cue";
    ui::detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                  "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot_path_input");
    ov.boot.sub_view = DiscPickerSubView::Browse;
    ov.boot.path_input.clear();
}

void CheckDiscPickerStateDraw(ui::Backend* backend, OverlayState& ov, int w, int h,
                              const std::string& tag, const ui::UITheme& ui_theme)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    backend->BeginFrame(win);
    ui::Probe probe;
    const ui::Canvas canvas(backend, ui::MakeFrame(win, 1.0F, {}), &probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, true, tag);
    CheckProbeContained(probe, "boot-card", tag);
}

void PopulateStressPickerRecents(OverlayState& ov)
{
    ov.boot.recent_discs = {
        {.path = "/games/bof3/game.cue",
         .label = "Remembered disc",
         .detail = "/games/bof3/Breath of Fire III (USA).cue",
         .exists = true},
        {.path = "/games/old/game.cue",
         .label = "Next to executable",
         .detail = "/games/old/game.cue",
         .exists = false},
        {.path = "/games/backup/game.cue",
         .label = "Current folder",
         .detail = "/games/backup/Breath of Fire III (USA).cue",
         .exists = true},
        {.path = "/media/usb/discs/game.cue",
         .label = "Detected location",
         .detail = "/media/usb/discs/game.cue",
         .exists = true},
    };
}

void CheckDiscPickerStates(ui::Backend* backend, OverlayState& ov, int w, int h,
                           const std::string& pfx, const ui::UITheme& ui_theme)
{
    const BootPhase prev_phase = ov.boot_phase;
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    PopulateStressPickerRecents(ov);
    ov.boot.validation = BootValidationKind::Warning;
    ov.boot.validation_heading = "Disc needed";
    ov.boot.validation_detail = "No Breath of Fire III disc was found.";
    ov.boot.attempted_path = "/games/old/game.cue";
    ov.boot.drag_over = false;
    ov.boot.sub_view = DiscPickerSubView::Browse;
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_default", ui_theme);
    ov.boot.drag_over = true;
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_drag", ui_theme);
    ov.boot.drag_over = false;
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "This disc is not the supported USA release (SLUS-00422).";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_error", ui_theme);
    ov.boot.sub_view = DiscPickerSubView::PathInput;
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_error_path", ui_theme);
    ov.boot.sub_view = DiscPickerSubView::Browse;
    ov.boot.path_input.clear();
    ov.boot.validation = BootValidationKind::Success;
    ov.boot.validated_path = "/games/bof3/game.cue";
    ov.boot.validation_heading = "Disc verified";
    ov.boot.validation_detail = "Breath of Fire III (USA, SLUS-00422)";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_success", ui_theme);
    ov.boot.sub_view = DiscPickerSubView::PathInput;
    ov.boot.path_input = "/games/bof3/game.cue";
    CheckDiscPickerStateDraw(backend, ov, w, h, pfx + "picker_path", ui_theme);
    ov.boot.sub_view = DiscPickerSubView::Browse;
    ov.boot.path_input.clear();
    ov.boot.recent_discs.clear();
    ov.boot.validation = BootValidationKind::None;
    ov.boot.validation_heading.clear();
    ov.boot.validation_detail.clear();
    ov.boot.validated_path.clear();
    ov.boot.attempted_path.clear();
    ov.boot_phase = prev_phase;
}

void CheckExtraStructuralSurfaces(ui::Backend* backend, OverlayState& ov,
                                  const RuntimeMetrics& metrics, const Keybindings& bindings,
                                  const ui::UIFrame& frame, int w, int h, const std::string& pfx,
                                  const ui::UITheme& ui_theme)
{
    const std::array<std::string_view, 4> subs = {
        core::kSaveStatesEnabled ? "play.save_states" : "play",
        "gameplay.cheats",
        "play.memory_cards",
        "controls.radial",
    };
    const std::array<const char*, 4> sub_names = {"saves", "boosters", "memcards", "radial_slots"};
    for (std::size_t i = 0; i < subs.size(); ++i)
    {
        CheckStructuralSubview(backend, ov, bindings, frame, w, h, pfx + sub_names[i], ui_theme,
                               subs[i]);
    }
    CheckStepExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
    CheckBootCardSurfaces(backend, ov, w, h, pfx);
    CheckDiscPickerStates(backend, ov, w, h, pfx, ui_theme);
}

void CheckStructuralCase(ui::Backend* backend, OverlayState& ov, const RuntimeMetrics& metrics,
                         const Keybindings& bindings, Size sz, bool game_theme)
{
    const ui::Vec2 win(sz.w, sz.h);
    const int w = static_cast<int>(sz.w);
    const int h = static_cast<int>(sz.h);
    const std::string pfx =
        std::to_string(w) + "x" + std::to_string(h) + (game_theme ? "_game_" : "_neutral_");
    const ui::UITheme ui_theme =
        game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
    const ui::UIFrame frame = ui::MakeFrame(win, 1.0F, {});

    for (int tab = 0; tab < 6; ++tab)
    {
        backend->BeginFrame(win);
        ui::Probe probe;
        const ui::Canvas c(backend, frame, &probe);
        ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
        RootPage(ov.menu);
        ov.menu.expanders["play:advanced"] = (tab == 0);
        ui::Model model;
        InitManualTabs(model);
        ui::detail::BuildMenuModel(ov, model);
        ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
        backend->EndFrame();
        VerifyStructuralProbe(backend, w, h, probe, true, pfx + "tab" + std::to_string(tab));
    }
    ov.menu.expanders.clear();

    backend->BeginFrame(win);
    ui::Probe cprobe;
    const ui::Canvas cc(backend, frame, &cprobe);
    ui::DrawConsole(cc, ov.console, ui::Device::PlayStation, bindings, ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, cprobe, true, pfx + "console");

    CheckHUDStructural(backend, metrics, bindings, frame, w, h, 2, true, pfx + "hud", ui_theme);
    CheckExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
}

void CheckCompactMenuTabs(const Gui& gui, OverlayState& ov, const ui::UITheme& ui_theme)
{
    const ui::Vec2 size{480.0F, 180.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::MenuState st;
    const ui::Layout lay = ui::ComputeLayout(canvas, model, st, ui_theme);
    for (std::size_t i = 0; i < lay.tabs.size(); ++i)
    {
        const ui::Rect tab = lay.tabs[i];
        CHECK(tab.H() >= lay.font);
        CHECK(tab.Inside(lay.rail));
        CHECK((i == 0U || tab.y0 >= lay.tabs[i - 1U].y1));
    }

    const ui::Rect last = lay.tabs.back();
    const ui::Mouse click{{(last.x0 + last.x1) * 0.5F, last.y1 - 1.0F}, true};
    CHECK(ui::Update(canvas, model, st, 0U, click, ui_theme) == ui::Result::None);
    CHECK(st.tab_id == model.tabs.back().id);
    gui.End();
}

ui::Rect MenuFrameFor(const Gui& gui, const ui::UIFrame& frame, OverlayState& ov,
                      const ui::UITheme& ui_theme, const std::string& tag)
{
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, DefaultKeybindings(), 1.0F, "BOF III",
             ui_theme);
    const auto it = std::ranges::find(probe.items, "menu", &ui::ProbeItem::name);
    CHECK_MSG(it != probe.items.end(), tag + " drew no menu frame");
    const ui::Rect panel = it == probe.items.end() ? ui::Rect{} : it->rect;
    const auto dialog = std::ranges::find(probe.items, "dialog", &ui::ProbeItem::name);
    if (dialog != probe.items.end())
    {
        const ui::Rect& d = dialog->rect;
        CHECK_MSG(d.Inside(panel), tag + " dialog outside the frame");
        CHECK_MSG(std::abs((d.x0 + d.x1) - (panel.x0 + panel.x1)) <= 1.0F &&
                      std::abs((d.y0 + d.y1) - (panel.y0 + panel.y1)) <= 1.0F,
                  tag + " dialog not centred on the frame");
    }
    return panel;
}

void CheckStableMenuFrame(const Gui& gui, OverlayState& ov, ui::Vec2 size,
                          const ui::UITheme& ui_theme)
{
    const std::string pfx = std::to_string(static_cast<int>(size.x)) + "x" +
                            std::to_string(static_cast<int>(size.y)) + " stable frame ";
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    gui.Begin(size);
    ov.menu.ResetTransientOnClose();
    ov.menu.tab_id = "play";
    RootPage(ov.menu);
    const ui::Rect want = MenuFrameFor(gui, frame, ov, ui_theme, pfx + "tab 0");
    CHECK_MSG(!want.Empty() && want.Inside(frame.Window()), pfx + "frame outside the window");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto same = [&](const std::string& tag)
    {
        const ui::Rect got = MenuFrameFor(gui, frame, ov, ui_theme, pfx + tag);
        CHECK_MSG(got.x0 == want.x0 && got.y0 == want.y0 && got.x1 == want.x1 && got.y1 == want.y1,
                  pfx + tag + " moved: " + Describe({ui::ProbeKind::Region, "got", got}) + " vs " +
                      Describe({ui::ProbeKind::Region, "tab 0", want}));
    };
    for (int tab = 0; tab < model.tab_count; ++tab)
    {
        ov.menu.tab_id = kTabIds[static_cast<std::size_t>(tab)];
        same("tab " + std::to_string(tab));
        ov.menu.dialog = true;
        ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
        same("tab " + std::to_string(tab) + " dialog");
        ov.menu.dialog = false;
    }
    ov.menu.tab_id = "play";
    constexpr std::array<std::string_view, 8> kSubPages = {
        "play.memory_cards", "gameplay.speed",  "gameplay.fixes", "gameplay.qol",
        "display.rendering", "display.filters", "display.color",  "display.hud",
    };
    for (const std::string_view page : kSubPages)
    {
        ui::detail::NavigateMenuPage(ov, page);
        same("sub view " + std::string(page));
    }
    RootPage(ov.menu);
    ov.menu.tab_id = "play";
    gui.End();
}

void CheckMemCardCacheRefresh()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3_memcard_cache_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    const auto write_card = [&](const std::string& filename, int occupied_slots, bool bump_mtime)
    {
        std::vector<std::uint8_t> card;
        psx::FormatBlankMemCard(card);
        for (int s = 1; s <= occupied_slots; ++s)
        {
            psx::WriteMemCardSlotEntry(card, s, "BASLUS-00422BOF3");
        }
        const std::filesystem::path path = dir / filename;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(card.data()),
                  static_cast<std::streamsize>(card.size()));
        out.close();
        if (bump_mtime)
        {
            const auto old_t = std::filesystem::last_write_time(path, ec);
            std::filesystem::last_write_time(path, old_t + std::chrono::seconds(2), ec);
        }
    };

    write_card("card1.mcr", 0, false);
    write_card("card2.mcr", 1, false);

    OverlayState ov;
    Settings st;
    st.memcard_slot1 = "card1.mcr";
    st.memcard_slot2 = "card2.mcr";
    ov.cfg.host.save_dir = dir;
    ov.cfg.host.settings = &st;
    ui::MenuContext ctx;
    ctx.overlay = &ov;
    ctx.settings = &st;

    const auto build = [&]
    {
        ui::PageBuilder builder(ctx, ui::PageLayoutKind::List);
        ui::detail::BuildMemoryCardsPage(builder, ctx);
        return builder.Rows();
    };

    auto rows = build();
    const ui::Row* del1 = FindRow(rows, "memcard.delete:card1.mcr");
    const ui::Row* del2 = FindRow(rows, "memcard.delete:card2.mcr");
    CHECK((del1 != nullptr && del1->detail && del1->detail() == "0/15 blocks"));
    CHECK((del2 != nullptr && del2->detail && del2->detail() == "1/15 blocks"));

    // Cache hit preserves exact block counts.
    rows = build();
    del1 = FindRow(rows, "memcard.delete:card1.mcr");
    CHECK((del1 != nullptr && del1->detail && del1->detail() == "0/15 blocks"));

    // External modification with updated mtime refreshes only the changed card.
    write_card("card1.mcr", 2, true);
    rows = build();
    del1 = FindRow(rows, "memcard.delete:card1.mcr");
    CHECK((del1 != nullptr && del1->detail && del1->detail() == "2/15 blocks"));

    // Create action invalidates cache immediately and surfaces the new card.
    const ui::Row* create = FindRow(rows, "memcard.create");
    CHECK(create != nullptr);
    if (create != nullptr && create->run)
    {
        create->run();
    }
    rows = build();
    CHECK(FindRow(rows, "memcard.delete:card3.mcr") != nullptr);

    // Delete action invalidates cache immediately and removes the entry.
    del2 = FindRow(rows, "memcard.delete:card2.mcr");
    CHECK(del2 != nullptr);
    if (del2 != nullptr && del2->run)
    {
        del2->run();
    }
    rows = build();
    CHECK(FindRow(rows, "memcard.delete:card2.mcr") == nullptr);

    // Same-tick atomic replacement refreshes via inode/ctime change.
    {
        std::vector<std::uint8_t> card;
        psx::FormatBlankMemCard(card);
        for (int s = 1; s <= 4; ++s)
        {
            psx::WriteMemCardSlotEntry(card, s, "BASLUS-00422BOF3");
        }
        CHECK(core::fs::WriteFileAtomic(dir / "card1.mcr", card));
        rows = build();
        del1 = FindRow(rows, "memcard.delete:card1.mcr");
        CHECK((del1 != nullptr && del1->detail && del1->detail() == "4/15 blocks"));
    }

    // Corrupt non-128 KiB file and dangling symlink are handled safely.
    {
        std::ofstream bad(dir / "bad.mcr", std::ios::binary | std::ios::trunc);
        bad << "not-a-card";
    }
#if !defined(_WIN32)
    std::filesystem::create_symlink(dir / "missing_target.mcr", dir / "dangling.mcr", ec);
#endif
    rows = build();
    const ui::Row* del_bad = FindRow(rows, "memcard.delete:bad.mcr");
    CHECK((del_bad != nullptr && del_bad->detail && del_bad->detail() == "0/15 blocks"));
    CHECK(FindRow(rows, "memcard.delete:dangling.mcr") == nullptr);

    // Deleting the directory evicts all previously cached entries cleanly.
    std::filesystem::remove_all(dir, ec);
    rows = build();
    CHECK(FindRow(rows, "memcard.delete:card1.mcr") == nullptr);
    CHECK(FindRow(rows, "memcard.delete:card3.mcr") == nullptr);
    CHECK(FindRow(rows, "memcard.delete:bad.mcr") == nullptr);
}

void CheckModsIndexAndCategories()
{
    OverlayState ov;
    Settings st;
    ov.cfg.host.settings = &st;
    std::vector<std::string> names = {"Pack Alpha", "Pack Beta"};
    std::vector<bool> enabled = {true, false};
    ov.cfg.mods.count = [&names] { return names.size(); };
    ov.cfg.mods.name = [&names](std::size_t i) { return names[i]; };
    ov.cfg.mods.enabled = [&enabled](std::size_t i) { return enabled[i]; };
    ov.cfg.mods.toggle = [&enabled](std::size_t i)
    {
        enabled[i] = !enabled[i];
        return true;
    };
    ov.cfg.mods.store_refresh = [](std::vector<ModStoreItem>&) { return std::string{}; };
    ov.cfg.mods.store_install = [](std::string_view)
    { return std::pair<bool, std::string>{true, {}}; };
    ov.cfg.mods.store_remove = [](std::string_view)
    { return std::pair<bool, std::string>{true, {}}; };

    const auto make_item =
        [](const char* id, const char* name, const char* cat, bool inst, bool update = false)
    {
        ModStoreItem item;
        item.id = id;
        item.name = name;
        item.version = "1.0";
        item.category = cat;
        item.installed = inst;
        item.update_available = update;
        return item;
    };
    ov.mod_store_loaded = true;
    ov.mod_store_items = {
        make_item("p-alpha", "Pack Alpha", "LANGUAGE", true),
        make_item("p-beta", "Pack Beta", "Visuals", true, true),
        make_item("p-gamma", "Pack Gamma", "Movie", true),
        make_item("p-delta", "Pack Delta", "gameplay", false),
    };

    ui::MenuContext ctx;
    ctx.overlay = &ov;
    ctx.settings = &st;

    const auto build_mods = [&]
    {
        ui::PageBuilder builder(ctx, ui::PageLayoutKind::List);
        ui::detail::BuildModsPage(builder, ctx);
        return builder.Rows();
    };
    const auto build_store = [&]
    {
        ui::PageBuilder builder(ctx, ui::PageLayoutKind::List);
        ui::detail::BuildModStorePage(builder, ctx);
        return builder.Rows();
    };

    auto mods_rows = build_mods();
    const ui::Row* summary = FindRow(mods_rows, "mods.summary");
    CHECK((summary != nullptr && summary->label == "1 Active / 3 Installed"));
    CHECK(FindRow(mods_rows, "mods.store.update_all") != nullptr);
    const ui::Row* toggle_alpha = FindRow(mods_rows, "mod.toggle.0");
    CHECK((toggle_alpha != nullptr && toggle_alpha->pack.on &&
           toggle_alpha->pack.status == ui::PackStatusLabel::Active));

    ov.mod_store_loaded = false;
    const auto idle_rows = build_store();
    CHECK(FindRow(idle_rows, "store.refresh") != nullptr);
    CHECK(FindRow(idle_rows, "store.retry") == nullptr);
    ov.mod_store_loaded = true;
    auto store_rows = build_store();
    const ui::Row* filter = FindRow(store_rows, "store.filter");
    CHECK(filter != nullptr);
    if (filter != nullptr)
    {
        CHECK(filter->options.size() == 6U);
        if (filter->options.size() == 6U)
        {
            CHECK(filter->options[0] == "All (4)");
            CHECK(filter->options[1] == "Installed (3)");
            CHECK(filter->options[2] == "Updates (1)");
            CHECK(filter->options[3] == "Gameplay (1)");
            CHECK(filter->options[4] == "Visuals & UI (2)");
            CHECK(filter->options[5] == "Languages (1)");
        }
    }
    CHECK(FindRow(store_rows, "store.update_all") != nullptr);
    const auto* store_toggle = FindRow(store_rows, "store.toggle:p-alpha");
    CHECK(store_toggle != nullptr);
    if (!store_toggle)
    {
        return;
    }
    CHECK(store_toggle->pack.on);
    int applies = 0;
    ov.cfg.host.on_settings_changed = [&] { ++applies; };
    store_toggle->run();
    CHECK((!enabled[0] && applies == 1));

    // Toggling updates the freshly rebuilt index on the next page build.
    mods_rows = build_mods();
    summary = FindRow(mods_rows, "mods.summary");
    CHECK((summary != nullptr && summary->label == "0 Active / 3 Installed"));

    // Duplicate mod names keep first-match lookup while counting both entries.
    names = {"Dup Mod", "Dup Mod"};
    enabled = {true, false};
    ov.mod_store_items = {
        make_item("dup-1", "Dup Mod", "L10N", true),
        make_item("dup-2", "Unknown Cat", "unknown_cat", false),
        make_item("dup-3", "Empty Cat", "", false),
        make_item("dup-4", "Hud Pack", "HUD", false),
        make_item("dup-5", "Media Pack", "Media", false),
    };
    mods_rows = build_mods();
    summary = FindRow(mods_rows, "mods.summary");
    CHECK((summary != nullptr && summary->label == "1 Active / 2 Installed"));
    const ui::Row* dup_toggle = FindRow(mods_rows, "mod.toggle.0");
    CHECK((dup_toggle != nullptr && dup_toggle->pack.on &&
           dup_toggle->pack.status == ui::PackStatusLabel::Active));
    store_rows = build_store();
    filter = FindRow(store_rows, "store.filter");
    CHECK((filter != nullptr && filter->options.size() == 6U));
    if (filter != nullptr && filter->options.size() == 6U)
    {
        CHECK(filter->options[0] == "All (5)");
        CHECK(filter->options[1] == "Installed (1)");
        CHECK(filter->options[2] == "Updates (0)");
        CHECK(filter->options[3] == "Gameplay (2)");
        CHECK(filter->options[4] == "Visuals & UI (2)");
        CHECK(filter->options[5] == "Languages (1)");
    }

    ov.mod_store_loaded = false;
    ov.mod_store_items.clear();
    ov.mod_store_status.clear();
}

void CheckMenuLayoutReuseAndVisibleDetail(const Gui& gui, const ui::UITheme& ui_theme)
{
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const Keybindings bindings = DefaultKeybindings();
    std::size_t detail_calls = 0U;
    ui::Model model;
    model.tab_count = 1;
    model.tabs.resize(1);
    model.tabs[0].id = "play";
    model.tabs[0].name = "Play";
    model.tab_id = "play";
    for (int i = 0; i < 200; ++i)
    {
        model.tabs[0].rows.push_back(ui::Action(
            "Row " + std::to_string(i), [] {},
            [&detail_calls, i]
            {
                ++detail_calls;
                return "Val " + std::to_string(i);
            }));
    }
    ui::MenuState st;
    st.tab_id = "play";
    st.CurrentFrame().page_id = "play";

    gui.Begin(size);
    const ui::Canvas c(gui.backend.get(), frame);
    (void)ui::Update(c, model, st, 0U, ui::Mouse{}, ui_theme);
    ui::Draw(c, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", ui_theme);
    CHECK(detail_calls > 0U);
    CHECK(detail_calls < 40U);

    detail_calls = 0U;
    (void)ui::Update(c, model, st, kD, ui::Mouse{}, ui_theme);
    ui::Draw(c, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", ui_theme);
    CHECK(st.FocusIndex() == 1);
    CHECK(detail_calls > 0U);
    CHECK(detail_calls < 40U);

    // Resize, font mode change, and row label mutation invalidate cached layout.
    detail_calls = 0U;
    (void)ui::Update(c, model, st, 0U, ui::Mouse{}, ui_theme);
    const std::size_t after_resize_update = detail_calls;
    const ui::Vec2 small_size{640.0F, 360.0F};
    ui::Probe small_probe;
    const ui::Canvas sc(gui.backend.get(), ui::MakeFrame(small_size, 1.0F, {}), &small_probe);
    ui::Draw(sc, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", ui_theme);
    const ui::Rect small_menu = ProbeRegion(small_probe, "menu");
    CHECK((!small_menu.Empty() && small_menu.x1 <= small_size.x));
    CHECK(detail_calls > after_resize_update);

    detail_calls = 0U;
    const ui::NavMask last_key = 1U << static_cast<unsigned>(ui::NavKey::Last);
    ui::Probe probe;
    const ui::Canvas pc(gui.backend.get(), frame, &probe);
    (void)ui::Update(pc, model, st, last_key, ui::Mouse{}, ui_theme);
    ui::Draw(pc, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", ui_theme);
    CHECK(st.FocusIndex() == 199);
    CHECK(detail_calls < 80U);
    const bool drew_last = std::ranges::any_of(probe.items, [](const ui::ProbeItem& it)
                                               { return it.name == "Row 199"; });
    CHECK(drew_last);

    detail_calls = 0U;
    (void)ui::Update(c, model, st, 0U, ui::Mouse{}, ui_theme);
    const std::size_t after_update = detail_calls;
    ui::UITheme other_font = ui_theme;
    other_font.ui_font =
        ui_theme.ui_font == ui::UIFontMode::Game ? ui::UIFontMode::Modern : ui::UIFontMode::Game;
    ui::Draw(c, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", other_font);
    CHECK(detail_calls > after_update);

    model.tabs[0].rows[199].label = "Row 199 Renamed";
    ui::Probe renamed_probe;
    const ui::Canvas rc(gui.backend.get(), frame, &renamed_probe);
    (void)ui::Update(rc, model, st, 0U, ui::Mouse{}, ui_theme);
    model.tabs[0].rows[199].label = "Row 199 After";
    ui::Probe after_probe;
    const ui::Canvas ac(gui.backend.get(), frame, &after_probe);
    ui::Draw(ac, model, st, ui::Device::Keyboard, bindings, 1.0F, "Settings", ui_theme);
    CHECK(std::ranges::any_of(after_probe.items,
                              [](const ui::ProbeItem& it) { return it.name == "Row 199 After"; }));
    gui.End();
}

void TestStructuralThemes()
{
    constexpr std::array<Size, 2> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
    }};
    Gui native;
    Settings settings;
    settings.developer_mode = true;
    FakeInputController input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.host.settings = &settings;
    cfg.host.input = &input;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), MakeTestBakedSkin()));
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;

    CheckCompactMenuTabs(native, ov, ui::MakeNeutralTheme());
    CheckCompactMenuTabs(native, ov, ui::MakeGameTheme(&ov.skin_atlas));
    for (const ui::Vec2 size : {ui::Vec2{480.0F, 270.0F}, ui::Vec2{1280.0F, 720.0F}})
    {
        CheckStableMenuFrame(native, ov, size, ui::MakeGameTheme(&ov.skin_atlas));
        CheckStableMenuFrame(native, ov, size, ui::MakeNeutralTheme());
    }
    for (const Size& sz : kSizes)
    {
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, false);
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, true);
    }
    CheckMemCardCacheRefresh();
    CheckModsIndexAndCategories();
    CheckMenuLayoutReuseAndVisibleDetail(native, ui::MakeNeutralTheme());
    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

} // namespace runtime::test
