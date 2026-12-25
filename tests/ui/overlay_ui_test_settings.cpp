#include "console/pad_bits.h"

#include "../test_util.h"
#include "base/math/geometry.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/feature_flags.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#include "overlay_ui_test_common.h"
#include "platform/input/touch_pad.h"
#include "platform/window/sdl_convert.h"
#include "runtime/dev_room.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "ui/menu/mod_menu_contributor.h"
#include "ui/menu/setting_row.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/console.h"
#include "ui/screens/dev_hud.h"
#include "ui/screens/dev_room.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/settings_internal.h"
#include "ui/screens/update_prompt.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/font_atlas.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{
bool RectMatches(const ui::Rect& a, const ui::Rect& b) noexcept
{
    constexpr float kEps = 0.01F;
    return std::fabs(a.x0 - b.x0) < kEps && std::fabs(a.y0 - b.y0) < kEps &&
           std::fabs(a.x1 - b.x1) < kEps && std::fabs(a.y1 - b.y1) < kEps;
}

bool MatchesVisibleTouchRect(const ui::Rect& rect,
                             const platform::input::TouchPadController& pad) noexcept
{
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        const auto ctrl = static_cast<platform::input::TouchControl>(i);
        if (pad.Visible(ctrl) && RectMatches(rect, pad.Layout().Rect(ctrl)))
        {
            return true;
        }
    }
    return false;
}

void CheckTouchProbeMatchesPad(const ui::Probe& probe,
                               const platform::input::TouchPadController& pad)
{
    std::size_t expected_visible = 0U;
    std::size_t found_touch = 0U;
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        expected_visible += pad.Visible(static_cast<platform::input::TouchControl>(i)) ? 1U : 0U;
    }
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name.starts_with("touch_"))
        {
            ++found_touch;
            CHECK(MatchesVisibleTouchRect(item.rect, pad));
        }
    }
    CHECK(found_touch == expected_visible);
}

void TestTouchControlsDrawMatchesHitTest()
{
    using platform::input::TouchControl;
    using platform::input::TouchLayoutInput;
    using platform::input::TouchPadController;

    Gui gui;
    const ui::Vec2 landscape{1280.0F, 720.0F};
    gui.Begin(landscape);
    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = landscape, .shortcuts = true});
    const ui::Rect dpad_rect = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad_rect.x1 - 4.0F, dpad_rect.y0 + 4.0F}));
    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));

    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(landscape, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.touch_pad = &pad;
    DrawHUDScene(canvas, scene);
    CheckTouchProbeMatchesPad(probe, pad);

    pad.FingerUp(1U);
    pad.FingerUp(2U);
    CHECK(pad.FingerDown(3U, pad.Layout().Rect(TouchControl::Toggle).Centre()));
    CHECK(!pad.Shown());
    ui::Probe hidden_probe;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame, &hidden_probe), scene);
    CheckTouchProbeMatchesPad(hidden_probe, pad);

    pad.FingerUp(3U);
    pad.Configure(TouchLayoutInput{.size = {480.0F, 854.0F}, .shortcuts = false});
    pad.SetGamepadConnected(true);
    ui::Probe pad_probe;
    DrawHUDScene(
        ui::Canvas(gui.backend.get(), ui::MakeFrame({480.0F, 854.0F}, 1.0F, {}), &pad_probe),
        scene);
    CheckTouchProbeMatchesPad(pad_probe, pad);
    gui.End();
}

std::string ReferenceFitText(ui::FontAtlas& atlas, std::string_view text, float size, float max_w,
                             bool bold)
{
    constexpr float kSlack = 0.5F;
    if (atlas.MeasureText(text, size, bold, ui::FontLayout::Default).x <= max_w + kSlack)
    {
        return std::string(text);
    }
    while (!text.empty())
    {
        std::size_t cut = text.size() - 1U;
        while (cut > 0U && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U)
        {
            --cut;
        }
        text = text.substr(0U, cut);
        std::string cand(text);
        cand += "...";
        if (atlas.MeasureText(cand, size, bold, ui::FontLayout::Default).x <= max_w)
        {
            return cand;
        }
    }
    return "...";
}

void TestFontAtlasCacheFitAndDirtyRect()
{
    ui::FontAtlas atlas;
    CHECK(atlas.Init());
    const ui::AtlasDirtyRect init_dirty = atlas.DirtyRect();
    CHECK((atlas.Dirty() && init_dirty.x == 0 && init_dirty.y == 0 &&
           init_dirty.w == atlas.Width() && init_dirty.h == atlas.Height()));
    atlas.ClearDirty();
    CHECK((!atlas.Dirty() && atlas.DirtyRect().Empty()));

    CHECK(atlas.GetGlyph(U'M', 16.0F, false, ui::FontLayout::Default) != nullptr);
    const ui::AtlasDirtyRect single_dirty = atlas.DirtyRect();
    CHECK((atlas.Dirty() && !single_dirty.Empty() && single_dirty.w < atlas.Width() &&
           single_dirty.h < atlas.Height()));

    constexpr std::array<std::string_view, 5> kSamples = {
        "Breath of Fire III Enhanced",
        "Café résumé naïve — 日本語",
        "\xEE\x80\x80 Confirm  \xEE\x80\x81 Cancel",
        "First line\nSecond much longer line",
        "",
    };
    constexpr std::array<float, 6> kWidths = {0.0F, 12.0F, 36.0F, 72.0F, 140.0F, 600.0F};
    for (const std::string_view sample : kSamples)
    {
        for (const float w : kWidths)
        {
            for (const bool bold : {false, true})
            {
                const std::string got =
                    atlas.FitText(sample, 16.0F, w, bold, ui::FontLayout::Default);
                const std::string exp = ReferenceFitText(atlas, sample, 16.0F, w, bold);
                std::string msg = "FitText mismatch for sample='";
                msg.append(sample);
                msg.append("' got='");
                msg.append(got);
                msg.append("' exp='");
                msg.append(exp);
                msg.push_back('\'');
                CHECK_MSG(got == exp, msg);
            }
        }
    }
}

void CheckShopPriceSliders(const ui::Model& model, Settings& settings)
{
    const auto buy =
        std::ranges::find(model.sub_rows, "cheats.shop_buy_percent", &ui::Row::setting_id);
    const auto sell =
        std::ranges::find(model.sub_rows, "cheats.shop_sell_percent", &ui::Row::setting_id);
    CHECK((buy != model.sub_rows.end() && sell != model.sub_rows.end()));
    CHECK((buy->min == 25 && buy->max == 200 && buy->HardMin() == 10 && buy->HardMax() == 300 &&
           buy->step == 5 && buy->get() == 100));
    CHECK((sell->min == 25 && sell->max == 200 && sell->HardMin() == 10 && sell->HardMax() == 300 &&
           sell->step == 5 && sell->get() == 100));
    buy->set(10);
    sell->set(10);
    CHECK((settings.cheats.shop_buy_percent == 10 && settings.cheats.shop_sell_percent == 10));
    buy->set(300);
    sell->set(300);
    CHECK((settings.cheats.shop_buy_percent == 300 && settings.cheats.shop_sell_percent == 300));
    buy->set(100);
    sell->set(100);
}

void CheckQolAndSpeedRows(OverlayState& ov, ui::Model& model)
{
    ov.menu.tab_id = "gameplay";
    ui::detail::NavigateMenuPage(ov, "gameplay.pacing");
    ov.menu.expanders["gameplay.pacing:advanced"] = true;
    ui::detail::BuildMenuModel(ov, model);
    for (const std::string_view id :
         {"qol.fast_run", "qol.fast_run_speed", "qol.desert_compass", "qol.fairy_speed",
          "gameplay.loading_turbo", "qol.fast_cd_load"})
    {
        CHECK(std::ranges::find(model.sub_rows, id, &ui::Row::setting_id) != model.sub_rows.end());
    }
    const auto speed_it =
        std::ranges::find(model.sub_rows, "qol.fast_run_speed", &ui::Row::setting_id);
    CHECK((speed_it != model.sub_rows.end() && speed_it->min == 50 && speed_it->max == 250 &&
           speed_it->step == 5 && speed_it->get() == 150));
}

void CheckCheatBattleRows(OverlayState& ov, Settings& settings, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "gameplay.balance");
    ui::detail::BuildMenuModel(ov, model);
    CHECK((model.sub_breadcrumb == "Gameplay" && model.sub_title == "Balance & Scaling"));
    CHECK(FindSubRowByLabel(model, "Per-Character Level Lock") == nullptr);
    CHECK(std::ranges::find(model.sub_rows, "cheats.second_wind", &ui::Row::setting_id) ==
          model.sub_rows.end());
    const auto curve =
        std::ranges::find(model.sub_rows, "cheats.scaling_curve", &ui::Row::setting_id);
    const auto max_lvl =
        std::ranges::find(model.sub_rows, "cheats.max_level", &ui::Row::setting_id);
    const auto director =
        std::ranges::find(model.sub_rows, "cheats.dragon_trial_director", &ui::Row::setting_id);
    CHECK((curve != model.sub_rows.end() && max_lvl != model.sub_rows.end() &&
           director != model.sub_rows.end()));
    CHECK(std::ranges::find(model.sub_rows, "cheats.scaling_preset", &ui::Row::setting_id) ==
          model.sub_rows.end());
    curve->set(3);
    CHECK((settings.cheats.scaling_curve == 3 && settings.cheats.magic_int_scaling == 125 &&
           settings.cheats.battle_regen_percent == 50 && settings.cheats.spell_crit_percent == 5 &&
           settings.cheats.ap_cost_percent == 125 && !settings.cheats.overdrive_scaling));
    curve->set(4);
    CHECK((settings.cheats.scaling_curve == 4 && settings.cheats.magic_int_scaling == 150 &&
           settings.cheats.spell_crit_percent == 15 && settings.cheats.ap_cost_percent == 75 &&
           settings.cheats.overdrive_scaling));
    curve->set(1);
    CHECK((settings.cheats.scaling_curve == 1 && settings.cheats.magic_int_scaling == 100 &&
           settings.cheats.spell_crit_percent == 5 && settings.cheats.ap_cost_percent == 100 &&
           !settings.cheats.overdrive_scaling));
    max_lvl->set(200);

    ui::detail::NavigateMenuPage(ov, "gameplay.balance.survival");
    ui::detail::BuildMenuModel(ov, model);
    const auto rng_it = std::ranges::find(model.sub_rows, "cheats.rng_mode", &ui::Row::setting_id);
    CHECK((rng_it != model.sub_rows.end() && rng_it->label == "Random Rolls"));
    rng_it->set(1);
    CHECK(settings.rng_mode != runtime::RngMode::Original);
    rng_it->set(0);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    const auto dmg =
        std::ranges::find(model.sub_rows, "cheats.uncapped_damage", &ui::Row::setting_id);
    CHECK(dmg != model.sub_rows.end());
    dmg->set(1);

    ui::detail::NavigateMenuPage(ov, "gameplay.balance.stats");
    ui::detail::BuildMenuModel(ov, model);
    const auto magic =
        std::ranges::find(model.sub_rows, "cheats.magic_int_scaling", &ui::Row::setting_id);
    const auto heal =
        std::ranges::find(model.sub_rows, "cheats.healing_int_scaling", &ui::Row::setting_id);
    CHECK((magic != model.sub_rows.end() && heal != model.sub_rows.end()));
    magic->set(100);
    heal->set(100);
    CHECK((settings.cheats.uncapped_damage && settings.cheats.magic_int_scaling == 100 &&
           settings.cheats.healing_int_scaling == 100 && settings.cheats.scaling_curve != 0 &&
           settings.cheats.max_level == 200));
}

void CheckEncounterRows(OverlayState& ov, Settings& settings, ui::Model& model)
{
    ui::detail::NavigateMenuPage(ov, "gameplay.rewards");
    ui::detail::BuildMenuModel(ov, model);
    const auto enc =
        std::ranges::find(model.sub_rows, "cheats.encounter_rate", &ui::Row::setting_id);
    CHECK((enc != model.sub_rows.end() && enc->slider && enc->min == 0 && enc->max == 300 &&
           enc->HardMin() == 0 && enc->HardMax() == 400 && enc->step == 10));
    for (const int rate : {0, 50, 100, 200, 300, 400})
    {
        enc->set(rate);
        CHECK(settings.cheats.encounter_rate == rate);
    }
    CheckShopPriceSliders(model, settings);
}

void CheckCheatAndQolRows(OverlayState& ov, Settings& settings)
{
    ui::Model model{};
    InitManualTabs(model);
    CheckQolAndSpeedRows(ov, model);
    CheckCheatBattleRows(ov, settings, model);
    CheckEncounterRows(ov, settings, model);
}

void CheckPerCharLevelLockAndNativeMods(OverlayState& ov, Settings& settings)
{
    ui::Model model{};
    InitManualTabs(model);
    ov.menu.tab_id = "gameplay";
    ui::detail::NavigateMenuPage(ov, "gameplay.party_tools");
    ui::detail::BuildMenuModel(ov, model);
    CHECK((OnPage(ov.menu, "gameplay.party_tools") &&
           FindSubRowByLabel(model, "Combat & Survival") == nullptr));
    constexpr std::array<std::string_view, 7> kChars = {
        "Level Lock: Ryu", "Level Lock: Nina", "Level Lock: Garr", "Level Lock: Teepo",
        "Level Lock: Rei", "Level Lock: Momo", "Level Lock: Peco",
    };
    settings.cheats.level_lock = 0;
    for (std::size_t i = 0U; i < kChars.size(); ++i)
    {
        const ui::Row* row = FindSubRowByLabel(model, kChars[i]);
        CHECK((row != nullptr && row->get() == 0));
        row->set(1);
        const unsigned bit = 1U << static_cast<unsigned>(i);
        CHECK(((static_cast<unsigned>(settings.cheats.level_lock) & bit) != 0U && row->get() == 1));
    }
    CHECK(settings.cheats.level_lock == 0x7F);
    for (const std::string_view label : kChars)
    {
        FindSubRowByLabel(model, label)->set(0);
    }
    CHECK(settings.cheats.level_lock == 0);
    ov.menu.PopPage();
    CHECK(!ov.menu.HasSubPage());

    ui::detail::NavigateMenuPage(ov, "system.mods");
    ui::detail::BuildMenuModel(ov, model);
    const ui::Row* native_row = FindSubRowByLabel(model, "Allow Native Code Mods");
    CHECK((native_row != nullptr && !native_row->confirm.empty() && !settings.allow_native_mods));
    native_row->run();
    CHECK(settings.allow_native_mods);
    ui::detail::BuildMenuModel(ov, model);
    native_row = FindSubRowByLabel(model, "Allow Native Code Mods");
    CHECK((native_row != nullptr && native_row->confirm.empty()));
    native_row->run();
    CHECK(!settings.allow_native_mods);
}

void CheckActiveModsBannerAndLegacyRejection()
{
    Settings settings{};
    OverlayState ov{};
    ov.cfg.host.settings = &settings;
    bool mod_on = true;
    ov.cfg.mods.count = [] { return std::size_t{1}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string("Second Wind"); };
    ov.cfg.mods.enabled = [&mod_on](std::size_t) { return mod_on; };
    ov.cfg.mods.toggle = [&mod_on](std::size_t) { return (mod_on = !mod_on, true); };

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::NavigateMenuPage(ov, "gameplay.rewards");
    ui::detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::find(model.sub_rows, "cheats.shared_training", &ui::Row::setting_id) ==
          model.sub_rows.end());

    const auto temp = test_util::MakeTempDir("bof3-legacy-cheats");
    const auto cfg_path = temp / "bof3.toml";
    {
        std::ofstream out(cfg_path);
        out << "[cheats]\nsecond_wind = true\nshared_training = true\n";
    }
    const Settings rejected = ReadSettings(cfg_path);
    CHECK((rejected.cheats.post_battle_recovery == 0 && !rejected.cheats.second_wind));
    CHECK((rejected.cheats.bench_exp_percent == 0 && !rejected.cheats.shared_training));
    std::filesystem::remove_all(temp);
}

void TestPerCharLevelLockAndQolToggles()
{
    Settings settings{};
    OverlayState ov{};
    ov.cfg.host.settings = &settings;
    ov.cfg.mods.count = [] { return std::size_t{0}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string{}; };
    ov.cfg.mods.enabled = [](std::size_t) { return false; };
    ov.cfg.mods.toggle = [](std::size_t) { return false; };
    CheckCheatAndQolRows(ov, settings);
    CheckPerCharLevelLockAndNativeMods(ov, settings);
    CheckActiveModsBannerAndLegacyRejection();
}

void CheckHardcoreCheatsFeature(const Settings& settings, CheatSystem& cheats)
{
    static runtime::CheatFrame s_last_cheat_frame{};
    cheats.BindApply([](const runtime::CheatFrame& f) { s_last_cheat_frame = f; });
    cheats.SetSettings(settings.cheats);
    cheats.Enable();
    CHECK(cheats.IsEnabled());
    cheats.BeforeFrame();
    CHECK((s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 100 &&
           s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0x7FU));

    cheats.SetHardcoreLocked(true);
    CHECK((cheats.IsHardcoreLocked() && !cheats.IsEnabled()));
    cheats.Enable();
    CHECK(!cheats.IsEnabled());
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();
    cheats.BeforeFrame();
    CHECK((!s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 0 &&
           !s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0U &&
           s_last_cheat_frame.rng_mode == 0 && s_last_cheat_frame.learn_rate_percent == 100 &&
           s_last_cheat_frame.steal_rate_percent == 100 &&
           s_last_cheat_frame.escape_rate_percent == 100 &&
           s_last_cheat_frame.encounter_rate_percent == 100 &&
           s_last_cheat_frame.shop_buy_percent == 100 &&
           s_last_cheat_frame.shop_sell_percent == 100 && !s_last_cheat_frame.restore_party &&
           !s_last_cheat_frame.max_currency));
}

void CheckHardcoreOverlayLockout(Settings& settings, CheatSystem& cheats)
{
    OverlayState ov{};
    ov.cfg.host.settings = &settings;
    ov.cfg.host.cheats = &cheats;
    ov.cfg.host.ra_hardcore = true;
    ov.cfg.mods.count = [] { return std::size_t{1}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string("Mod"); };
    ov.cfg.mods.enabled = [](std::size_t) { return false; };
    ov.cfg.mods.toggle = [](std::size_t) { return true; };

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(ui::detail::AssistsLocked(ov));
    CHECK((!HasRowLabel(model[kTabPlay], "Save States") &&
           !HasRowLabel(model[kTabPlay], "Rewind Timeline") &&
           !HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabPlay], "Pocket Guide")));
    CHECK(HasRowLabel(model[kTabSystem], "Guides & Pocket Guide"));
    CHECK((!HasRowLabel(model[kTabGameplay], "Cheats & Assists") &&
           !HasRowLabel(model[kTabGameplay], "Quality of Life") &&
           !HasRowLabel(model[kTabGameplay], "Mods")));

    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::ToggleFastForward);
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::OpenRewind);
    CHECK((!ov.fast_forward_active && ov.mode == OverlayMode::Hidden));
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::TogglePocketGuide);
    CHECK(ov.mode == OverlayMode::PocketGuide);
    ui::detail::CloseAllMenus(ov);

    ui::ConsoleState con{};
    ui::ExecuteConsoleCommand(con, "heal_party", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    settings.cheats.uncapped_damage = false;
    ui::ExecuteConsoleCommand(con, "set cheats.uncapped_damage true", ov);
    CHECK(!settings.cheats.uncapped_damage);

    ov.cfg.host.ra_hardcore = false;
    bool live_hc = false;
    ov.cfg.host.is_hardcore = [&live_hc] { return live_hc; };
    CHECK(!ui::detail::AssistsLocked(ov));
    live_hc = true;
    CHECK(ui::detail::AssistsLocked(ov));
}

void TestHardcoreAndVanillaLockout()
{
    Settings settings{};
    settings.cheats.uncapped_damage = true;
    settings.cheats.magic_int_scaling = 100;
    settings.cheats.desert_compass = true;
    settings.cheats.level_lock = 0x7F;
    settings.cheats.encounter_rate = 0;
    settings.cheats.fairy_speed = 5;
    settings.cheats.learn_rate_mode = 3;
    settings.cheats.shop_buy_percent = 300;
    settings.cheats.shop_sell_percent = 25;
    settings.rng_mode = runtime::RngMode::Modern;
    settings.allow_native_mods = true;
    settings.rewind_enabled = true;

    CheatSystem cheats;
    CheckHardcoreCheatsFeature(settings, cheats);
    CheckHardcoreOverlayLockout(settings, cheats);
}

bool SectionHasToken(const ui::CodexSection& sec, std::string_view token)
{
    return std::ranges::any_of(sec.lines,
                               [token](std::string_view line) { return line.contains(token); });
}

void CheckBuiltInCodexContent()
{
    const auto sections = ui::BuiltInCodexSections();
    CHECK(sections.size() == 19U);
    bool found_east = false;
    bool found_infinity = false;
    bool found_bunyan = false;
    bool found_advisor = false;
    bool found_formats = false;
    const ui::UITheme theme = ui::MakeNeutralTheme();
    for (const ui::CodexSection& sec : sections)
    {
        CHECK(
            (!sec.id.empty() && !sec.title.empty() && !sec.subtitle.empty() && !sec.lines.empty()));
        CHECK(!ui::CodexCategoryLabel(sec.category).empty());
        const ui::Color4 cat_col = ui::CodexCategoryColor(sec.category, theme);
        CHECK(cat_col.a > 0.0F);
        std::string full_md;
        for (std::string_view line : sec.lines)
        {
            CHECK(!line.contains("-----"));
            CHECK(!line.contains(" -- "));
            CHECK(!line.contains("\xE2\x80\x94"));
            CHECK(!line.contains("\xE2\x80\x93"));
            full_md.append(line);
            full_md.push_back('\n');
        }
        const ui::MarkdownDocument doc = ui::ParseMarkdown(full_md);
        CHECK(!doc.Empty());
        found_east = found_east || (sec.id == "desert" && SectionHasToken(sec, "EAST"));
        found_infinity = found_infinity || (sec.id == "genes" && SectionHasToken(sec, "Infinity"));
        found_bunyan = found_bunyan || (sec.id == "masters" && SectionHasToken(sec, "Bunyan"));
        found_advisor = found_advisor ||
                        (sec.id == "build_advisor" && SectionHasToken(sec, "Three Golden Rules") &&
                         SectionHasToken(sec, "Quick Summary Cheat Sheet") &&
                         SectionHasToken(sec, "Skill Mule"));
        found_formats = found_formats || (sec.id == "start" && sec.lines.front().starts_with("# "));
    }
    CHECK((found_east && found_infinity && found_bunyan && found_advisor && found_formats));
    for (const std::string_view id :
         {"start", "walkthrough", "characters", "genes", "forms", "masters", "build_advisor",
          "skills", "examine", "combat", "bosses", "equipment", "items", "shops", "desert",
          "fishing", "fairy", "secrets", "enhanced"})
    {
        CHECK(std::ranges::any_of(sections, [id](const auto& s) { return s.id == id; }));
    }
}

void CheckPocketGuideResponsiveViewports()
{
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const Keybindings bindings = DefaultKeybindings();
    constexpr std::array<ui::Vec2, 3> kViewports = {{
        {1280.0F, 720.0F},
        {1920.0F, 1080.0F},
        {480.0F, 960.0F},
    }};
    for (const ui::Vec2 size : kViewports)
    {
        Gui gui;
        gui.Begin(size);
        const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
        ui::PocketGuideState guide;
        guide.Open({}, {});
        const ui::PocketGuideLayout index_lay =
            ui::ComputePocketGuideLayout(canvas, guide, ui_theme);
        CHECK((index_lay.ui_scale >= 0.85F && index_lay.ui_scale <= 1.45F));
        CHECK(!index_lay.summary_banner.Empty());
        CHECK(index_lay.summary_banner.y0 >= index_lay.header.y1);
        CHECK(index_lay.sidebar.y0 >= index_lay.summary_banner.y1);
        CHECK(index_lay.sidebar.y1 <= index_lay.footer.y0);
        CHECK(!index_lay.sidebar_rows.empty());
        ui::DrawPocketGuide(canvas, guide, ui::Device::Keyboard, bindings, ui_theme);

        guide.SelectCodexSection(8); // Combat Mechanics & Scaling
        guide.OpenReader();
        const ui::PocketGuideLayout reader_lay =
            ui::ComputePocketGuideLayout(canvas, guide, ui_theme);
        CHECK(reader_lay.content.y0 >= reader_lay.header.y1);
        CHECK(reader_lay.content.y1 <= reader_lay.footer.y0);
        CHECK((reader_lay.content.W() > 0.0F && reader_lay.content.H() > 0.0F));
        ui::DrawPocketGuide(canvas, guide, ui::Device::Keyboard, bindings, ui_theme);
        gui.End();
    }
}

void CheckGuideWrapping()
{
    const std::vector<std::string> raw = {
        "Short line",
        "One two three four five six seven eight nine ten eleven twelve",
        "SupercalifragilisticexpialidociousTokenWithoutSpaces",
    };
    const auto wrapped = ui::WrapMonospaceLines(raw, 24U);
    CHECK(wrapped.size() >= 5U);
    CHECK(std::ranges::all_of(wrapped, [](const ui::WrappedGuideLine& wl)
                              { return wl.text.size() <= 24U; }));

    const std::vector<std::string> styled = {
        "# Heading", "- bullet item", "Header", "------  ------", "Body text", "-----",
    };
    const auto marked = ui::WrapMonospaceLines(styled, 72U);
    CHECK(marked.size() == styled.size());
    CHECK((marked[0].kind == ui::GuideLineKind::Heading && marked[0].text == "Heading"));
    CHECK((marked[1].kind == ui::GuideLineKind::Bullet && marked[1].text == "- bullet item"));
    CHECK(marked[2].kind == ui::GuideLineKind::TableHeader);
    CHECK(marked[3].kind == ui::GuideLineKind::TableRule);
    CHECK(marked[4].kind == ui::GuideLineKind::Body);
    CHECK(marked[5].kind == ui::GuideLineKind::Rule);
}

void CheckBuiltInCodexAndWrap()
{
    CheckBuiltInCodexContent();
    CheckGuideWrapping();
    CheckPocketGuideResponsiveViewports();
}

std::filesystem::path CreateTestGuidesDir(const std::filesystem::path& temp)
{
    const auto guides_dir = temp / "guides";
    std::filesystem::create_directories(guides_dir);
    std::ofstream wt(guides_dir / "walkthrough.txt");
    for (int i = 1; i <= 40; ++i)
    {
        wt << "Step " << i << ": Explore Wyndia and check Manillo fishing spots.\n";
    }
    wt << "Secret Boss Tip: Bring Kaiser Dragon with Radiance and Trance!\n";
    std::ofstream md(guides_dir / "masters.md");
    md << "# Masters Notes\nBunyan gives +2 PWR and +2 HP.\nMeryleep gives +2 AGL.\n";
    std::ofstream png(guides_dir / "ignored.png");
    png << "not a text guide";
    return guides_dir;
}

int CheckPocketGuideSession(const ui::Canvas& canvas, const Keybindings& bindings,
                            const std::filesystem::path& guides_dir,
                            const std::filesystem::path& bookmarks_file)
{
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    auto guide = std::make_unique<ui::PocketGuideState>();
    guide->Open({guides_dir}, bookmarks_file);
    CHECK((guide->tab == ui::PocketGuideTab::Codex && !guide->in_reader &&
           guide->files.size() == 2U));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Down), {}, ui_theme) &&
           guide->codex_section == 1 && !guide->in_reader));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Confirm), {}, ui_theme) &&
           guide->in_reader));
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           !guide->in_reader && guide->codex_section == 1));

    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::LocalGuides));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::Codex));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabPrev), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::LocalGuides));

    guide->SelectFile(1);
    guide->OpenReader();
    guide->SetSearchQuery("Kaiser", true);
    CHECK(guide->search_matches.size() == 1U);
    guide->SetSearchQuery("", false);
    const ui::PocketGuideLayout lay = ui::ComputePocketGuideLayout(canvas, *guide, ui_theme);
    const ui::Vec2 mid{(lay.content.x0 + lay.content.x1) * 0.5F,
                       (lay.content.y0 + lay.content.y1) * 0.5F};
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, 0U, {mid, false, false, -3.0F}, ui_theme));
    const int saved_scroll = guide->CurrentScroll();
    CHECK(saved_scroll > 0);
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);

    guide->search_active = true;
    guide->SetSearchQuery("Kai", true);
    ui::TextInputEvent bs_ev{};
    bs_ev.backspace = true;
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, bs_ev, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           guide->search_active && guide->search_query == "Ka"));
    ui::TextInputEvent esc_ev{};
    esc_ev.escape = true;
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, esc_ev, 0U, {}, ui_theme) &&
           !guide->search_active));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           !guide->in_reader && guide->file_index == 1));
    CHECK(ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme));
    guide->FlushBookmarks();
    CHECK(std::filesystem::exists(bookmarks_file));
    return saved_scroll;
}

void CheckPocketGuideInteraction(const std::filesystem::path& guides_dir,
                                 const std::filesystem::path& bookmarks_file)
{
    Gui gui;
    const ui::Vec2 size{1024.0F, 640.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    const Keybindings bindings = DefaultKeybindings();
    const int saved_scroll = CheckPocketGuideSession(canvas, bindings, guides_dir, bookmarks_file);

    auto reopened = std::make_unique<ui::PocketGuideState>();
    reopened->Open({guides_dir}, bookmarks_file);
    CHECK((reopened->tab == ui::PocketGuideTab::LocalGuides && reopened->file_index == 1 &&
           reopened->CurrentScroll() == saved_scroll));
    gui.End();
}

void TestPocketGuideCodexAndLocalReader()
{
    CheckBuiltInCodexAndWrap();
    const auto temp = test_util::MakeTempDir("bof3-pocket-guide");
    const auto guides_dir = CreateTestGuidesDir(temp);
    const std::array<std::filesystem::path, 1> dirs{guides_dir};
    const auto scanned = ui::ScanLocalGuides(dirs);
    CHECK((scanned.size() == 2U && scanned[0].name == "masters.md" &&
           scanned[1].name == "walkthrough.txt"));
    CheckPocketGuideInteraction(guides_dir, temp / "guide_bookmarks.toml");
    std::filesystem::remove_all(temp);
}

void CheckDigitalNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kDigital{.digital = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    std::vector<float> repeats;
    float elapsed = 0.0F;
    for (int i = 0; i < 250; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kDigital, 0.01F) & kDown) != 0U)
        {
            repeats.push_back(elapsed);
        }
    }
    CHECK(repeats.size() >= 4U);
    if (repeats.size() >= 4U)
    {
        CHECK(std::fabs(repeats[0] - ui::kUIRepeatDelayDigitalSec) <= kTolerance);
        const float first_interval = repeats[1] - repeats[0];
        const float second_interval = repeats[2] - repeats[1];
        CHECK(std::fabs(first_interval - ui::kUIRepeatIntervalDigitalSec) <= kTolerance);
        CHECK(std::fabs(second_interval - (ui::kUIRepeatIntervalDigitalSec * ui::kUIRepeatDecay)) <=
              kTolerance);
        for (std::size_t i = 2U; i < repeats.size(); ++i)
        {
            CHECK_MSG(repeats[i] - repeats[i - 1U] >= ui::kUIRepeatMinIntervalSec - kTolerance,
                      "repeat interval stays above the minimum");
        }
    }
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    CHECK(nav.Update(kDigital, 0.016F) == 0U);
}

void CheckAnalogNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kAnalog{.analog = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kAnalog, 0.016F) == kDown);
    float elapsed = 0.0F;
    bool repeated = false;
    bool fired_before_analog_delay = false;
    for (int i = 0; i < 80; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kAnalog, 0.01F) & kDown) != 0U)
        {
            repeated = true;
            if (elapsed < ui::kUIRepeatDelayDigitalSec)
            {
                fired_before_analog_delay = true;
            }
            break;
        }
    }
    CHECK((repeated && !fired_before_analog_delay));
    CHECK((elapsed >= ui::kUIRepeatDelayAnalogSec - kTolerance &&
           elapsed <= ui::kUIRepeatDelayAnalogSec + kTolerance));
}

void CheckNavRepeatCadence()
{
    CheckDigitalNavRepeatCadence();
    CheckAnalogNavRepeatCadence();
}

void CheckNavSampling()
{
    ui::NavSampler sampler;
    PadDeviceState dpad{};
    dpad.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = true;
    const ui::NavSample dpad_sample = sampler.Sample(dpad);
    CHECK((dpad_sample.digital == ui::Bit(ui::NavKey::Down) && dpad_sample.analog == 0U));

    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_UP] = true;
    const ui::NavSample key_sample = sampler.Sample({}, keys);
    CHECK(((key_sample.digital & ui::Bit(ui::NavKey::Up)) != 0U && key_sample.analog == 0U));

    PadDeviceState stick{};
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == 0U);
    stick.left_x = 0.55F;
    ui::NavSample sample = sampler.Sample(stick);
    CHECK((sample.analog == ui::Bit(ui::NavKey::Right) && sample.digital == 0U));
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == ui::Bit(ui::NavKey::Right));
    stick.left_x = 0.25F;
    CHECK(sampler.Sample(stick).analog == 0U);

    ui::NavSampler mixed;
    PadDeviceState both = stick;
    both.left_x = 0.80F;
    both.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = true;
    sample = mixed.Sample(both);
    CHECK((sample.digital == ui::Bit(ui::NavKey::Up) && sample.analog == 0U));

    PadDeviceState diagonal{};
    diagonal.left_x = 0.70F;
    diagonal.left_y = 0.70F;
    ui::NavSampler axis;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.80F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.95F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
    diagonal.left_y = 0.80F;
    diagonal.left_x = 0.70F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
}

void CheckKeyRepeatFiltering()
{
    ui::TextInputEvent event{};
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.repeat = true;
    for (const SDL_Keycode code :
         {SDLK_RETURN, SDLK_ESCAPE, SDLK_TAB, SDLK_UP, SDLK_DOWN, SDLK_PAGEUP, SDLK_PAGEDOWN})
    {
        key.key.key = code;
        ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), event);
    }
    CHECK((!event.enter && !event.escape && !event.tab && !event.up && !event.down &&
           !event.page_up && !event.page_down));
    key.key.key = SDLK_BACKSPACE;
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), event);
    CHECK(event.backspace);

    ui::TextInputEvent pressed{};
    key.key.repeat = false;
    key.key.key = SDLK_RETURN;
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), pressed);
    CHECK(pressed.enter);
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "abc";
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(text)), pressed);
    CHECK(pressed.text == "abc");
}

void CheckTransitionBufferFiltering()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kHeldDown{.digital = kDown};
    ui::NavInput buffered;
    buffered.RearmForTransition(kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);

    ui::NavInput released;
    released.RearmForTransition(kDown);
    CHECK(released.Update(kHeldDown, 0.016F) == 0U);
    CHECK(released.Update({}, 0.016F) == 0U);
    CHECK(released.Update(kHeldDown, 0.016F) == kDown);

    ui::NavInput hard_rearm;
    hard_rearm.Rearm(kDown);
    for (int i = 0; i < 40; ++i)
    {
        CHECK(hard_rearm.Update(kHeldDown, 0.016F) == 0U);
    }
    CHECK(hard_rearm.Update({}, 0.016F) == 0U);
    CHECK(hard_rearm.Update(kHeldDown, 0.016F) == kDown);
}

void CheckMenuInteractionStateMachine(const ui::Canvas& canvas)
{
    MenuFixture fx;
    ui::MenuState st{};
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Rows);
    st.in_tabs = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Tabs);
    st.in_tabs = false;
    st.BeginEdit(0, 0);
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::EditValue);
    st.dialog = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Dialog);
    st.dialog = false;
    st.ClearEdit();
    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Grid);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;

    int ran = 0;
    st.dialog = true;
    st.dialog_btn = 0;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    CHECK(ui::Update(canvas, fx.model, st, kD, {}) == ui::Result::None);
    CHECK((st.dialog && st.dialog_btn == 1));
    CHECK(ui::Update(canvas, fx.model, st, kU, {}) == ui::Result::None);
    CHECK((st.dialog && st.dialog_btn == 0));
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::None);
    CHECK((!st.dialog && !st.dialog_run && ran == 0));

    st.dialog = true;
    st.dialog_btn = 1;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    const ui::Mouse scrim{{lay.panel.x0 + 1.0F, lay.panel.y0 + 1.0F}, true};
    CHECK(ui::Update(canvas, fx.model, st, 0U, scrim) == ui::Result::None);
    CHECK((!st.dialog && ran == 0));

    SetFocus(st, 3);
    st.BeginEdit(3, fx.slider);
    CHECK(ui::Update(canvas, fx.model, st, kR, {}) == ui::Result::Changed);
    CHECK(fx.slider == 60);
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::Changed);
    CHECK((fx.slider == 50 && !st.IsEditing()));
}

void CheckUnlockedLevelingSpeedSlider(const ui::Canvas& canvas)
{
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    const auto* leveling = FindSetting("cheats.leveling_speed");
    CHECK(leveling != nullptr);
    if (leveling == nullptr)
    {
        return;
    }
    Settings profile;
    profile.cheats.leveling_speed = 250;
    const auto row = ui::MakeSettingRow(*leveling, profile);
    CHECK((row.min == leveling->int_min && row.max == leveling->int_max));
    CHECK((row.has_hard_bounds && row.HardMin() == 0 && row.HardMax() == 500 && row.step == 25));
    ui::Model model;
    ui::Tab tab{.id = "play", .root_page = "play", .name = "Play", .help = {}, .rows = {row}};
    model.tabs.push_back(std::move(tab));
    model.tab_count = 1;
    ui::MenuState st;
    st.tab_id = "play";
    SetFocus(st, 0);
    st.BeginEdit(0, row.get());
    CHECK(ui::Update(canvas, model, st, kRight, {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250 + row.step);
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250);
    profile.cheats.leveling_speed = 450;
    st.BeginEdit(0, row.get());
    st.step_multiplier = 25;
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 0);
}

void CheckSliderHoldRampAndCoarseStep(const ui::Canvas& canvas)
{
    ui::NavInput nav;
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    constexpr ui::NavSample kDigital{.digital = kRight};
    CHECK((nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1));
    bool hit_mid = false;
    bool hit_fast = false;
    bool hit_ultra = false;
    for (int i = 0; i < 360; ++i)
    {
        if (const ui::NavMask f = nav.Update(kDigital, 0.016F); f != 0U)
        {
            const int m = nav.StepMultiplier(f);
            hit_mid = hit_mid || (m == 5);
            hit_fast = hit_fast || (m == 10);
            hit_ultra = hit_ultra || (m == 25);
        }
    }
    // Unlocked IntRange settings keep UI slider hints separate from hard bounds and never snap
    // out-of-range values back down on focus, step, or draw.
    CheckUnlockedLevelingSpeedSlider(canvas);
    CHECK((hit_mid && hit_fast && hit_ultra));
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK((nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1));

    ui::Model model;

    InitManualTabs(model);
    int price = 100;
    model[kTabPlay].rows.push_back(ui::Slider(
        "Shop Buy Price", 25, 300, 5, "%", [&price] { return price; },
        [&price](int v) { price = v; }));
    ui::MenuState st{};
    st.BeginEdit(0, 100);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarseNext), {});
    CHECK(price == 125);
    st.step_multiplier = 10;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Right), {});
    CHECK(price == 175);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarsePrev), {});
    CHECK(price == 150);
}

void TestNavigationStateMachines()
{
    CheckNavSampling();
    CheckKeyRepeatFiltering();
    CheckTransitionBufferFiltering();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckMenuInteractionStateMachine(canvas);
    gui.End();
}

void TestNavigationRepeatAndCyclicTabs()
{
    CheckNavRepeatCadence();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckSliderHoldRampAndCoarseStep(canvas);
    MenuFixture fx;
    ui::MenuState st{};
    st.tab_id = kTabIds[0];
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.tab_id == fx.model.tabs.back().id);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.tab_id == "play");

    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    fx.model.grid.actions.resize(3U);
    fx.model.grid.cards.resize(1U);
    ShowTestPage(st, "play.save_states");
    st.grid_action = 0;
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.grid_action == 2);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.grid_action == 0);

    RootPage(st);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;
    fx.model.grid = {};
    ui::Model tall;
    InitManualTabs(tall);
    tall[kTabPlay].rows.assign(30U, ui::Action("Item", [] {}));
    int slider_val = 50;
    tall[kTabPlay].rows[0] = ui::Slider(
        "Volume", 0, 100, 10, "%", [&slider_val] { return slider_val; },
        [&slider_val](int v) { slider_val = v; });
    SetTabFocus(st, kTabPlay, 0);
    st.BeginEdit(0, 50);
    CHECK(st.IsEditing());
    const ui::Layout lay = ui::ComputeLayout(canvas, tall, st);
    const ui::Vec2 list_mid{(lay.list_frame.x0 + lay.list_frame.x1) * 0.5F,
                            (lay.list_frame.y0 + lay.list_frame.y1) * 0.5F};
    (void)ui::Update(canvas, tall, st, 0U, {list_mid, false, false, -2.0F});
    CHECK(!st.IsEditing());
    gui.End();
}

void CheckRowsUnique(std::span<const ui::Row> rows, std::string_view where,
                     std::set<std::string>& seen_setting_ids)
{
    std::set<std::string> local_labels;
    for (const ui::Row& r : rows)
    {
        if (r.kind == ui::Row::Kind::Header)
        {
            continue;
        }
        CHECK_MSG(local_labels.insert(r.label).second,
                  "Duplicate row label '" + r.label + "' in " + std::string(where));
        if (!r.setting_id.empty())
        {
            CHECK_MSG(seen_setting_ids.insert(std::string(r.setting_id)).second,
                      "Duplicate setting_id '" + std::string(r.setting_id) + "' in " +
                          std::string(where));
        }
    }
}

void CheckRadialSlotChoicesUnique(const OverlayState& ov)
{
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec == nullptr)
    {
        return;
    }
    std::set<std::string> radial_names;
    std::set<std::string> radial_labels;
    for (const DynamicChoice& c : ov.dynamic_choices.Resolve(*slot_spec))
    {
        CHECK_MSG(radial_names.insert(c.config_name).second,
                  "Duplicate radial config_name: " + c.config_name);
        CHECK_MSG(radial_labels.insert(c.label).second, "Duplicate radial label: " + c.label);
    }
}

void CheckAllSettingsSubViewsUnique(OverlayState& ov, std::set<std::string>& seen_setting_ids)
{
    constexpr std::array<std::string_view, 11> kPages = {
        "gameplay.pacing",   "gameplay.balance",     "gameplay.rewards", "gameplay.party_tools",
        "display.rendering", "display.color",        "display.hud",      "display.atmosphere",
        "controls.sticks",   "system.accessibility", "system.mods",
    };
    ui::Model model{};
    InitManualTabs(model);
    for (const std::string_view page : kPages)
    {
        ui::detail::NavigateMenuPage(ov, page);
        ov.menu.expanders[std::string(page) + ":advanced"] = true;
        ov.menu.expanders[std::string(page) + ":section:Lighting & Shadows"] = true;
        ov.menu.expanders[std::string(page) + ":section:Time & Weather"] = true;
        ov.menu.expanders[std::string(page) + ":section:Color & Surfaces"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:" + std::string(page), seen_setting_ids);
    }
    if constexpr (runtime::kSaveStatesEnabled)
    {
        ui::detail::NavigateMenuPage(ov, "gameplay.recovery");
        ov.menu.expanders["gameplay.recovery:advanced"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:gameplay.recovery", seen_setting_ids);
    }
}

void TestZeroDuplicateOverlayEntries()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    cfg.mods.count = [] { return std::size_t{0}; };
    cfg.mods.name = [](std::size_t) { return std::string{}; };
    cfg.mods.enabled = [](std::size_t) { return false; };
    cfg.mods.toggle = [](std::size_t) { return false; };
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.menu.ResetTransientOnClose();

    std::set<std::string> seen_setting_ids;
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    for (int t = 0; t < model.tab_count; ++t)
    {
        CheckRowsUnique(model[static_cast<std::size_t>(t)].rows,
                        "tab:" + model[static_cast<std::size_t>(t)].name, seen_setting_ids);
    }
    CheckAllSettingsSubViewsUnique(ov, seen_setting_ids);
    CheckRadialSlotChoicesUnique(ov);
    controller.Close();
}

void QueueLeftClick(ui::Backend& backend, ui::Vec2 size, ui::Vec2 pos)
{
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = pos.x;
    down.button.y = pos.y;
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    backend.ProcessEvent(platform::detail::TranslateEvent(&(down)));
    backend.ProcessEvent(platform::detail::TranslateEvent(&(up)));
    backend.BeginFrame(size);
}

void CheckPocketGuideTitleClickGate(OverlayController& controller, OverlayState& ov,
                                    ui::Backend& backend, const ui::Vec2& size,
                                    const ui::UIFrame& frame, runtime::TitleSettingsRow& last_row)
{
    const ui::Vec2 row_pos{320.0F, 304.0F};
    QueueLeftClick(backend, size, row_pos);
    CHECK(backend.Input().mouse_left_clicked);

    ui::detail::OpenPocketGuide(ov);
    CHECK((ov.mode == OverlayMode::PocketGuide && ov.menu_alpha == 0.0F));
    CHECK(ov.title_settings.confirm_sound_vblanks == 0U);
    CHECK(!backend.Input().mouse_left_clicked);

    ui::detail::CloseAllMenus(ov);
    CHECK((ov.mode == OverlayMode::Hidden && !ov.title_settings.opened &&
           ov.title_settings.selected));
    CHECK(last_row == runtime::TitleSettingsRow::Lit);
    CHECK((ov.title_settings.last_pad == 0U && ov.title_settings.consumed_pad == 0U));
    CHECK(!backend.Input().mouse_left_clicked);

    // Drawing title settings while suppressed must not latch a click even when Hidden and ready.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, false);
    CHECK((!ov.title_settings.clicked && !ov.title_settings.hovered));

    // Re-enabling input lets a click on the title row latch normally.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, true);
    CHECK((ov.title_settings.hovered && ov.title_settings.clicked));
    ov.title_settings.clicked = false;
    CHECK(
        (controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U && !ov.title_settings.selected));
}

void TestPocketGuideOverlayTransitionAndTitleMenu()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    static runtime::TitleMenu s_menu;
    static runtime::TitleSettingsRow s_last_row;
    s_menu = runtime::TitleMenu{
        .ready = true,
        .first_choice_selected = true,
        .last_choice_selected = false,
        .native_sprite_active = true,
        .confirm_buttons = psx::detail::kCross,
        .cancel_buttons = psx::detail::kCircle,
        .next_choice_y = 0.633F,
        .opacity = 1.0F,
        .brightness = 0.5F,
    };
    s_last_row = runtime::TitleSettingsRow::Hidden;
    game.read_title_menu = [] { return s_menu; };
    game.title_menu_action = [](runtime::TitleMenuAction) {};
    game.show_title_settings = [](runtime::TitleSettingsRow row) { s_last_row = row; };

    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;

    const ui::Vec2 size{640.0F, 480.0F};
    const auto frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
    gui.backend->BeginFrame(size);
    ov.mode = OverlayMode::MainMenu;
    ov.menu_alpha = 1.0F;
    ov.title_settings.opened = true;
    ov.title_settings.confirm_sound_vblanks = 96U;
    ov.title_settings.last_pad = psx::detail::kUp;
    ov.title_settings.consumed_pad = psx::detail::kCross;
    CheckPocketGuideTitleClickGate(controller, ov, *gui.backend, size, frame, s_last_row);
    controller.Close();
}

OverlayConfig MakeReplTestConfig(Settings& settings)
{
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.dev.console_eval_lua = [](std::string_view code) -> std::pair<bool, std::string>
    { return {true, "eval:" + std::string(code)}; };
    cfg.dev.console_script_cmd = [](std::string_view name,
                                    std::string_view args) -> std::optional<std::string>
    {
        if (name == "greet")
        {
            return "hello " + std::string(args);
        }
        return std::nullopt;
    };
    cfg.dev.console_script_cmds = []() -> std::vector<std::pair<std::string, std::string>>
    { return {{"greet", "say hi"}}; };
    cfg.dev.console_mods_list = []() -> std::string { return "mods: demo@1.0"; };
    cfg.dev.console_mods_reload = []() -> std::string { return "reloaded 1 script mod(s)"; };
    return cfg;
}

void TestConsoleReplAndScriptCommands()
{
    Settings settings{};
    settings.developer_mode = false;
    OverlayController controller;
    controller.Install(MakeReplTestConfig(settings));
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};

    // Gated off without developer_mode.
    ui::ExecuteConsoleCommand(con, "lua return 1 + 1", ov);
    CHECK((!con.output.empty() && con.output.back().contains("Developer mode")));

    settings.developer_mode = true;
    ui::ExecuteConsoleCommand(con, "lua return 2 + 2", ov);
    CHECK((!con.output.empty() && con.output.back() == "eval:return 2 + 2"));
    ui::ExecuteConsoleCommand(con, "mods", ov);
    CHECK((!con.output.empty() && con.output.back() == "mods: demo@1.0"));
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK((!con.output.empty() && con.output.back() == "reloaded 1 script mod(s)"));
    ui::ExecuteConsoleCommand(con, "greet Ryu", ov);
    CHECK((!con.output.empty() && con.output.back() == "hello Ryu"));
    ui::ExecuteConsoleCommand(con, "help", ov);
    const bool saw_greet = std::ranges::any_of(con.output, [](const std::string& line)
                                               { return line.contains("greet"); });
    CHECK(saw_greet);

    // Gated off in vanilla/hardcore mode.
    ov.cfg.host.vanilla = true;
    ui::ExecuteConsoleCommand(con, "lua return 3", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    controller.Close();
}

SDL_Event MakeFingerEvent(Uint32 type, SDL_FingerID id, float x, float y) noexcept
{
    SDL_Event ev{};
    ev.type = type;
    ev.tfinger.fingerID = id;
    ev.tfinger.x = x;
    ev.tfinger.y = y;
    return ev;
}

void TestTouchBackendTapDragAndCancel()
{
    const ui::Vec2 screen{1280.0F, 720.0F};
    Gui gui;
    gui.Begin(screen);
    const SDL_Event fdown = MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 42U, 0.5F, 0.5F);
    const SDL_Event fup = MakeFingerEvent(SDL_EVENT_FINGER_UP, 42U, 0.5F, 0.5F);
    SDL_Event synth_down{};
    synth_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    synth_down.button.which = SDL_TOUCH_MOUSEID;
    synth_down.button.button = SDL_BUTTON_LEFT;
    synth_down.button.x = 640.0F;
    synth_down.button.y = 360.0F;
    SDL_Event synth_up = synth_down;
    synth_up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fdown)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(synth_down)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(synth_up)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fup)));
    gui.backend->BeginFrame(screen);
    CHECK(gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();

    const SDL_Event f_drag_down = MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 99U, 0.5F, 0.6F);
    const SDL_Event f_drag_move = MakeFingerEvent(SDL_EVENT_FINGER_MOTION, 99U, 0.5F, 0.45F);
    const SDL_Event f_drag_up = MakeFingerEvent(SDL_EVENT_FINGER_UP, 99U, 0.5F, 0.45F);
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_down));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_move));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_up));
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    CHECK(gui.backend->Input().mouse_wheel < -1.0F);
    gui.backend->EndFrame();

    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fdown)));
    const SDL_Event f_cancel = MakeFingerEvent(SDL_EVENT_FINGER_CANCELED, 42U, 0.5F, 0.5F);
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_cancel));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fup)));
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();
    gui.End();
}

void CheckTouchPadGesturesAndAutoHide(platform::input::TouchPadController& pad,
                                      const ui::Rect& safe_screen)
{
    using platform::input::TouchControl;
    const ui::Rect play_rect = ui::ComputeTouchSafePlayRect(safe_screen, pad);
    CHECK(play_rect.y0 >= pad.Layout().Rect(TouchControl::L1).y1);
    CHECK(play_rect.y0 >= pad.Layout().Rect(TouchControl::Menu).y1);
    CHECK(play_rect.y1 <= pad.Layout().Rect(TouchControl::Start).y0);
    CHECK(play_rect.y1 <= pad.Layout().Rect(TouchControl::FastHold).y0);
    CHECK(play_rect.x0 >= pad.Layout().Rect(TouchControl::DPad).x1);
    CHECK(play_rect.x1 <= pad.Layout().Rect(TouchControl::Square).x0);
    const ui::Rect dpad = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad.x1 - 6.0F, dpad.Centre().y}));
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.Latch();
    CHECK((pad.State().left_x > 0.5F && pad.StickOffset().x > 0.5F));
    CHECK((pad.TakeTactilePulse() && !pad.TakeTactilePulse()));
    pad.FingerUp(1U);
    pad.SetAutoDim(false);
    pad.TickFade(10.0F);
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.SetAutoDim(true);
    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));
    CHECK((pad.TakeTactilePulse() && pad.Pressed(TouchControl::Cross)));
    pad.FingerMove(2U, pad.Layout().Rect(TouchControl::Circle).Centre());
    CHECK((!pad.Pressed(TouchControl::Cross) && pad.Pressed(TouchControl::Circle)));
    CHECK(pad.TakeTactilePulse());
    pad.FingerUp(2U);
    pad.SetGamepadConnected(true);
    pad.TickFade(0.125F);
    CHECK((pad.EffectiveOpacity() > 0.0F && pad.EffectiveOpacity() < pad.BaseOpacity()));
    pad.TickFade(0.25F);
    CHECK(pad.EffectiveOpacity() == 0.0F);
    const ui::Rect full_play = ui::ComputeTouchSafePlayRect(safe_screen, pad);
    CHECK((full_play.x0 == safe_screen.x0 && full_play.x1 == safe_screen.x1 &&
           full_play.y0 == safe_screen.y0 && full_play.y1 == safe_screen.y1));
    pad.SetGamepadConnected(false);
    CHECK(std::fabs(pad.EffectiveOpacity() - pad.BaseOpacity()) < 0.001F);
}

void TestTouchGamepadFeaturesAndScroll()
{
    using platform::input::TouchControl;
    using platform::input::TouchLayout;
    using platform::input::TouchLayoutInput;
    using platform::input::TouchPadController;
    using platform::input::TouchStickMode;
    const ui::Vec2 screen{1280.0F, 720.0F};
    const TouchLayout compact =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 0});
    const TouchLayout standard =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 1});
    const TouchLayout big = TouchLayout::Place(
        TouchLayoutInput{.size = screen, .shortcuts = true, .scale = 1.25F, .layout_preset = 1});
    CHECK(compact.Rect(TouchControl::DPad).y1 < standard.Rect(TouchControl::DPad).y1);
    CHECK(big.size >= standard.size);
    const ui::Rect l1 = standard.Rect(TouchControl::L1);
    const ui::Rect menu = standard.Rect(TouchControl::Menu);
    const ui::Rect ff = standard.Rect(TouchControl::FastHold);
    CHECK((l1.H() < l1.W() * 0.5F && menu.H() < l1.H() && ff.H() < menu.H()));
    CHECK(standard.Rect(TouchControl::Cross).y1 < screen.y - 20.0F);
    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = screen, .shortcuts = true});
    pad.SetStickMode(TouchStickMode::Analog);
    pad.SetOpacity(0.75F);
    CHECK(std::fabs(pad.BaseOpacity() - 0.75F) < 0.001F);
    CHECK((pad.AutoDim() && std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F));
    pad.TickFade(2.0F);
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.TickFade(2.0F);
    CHECK((std::fabs(pad.IdleDimFactor() - 0.34F) < 0.02F &&
           pad.EffectiveOpacity() < pad.BaseOpacity()));
    CheckTouchPadGesturesAndAutoHide(pad, {0.0F, 0.0F, screen.x, screen.y});
    TestTouchBackendTapDragAndCancel();
}

runtime::DevRoomHUDSnapshot MakeSampleDevRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::GrandHall;
    snap.active_room_id = runtime::kDevRoomGrandHallID;
    snap.player_x = 24;
    snap.player_y = 60;
    snap.active_wing = 8;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Modder Wing");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Grand Hall");
    snap.wing_color = 0x52B5D9FFU;
    snap.nearby_station_index = 8;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Modder Wing");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Luau and native extension rows and stations.");
    snap.return_pad_x = 50;
    snap.return_pad_y = 40;
    constexpr std::array<std::pair<int, int>, 9> kCoords = {
        {{50, 36}, {50, 20}, {75, 40}, {25, 40}, {50, 61}, {25, 20}, {75, 20}, {75, 61}, {25, 61}}};
    for (int i = 0; i < 9; ++i)
    {
        auto& st = snap.stations[i];
        st.x = kCoords[static_cast<std::size_t>(i)].first;
        st.y = kCoords[static_cast<std::size_t>(i)].second;
        st.is_modder = false;
    }
    snap.stations[9].x = 19;
    snap.stations[9].y = 57;
    snap.stations[9].is_modder = true;
    snap.station_count = 10;
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kWorldEmeraldRgba = 0x47A37DFFU;
    snap.doorways[0] = {82, 40, 1, kCombatRedRgba, false, false, "Combat & Enemy Lab"};
    snap.doorways[1] = {50, 15, 9, kWorldEmeraldRgba, false, true, "Retail Area Preview"};
    snap.doorway_count = 2;
    return snap;
}

runtime::DevRoomHUDSnapshot MakeSampleSubRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::SubRoom;
    snap.active_room_id = 1;
    snap.return_wing = 2;
    snap.player_x = 50;
    snap.player_y = 50;
    snap.active_wing = 2;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_subtitle, sizeof(snap.room_subtitle),
                  "Bosses, encounters, battle reveal & auto-return");
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kReturnBeaconRgba = 0xE0EBF8FFU;
    snap.wing_color = kCombatRedRgba;
    snap.has_return_doorway = true;
    snap.return_doorway_x = 50;
    snap.return_doorway_y = 53;
    snap.return_pad_x = 50;
    snap.return_pad_y = 53;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Return Doorway");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Step on pad to return to Grand Hall");
    snap.stations[0] = {38, 32, 2, false, "Boss Encounters", "Launch scripted bosses"};
    snap.stations[1] = {50, 32, 2, false, "Enemy Catalog", "Inspect stats & drops"};
    snap.stations[2] = {62, 32, 0, false, "Battle Controls", "Toggle battle reveal"};
    snap.station_count = 3;
    snap.doorways[0] = {50, 53, 0, kReturnBeaconRgba, true, false, "Return to Grand Hall"};
    snap.doorway_count = 1;
    return snap;
}

void TestDevRoomHUDRendersProbes()
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    gui.Begin(size);
    const runtime::DevRoomHUDSnapshot snap = MakeSampleDevRoomHUD();
    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.dev_room_hud = &snap;
    DrawHUDScene(canvas, scene);
    gui.End();

    auto find_probe = [&](std::string_view name) -> const ui::ProbeItem*
    {
        for (const ui::ProbeItem& item : probe.items)
        {
            if (item.name == name)
            {
                return &item;
            }
        }
        return nullptr;
    };
    const ui::ProbeItem* minimap = find_probe("dev-room-minimap");
    const ui::ProbeItem* nameplate = find_probe("dev-room-nameplate");
    const ui::ProbeItem* quickbar = find_probe("dev-room-quickbar");
    CHECK(minimap != nullptr);
    CHECK(nameplate != nullptr);
    CHECK(quickbar != nullptr);
    if (minimap != nullptr && nameplate != nullptr)
    {
        CHECK(nameplate->rect.x1 <= minimap->rect.x0);
    }

    // Dragon Tier badge: centered inside inner content rect with accent-bar clearance.
    ui::Probe dt_probe;
    gui.Begin(size);
    HUDScene dt_scene{};
    dt_scene.dragon_tier = 4;
    dt_scene.dragon_tier_base = 3;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame, &dt_probe), dt_scene);
    gui.End();
    const ui::ProbeItem* dt_region = nullptr;
    const ui::ProbeItem* dt_label = nullptr;
    for (const ui::ProbeItem& item : dt_probe.items)
    {
        if (item.name == "dragon-tier-badge")
        {
            if (item.kind == ui::ProbeKind::Region)
            {
                dt_region = &item;
            }
            else if (item.kind == ui::ProbeKind::Label)
            {
                dt_label = &item;
            }
        }
    }
    CHECK((dt_region != nullptr && dt_label != nullptr));
    if (dt_region != nullptr && dt_label != nullptr)
    {
        const float accent_w = 3.0F * frame.scale;
        const float left_pad = dt_label->rect.x0 - (dt_region->rect.x0 + accent_w);
        const float right_pad = dt_region->rect.x1 - dt_label->rect.x1;
        const float top_pad = dt_label->rect.y0 - dt_region->rect.y0;
        const float bottom_pad = dt_region->rect.y1 - dt_label->rect.y1;
        CHECK(left_pad > 0.0F);
        CHECK(std::abs(left_pad - right_pad) <= 1.5F);
        CHECK(top_pad > 0.0F);
        CHECK(std::abs(top_pad - bottom_pad) <= 1.5F);
    }

    // Live Director tier escalation/relief toasts + pulse, without manual-edit spam.
    static int s_live_effective_tier = 2;
    Settings dt_settings{};
    dt_settings.cheats.world_tier = 2;
    dt_settings.cheats.dragon_trial_director = runtime::kDirectorStandard;
    runtime::Game dt_game{};
    dt_game.gameplay.read_effective_dragon_tier = []() -> int { return s_live_effective_tier; };
    OverlayState dt_ov{};
    dt_ov.cfg.host.settings = &dt_settings;
    dt_ov.cfg.host.game = &dt_game;

    s_live_effective_tier = 2;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.empty() && dt_ov.dragon_tier_pulse_sec == 0.0F));

    // Director escalates 2 -> 3 with baseline unchanged: emits celebration toast + 1.6s pulse.
    s_live_effective_tier = 3;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.size() == 1U && dt_ov.toasts.back().text.starts_with("Dragon Tier III!") &&
           dt_ov.dragon_tier_pulse_sec == 1.6F));

    // Director eases 3 -> 2 with baseline unchanged: emits relief toast + 1.2s pulse.
    s_live_effective_tier = 2;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.size() == 2U &&
           dt_ov.toasts.back().text == "Dragon Tier II: Director eased pressure" &&
           dt_ov.dragon_tier_pulse_sec == 1.2F));

    // Manual baseline edit (2 -> 4) must NOT spam a Director toast.
    dt_settings.cheats.world_tier = 4;
    s_live_effective_tier = 4;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK(dt_ov.toasts.size() == 2U);
    if (const char* dir = std::getenv("TEST_UI_SHOTS"))
    {
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), scene);
        Shot(dir, "dev_room_hud", gui.backend.get(), size);
        gui.End();

        const runtime::DevRoomHUDSnapshot sub_snap = MakeSampleSubRoomHUD();
        HUDScene sub_scene{};
        sub_scene.dev_room_hud = &sub_snap;
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), sub_scene);
        Shot(dir, "dev_room_subroom_hud", gui.backend.get(), size);
        gui.End();
    }
}

InspectorSnapshot MakeDevInspectorFixture()
{
    InspectorSnapshot snap{};
    snap.fps = 60.0F;
    snap.frame_ms = 16.4F;
    snap.frame_index = 1234U;
    snap.gpu_batches = 42U;
    snap.gpu_tris = 1890U;
    snap.gpu_hazards = 1U;
    snap.frametime_samples_ms = {15.8F, 16.2F, 16.6F, 16.1F, 17.5F, 16.3F, 16.0F, 16.4F};
    snap.subsystems.push_back({"Frame", 12.1F, 15.8F, 16.9F, 18.2F, 120U, 0U});
    snap.subsystems.push_back({"Gpu", 3.4F, 4.9F, 5.8F, 6.4F, 42U, 65536U});
    snap.sections.push_back({"Session", {{"frame", "1234"}, {"area", "190"}, {"module_gen", "2"}}});
    snap.entities.push_back({0U, "Ryu", "(120, 84)", "active", "sheet 4"});
    snap.entities.push_back({1U, "Nina", "(136, 88)", "active", "sheet 7"});
    snap.watchers.push_back({ReloadCategory::Shaders, true, true, 1U, 3U, true, "ok", 100U});
    snap.recent_reloads.push_back({ReloadCategory::Shaders, true, 100U, 12U, "reloaded 2"});
    return snap;
}

void CaptureDevOverlayShots(OverlayState& ov, const ui::ConsoleState& con,
                            const InspectorSnapshot& snap)
{
    const char* dir = std::getenv("TEST_UI_SHOTS");
    if (dir == nullptr)
    {
        return;
    }
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    gui.Begin(size);
    const ui::Canvas c(gui.backend.get(), frame);
    ui::DrawDevProfilerHUD(c, ov.dev_hud, snap, ui_theme);
    ui::DrawDevInspectorPanel(c, ov.dev_hud, snap, ui_theme);
    Shot(dir, "dev_profiler_inspector", gui.backend.get(), size);
    gui.End();
    gui.Begin(size);
    ui::DrawConsole(ui::Canvas(gui.backend.get(), frame), con, ui::Device::Keyboard, ov.bindings,
                    ui_theme);
    Shot(dir, "dev_console", gui.backend.get(), size);
    gui.End();
}

void TestDevModeConsoleTabAndOverlays()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.dev.reload = [](std::string_view target) -> std::pair<bool, std::string>
    { return {true, std::string("reloaded:") + std::string(target)}; };
    cfg.dev.watch_cmd = [](std::string_view args) -> std::string
    { return std::string("watch:") + std::string(args); };
    const InspectorSnapshot snap = MakeDevInspectorFixture();
    cfg.dev.read_inspector = [&snap]() { return InspectorSnapshot(snap); };

    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};
    con.input = "prof";
    ui::TextInputEvent tab_ev{};
    tab_ev.tab = true;
    (void)ui::UpdateConsole(con, tab_ev, 0U, ov);
    CHECK(con.input == "profiler");
    ui::ExecuteConsoleCommand(con, "reload shaders", ov);
    CHECK((!con.output.empty() && con.output.back().contains("reloaded:shaders")));
    ui::ExecuteConsoleCommand(con, "watch status", ov);
    CHECK((!con.output.empty() && con.output.back().contains("watch:status")));
    ui::ExecuteConsoleCommand(con, "find volume", ov);
    CHECK(!con.output.empty());
    ui::ExecuteConsoleCommand(con, "profiler on", ov);
    CHECK(ov.dev_hud.profiler_visible);
    ui::ExecuteConsoleCommand(con, "inspector on", ov);
    CHECK(ov.dev_hud.inspector_visible);
    CaptureDevOverlayShots(ov, con, snap);
    controller.Close();
}

bool HasFooterHint(std::span<const ui::HintSpec> hints, std::string_view label,
                   const char* literal = nullptr) noexcept
{
    return std::ranges::any_of(
        hints,
        [label, literal](const ui::HintSpec& h)
        {
            return label == h.label &&
                   (literal == nullptr ||
                    (h.literal != nullptr && std::string_view(h.literal) == literal));
        });
}

void CheckBreadcrumbHeaderAndProbes()
{
    ui::Model model{};
    InitManualTabs(model);
    model.in_subpage = true;
    model.sub_breadcrumb = "Gameplay > Cheats & Assists";
    model.sub_title = "Combat & Survival";
    std::array<char, 128> buf{};
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) ==
          "Gameplay > Cheats & Assists > Combat & Survival");
    model.sub_breadcrumb.clear();
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) == "Combat & Survival");
    model.sub_breadcrumb = "Display > Atmosphere";
    model.sub_title.clear();
    CHECK(ui::FormatSubpageBreadcrumb(model, buf) == "Display > Atmosphere");

    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const Keybindings bindings = DefaultKeybindings();
    ui::MenuState st{};
    model.sub_title = "Saves";
    model.sub_breadcrumb = "Play";
    model.page_layout = ui::PageLayoutKind::Grid;
    model.grid.cards.push_back(ui::GridCard{.id = "slot1", .title = "Slot 1", .occupied = true});
    ui::Probe grid_probe_buf;
    gui.Begin(size);
    ui::Draw(ui::Canvas(gui.backend.get(), frame, &grid_probe_buf), model, st, ui::Device::Xbox,
             bindings, 1.0F, "BOF3", ui_theme);
    const bool grid_probe = std::ranges::any_of(
        grid_probe_buf.items, [](const ui::ProbeItem& p)
        { return p.kind == ui::ProbeKind::Label && p.name == "subpage-breadcrumb"; });
    gui.End();
    CHECK(grid_probe);

    model.page_layout = ui::PageLayoutKind::Custom;
    model.custom_draw = [](const ui::Canvas&, const ui::Rect&, const ui::UITheme&) {};
    ui::Probe custom_probe_buf;
    gui.Begin(size);
    ui::Draw(ui::Canvas(gui.backend.get(), frame, &custom_probe_buf), model, st, ui::Device::Xbox,
             bindings, 1.0F, "BOF3", ui_theme);
    const bool custom_probe = std::ranges::any_of(
        custom_probe_buf.items, [](const ui::ProbeItem& p)
        { return p.kind == ui::ProbeKind::Label && p.name == "subpage-breadcrumb"; });
    gui.End();
    CHECK(custom_probe);
}

void SetFrameCursor(ui::MenuState& st, int row, std::string_view key, float scroll)
{
    ui::PageFrame& frame = st.CurrentFrame();
    frame.focus_index = row;
    frame.focus_key = std::string(key);
    frame.scroll = scroll;
}

bool FrameMatches(const ui::MenuState& st, std::string_view page, int row, std::string_view key,
                  float scroll) noexcept
{
    const ui::PageFrame& f = st.CurrentFrame();
    return f.page_id == page && f.focus_index == row && f.focus_key == key && f.scroll == scroll;
}

void CheckPerPageCursorAndScrollMemory()
{
    constexpr int kPlayRow = 3;
    constexpr float kPlayScroll = 64.0F;
    constexpr int kSubRow = 2;
    constexpr float kSubScroll = 48.0F;
    constexpr int kNestedRow = 4;
    constexpr float kNestedScroll = 96.0F;
    constexpr int kDisplayRow = 1;
    constexpr float kDisplayScroll = 24.0F;

    ui::MenuState st{};
    st.SetTab("play", "play");
    SetFrameCursor(st, kPlayRow, "play.row3", kPlayScroll);
    st.PushPage("gameplay.cheats");
    SetFrameCursor(st, kSubRow, "cheats.battle", kSubScroll);
    st.PushPage("cheats.battle");
    SetFrameCursor(st, kNestedRow, "cheats.rng_mode", kNestedScroll);
    CHECK((st.PopPage() &&
           FrameMatches(st, "gameplay.cheats", kSubRow, "cheats.battle", kSubScroll)));
    CHECK((st.PopPage() && FrameMatches(st, "play", kPlayRow, "play.row3", kPlayScroll)));
    st.SetTab("display", "display");
    SetFrameCursor(st, kDisplayRow, "display.filters", kDisplayScroll);
    st.SetTab("play", "play");
    CHECK(FrameMatches(st, "play", kPlayRow, "play.row3", kPlayScroll));
    st.PushPage("gameplay.cheats");
    CHECK(FrameMatches(st, "gameplay.cheats", kSubRow, "cheats.battle", kSubScroll));
    st.SetTab("display", "display");
    CHECK(FrameMatches(st, "display", kDisplayRow, "display.filters", kDisplayScroll));
    st.ClearHistory();
    st.SetTab("play", "play");
    CHECK(FrameMatches(st, "play", 0, "", 0.0F));
}

void CheckEditingAndSearchFooterHints(ui::Model& model, ui::MenuState& st, int slider)
{
    std::array<ui::HintSpec, ui::kMaxMenuFooterHints> hints{};
    st.CurrentFrame().focus_index = 1;
    st.BeginEdit(1, slider);
    const std::size_t pad_n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
    CHECK((HasFooterHint(std::span(hints).first(pad_n), "Done") &&
           HasFooterHint(std::span(hints).first(pad_n), "Change") &&
           HasFooterHint(std::span(hints).first(pad_n), "Coarse") &&
           HasFooterHint(std::span(hints).first(pad_n), "Accelerate", "Hold") &&
           HasFooterHint(std::span(hints).first(pad_n), "Cancel")));
    const std::size_t kb_n = ui::BuildFooterHints(hints, model, st, ui::Device::Keyboard);
    CHECK((HasFooterHint(std::span(hints).first(kb_n), "Coarse", "Shift") &&
           HasFooterHint(std::span(hints).first(kb_n), "Accelerate", "Hold")));
    st.ClearEdit();
    model.in_subpage = true;
    model.page_layout = ui::PageLayoutKind::Search;
    st.search_typing = true;
    const std::size_t search_n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
    CHECK((search_n == 2U && HasFooterHint(std::span(hints).first(search_n), "Browse") &&
           HasFooterHint(std::span(hints).first(search_n), "Cancel")));
}

void CheckDynamicRowAwareFooterHints()
{
    bool flag = false;
    int choice = 0;
    int slider = 50;
    int number = 5;
    ui::Model model{};
    InitManualTabs(model);
    ui::Row search_row = ui::Action("Search Settings", [] {});
    search_row.id = "action:search";
    model[kTabPlay].rows = {
        ui::Toggle("Toggle Item", flag),
        ui::Slider(
            "Slider Item", 0, 100, 5, "%", [&slider] { return slider; },
            [&slider](int v) { slider = v; }),
        ui::Choice(
            "Choice Item", {"A", "B"}, [&choice] { return choice; },
            [&choice](int v) { choice = v; }),
        ui::Number(
            "Number Item", 0, 10, 1, "", [&number] { return number; },
            [&number](int v) { number = v; }),
        ui::Expander("Group Item", false, [] {}),
        ui::Expander("Open Group", true, [] {}),
        ui::LinkRow("Submenu Item", "display.filters"),
        ui::Action("Run Item", [] {}),
        std::move(search_row),
    };
    ui::MenuState st{};
    st.SetTab("play", "play");
    std::array<ui::HintSpec, ui::kMaxMenuFooterHints> hints{};
    constexpr std::array<std::string_view, 9> kExpected = {
        "Toggle", "Adjust", "Choose", "Edit", "Expand", "Collapse", "Open", "Select", "Search",
    };
    for (std::size_t i = 0U; i < kExpected.size(); ++i)
    {
        st.ClearEdit();
        st.CurrentFrame().focus_index = static_cast<int>(i);
        const std::size_t n = ui::BuildFooterHints(hints, model, st, ui::Device::Xbox);
        CHECK_MSG(HasFooterHint(std::span(hints).first(n), kExpected[i]),
                  "Expected footer hint: " + std::string(kExpected[i]));
    }
    CheckEditingAndSearchFooterHints(model, st, slider);
}

const ui::Row* FindLinkByPage(const ui::Model& model, std::string_view tab_id,
                              std::string_view page_id) noexcept
{
    const int tab = model.TabIndex(tab_id);
    if (tab < 0)
    {
        return nullptr;
    }
    const auto& rows = model[static_cast<std::size_t>(tab)].rows;
    const auto it = std::ranges::find(rows, page_id, &ui::Row::link_page);
    return it == rows.end() ? nullptr : &*it;
}

void CheckSubmenuModifiedBadgesAndSectionReset()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const ui::Row* rendering_link = FindLinkByPage(model, "display", "display.rendering");
    CHECK(
        (rendering_link != nullptr && rendering_link->detail && rendering_link->detail().empty()));
    settings.texture_scale = 2;
    ui::detail::BuildMenuModel(ov, model);
    rendering_link = FindLinkByPage(model, "display", "display.rendering");
    CHECK((rendering_link != nullptr && rendering_link->detail &&
           rendering_link->detail() == "1 modified"));
    const ui::Row* sticks_link = FindLinkByPage(model, "controls", "controls.sticks");
    CHECK((sticks_link != nullptr && sticks_link->detail && sticks_link->detail().empty()));
    ov.bindings.sticks.left_deadzone = 0.35F;
    sticks_link = FindLinkByPage(model, "controls", "controls.sticks");
    CHECK((sticks_link != nullptr && sticks_link->detail && sticks_link->detail() == "1 modified"));
    ui::detail::NavigateMenuPage(ov, "display.rendering");
    ui::detail::BuildMenuModel(ov, model);
    const auto reset_it =
        std::ranges::find(model.sub_rows, "action:reset_display.rendering", &ui::Row::id);
    CHECK((reset_it != model.sub_rows.end() && !reset_it->confirm.empty()));
    reset_it->run();
    CHECK(settings.texture_scale == Settings{}.texture_scale);
    ui::detail::NavigateMenuPage(ov, "controls.sticks");
    ui::detail::BuildMenuModel(ov, model);
    const auto reset_sticks =
        std::ranges::find(model.sub_rows, "action:reset_controls.sticks", &ui::Row::id);
    CHECK((reset_sticks != model.sub_rows.end() && !reset_sticks->confirm.empty()));
    reset_sticks->run();
    CHECK(ov.bindings.sticks == StickConfig{});
    controller.Close();
}

void CheckExpanderRowInput(OverlayState& ov, const ui::Canvas& canvas)
{
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    const auto adv = std::ranges::find(model.sub_rows, "ui.advanced", &ui::Row::id);
    CHECK(adv != model.sub_rows.end());
    if (adv == model.sub_rows.end())
    {
        return;
    }
    CHECK(!adv->expanded);
    CHECK((adv->detail && adv->detail().contains("setting")));
    ov.menu.CurrentFrame().focus_index = static_cast<int>(adv - model.sub_rows.begin());
    const ui::Result open_res = ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Right),
                                           ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(open_res == ui::Result::Changed);
    CHECK(ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    ui::detail::BuildMenuModel(ov, model);
    const ui::Result close_res = ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Left),
                                            ui::Mouse{}, ui::detail::ActiveTheme(ov));
    CHECK(close_res == ui::Result::Changed);
    CHECK(!ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    ui::detail::BuildMenuModel(ov, model);
    (void)ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Left), ui::Mouse{},
                     ui::detail::ActiveTheme(ov));
    CHECK(!ov.menu.HasSubPage());
}

void CheckSixTabIA(OverlayState& ov, Settings& settings)
{
    ui::MenuContext ia_ctx = MakeTestMenuContext(ov, settings);
    ia_ctx.conditions.developer = true;
    const ui::PageRegistry ia_reg = ui::detail::BuildOverlayPageRegistry(ov, ia_ctx);
    CHECK(ia_reg.Tabs(ia_ctx).size() == 6U);
    for (const ui::PageSpec* page : ia_reg.Pages(ia_ctx))
    {
        CHECK_MSG(!ia_reg.ParentChain(page->id).empty(),
                  "page has invalid parent chain: " + page->id);
    }
    const std::vector<std::string> balance_chain = ia_reg.ParentChain("gameplay.balance.stats");
    const std::vector<std::string> expected_chain = {"gameplay", "gameplay.balance",
                                                     "gameplay.balance.stats"};
    CHECK(balance_chain == expected_chain);
    const ui::BuiltPage sys_root = ia_reg.BuildPage("system", ia_ctx);
    const auto first_link = std::ranges::find(sys_root.rows, ui::Row::Kind::Link, &ui::Row::kind);
    CHECK((first_link != sys_root.rows.end() && first_link->link_page == "system.accessibility"));
    const ui::BuiltPage a11y = ia_reg.BuildPage("system.accessibility", ia_ctx);
    CHECK(std::ranges::any_of(a11y.rows, [](const ui::Row& r)
                              { return r.setting_id == "video.flash_reduction"; }));
    ia_ctx.expander_open = [](std::string_view, bool) { return false; };
    const ui::BuiltPage upd_closed = ia_reg.BuildPage("system.updates", ia_ctx);
    CHECK(std::ranges::none_of(upd_closed.rows, [](const ui::Row& r)
                               { return r.setting_id == "updates.feed_url"; }));
    ia_ctx.expander_open = [](std::string_view key, bool)
    { return key == "system.updates:advanced"; };
    const ui::BuiltPage upd_open = ia_reg.BuildPage("system.updates", ia_ctx);
    CHECK(std::ranges::any_of(upd_open.rows,
                              [](const ui::Row& r) { return r.setting_id == "updates.feed_url"; }));
}

void CheckRenderingGroupsPromoted(OverlayState& ov)
{
    ui::detail::NavigateMenuPage(ov, "display.rendering");
    ui::Model render_model{};
    ui::detail::BuildMenuModel(ov, render_model);
    auto has_row = [&](std::string_view id)
    {
        return std::ranges::find(render_model.sub_rows, id, &ui::Row::id) !=
               render_model.sub_rows.end();
    };
    auto has_setting = [&](std::string_view id)
    {
        return std::ranges::find(render_model.sub_rows, id, &ui::Row::setting_id) !=
               render_model.sub_rows.end();
    };
    CHECK(has_row("group:display.rendering:Textures"));
    CHECK(has_row("group:display.rendering:Geometry & Anti-Aliasing"));
    CHECK(has_row("group:display.rendering:Output & Screen Filters"));
    CHECK(has_row("group:display.rendering:Motion & Battle"));
    CHECK(has_setting("video.aa_mode"));
    CHECK(has_setting("video.motion_interpolation"));
    CHECK(has_setting("video.decoupled_render"));
    CHECK(!has_row("ui.advanced"));
}

void CheckExpanderResetAndInput()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    Gui gui;
    const ui::UIFrame frame = ui::MakeFrame(ui::Vec2{1280.0F, 720.0F}, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, nullptr);

    ov.menu.SetTab("gameplay", "gameplay");
    ov.menu.PushPage("gameplay.pacing");
    CHECK(!ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    ov.menu.ToggleExpander("gameplay.pacing:advanced", false);
    CHECK(ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    CHECK(ov.menu.PopPage());
    CHECK(!ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    ov.menu.PushPage("gameplay.pacing");
    CHECK(!ov.menu.IsExpanderOpen("gameplay.pacing:advanced", false));
    CheckExpanderRowInput(ov, canvas);
    CheckRenderingGroupsPromoted(ov);
    ui::detail::NavigateMenuPage(ov, "display.atmosphere");
    ov.menu.ToggleExpander("display.atmosphere:section:Time & Weather", false);
    CHECK(ov.menu.IsExpanderOpen("display.atmosphere:section:Time & Weather", false));
    ov.menu.SetTab("audio", "audio");
    CHECK(!ov.menu.IsExpanderOpen("display.atmosphere:section:Time & Weather", false));
    settings.weather = 5;
    settings.depth_fog = 2;
    settings.color_grade = 6;
    settings.surface_sheen = 2;
    settings.depth_of_field = 2;
    ui::detail::ResetSettingsSection(ov, "display.atmosphere", "Time & Weather",
                                     "Time & Weather reset");
    CHECK((settings.weather == 0 && settings.depth_fog == 0));
    CHECK(
        (settings.color_grade == 6 && settings.surface_sheen == 2 && settings.depth_of_field == 2));
    ui::detail::ResetSettingsSection(ov, "display.atmosphere", "Color & Surfaces",
                                     "Color & Surfaces reset");
    CHECK(
        (settings.color_grade == 0 && settings.surface_sheen == 0 && settings.depth_of_field == 0));

    CheckSixTabIA(ov, settings);
    controller.Close();
}

void TestMenuGamerUXPolish()
{
    CheckBreadcrumbHeaderAndProbes();
    CheckPerPageCursorAndScrollMemory();
    CheckDynamicRowAwareFooterHints();
    CheckSubmenuModifiedBadgesAndSectionReset();
    CheckExpanderResetAndInput();
}

void CheckDeveloperPageUXRework(OverlayState& ov, Settings& settings)
{
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.conditions.developer = true;
    const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    const ui::BuiltPage page = reg.BuildPage("system.developer", ctx);
    auto idx_of = [&](std::string_view id) -> int
    {
        const auto it = std::ranges::find(page.rows, id, &ui::Row::id);
        return it == page.rows.end() ? -1 : static_cast<int>(it - page.rows.begin());
    };
    const int dev_room_idx = idx_of("group:dev_room");
    const int debug_idx = idx_of("group:debug");
    const int diag_idx = idx_of("group:diagnostics");
    CHECK((dev_room_idx >= 0 && debug_idx > dev_room_idx && diag_idx > debug_idx));
    CHECK(idx_of("action:dev_console_toggle") >= 0);
    CHECK(idx_of("dev.build.version") >= 0);
    const int prof_idx = idx_of("action:dev_profiler_toggle");
    const int insp_idx = idx_of("action:dev_inspector_toggle");
    CHECK((prof_idx >= 0 && insp_idx >= 0));
    if (prof_idx >= 0)
    {
        CHECK(!ov.dev_hud.profiler_visible);
        page.rows[static_cast<std::size_t>(prof_idx)].run();
        CHECK(ov.dev_hud.profiler_visible);
        page.rows[static_cast<std::size_t>(prof_idx)].run();
        CHECK(!ov.dev_hud.profiler_visible);
    }
    if (insp_idx >= 0)
    {
        CHECK(!ov.dev_hud.inspector_visible);
        page.rows[static_cast<std::size_t>(insp_idx)].run();
        CHECK(ov.dev_hud.inspector_visible);
        page.rows[static_cast<std::size_t>(insp_idx)].run();
        CHECK(!ov.dev_hud.inspector_visible);
    }
}

void CheckUpdatesPageUXRework(OverlayState& ov, Settings& settings)
{
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.expander_open = [](std::string_view, bool) { return false; };
    const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    const ui::BuiltPage closed = reg.BuildPage("system.updates", ctx);
    auto idx_of = [](const ui::BuiltPage& p, std::string_view id) -> int
    {
        const auto it = std::ranges::find(p.rows, id, &ui::Row::id);
        return it == p.rows.end() ? -1 : static_cast<int>(it - p.rows.begin());
    };
    const int actions_idx = idx_of(closed, "group:update_actions");
    const int status_idx = idx_of(closed, "group:installed_build");
    const int prefs_idx = idx_of(closed, "group:updates");
    CHECK((actions_idx >= 0 && status_idx > actions_idx && prefs_idx > status_idx));
    CHECK(idx_of(closed, "action:updates_force_reinstall") < 0);

    ctx.expander_open = [](std::string_view key, bool) { return key == "system.updates:advanced"; };
    const ui::BuiltPage open = reg.BuildPage("system.updates", ctx);
    const int force_idx = idx_of(open, "action:updates_force_reinstall");
    CHECK(force_idx >= 0);
    if (force_idx >= 0)
    {
        CHECK(!open.rows[static_cast<std::size_t>(force_idx)].confirm.empty());
    }
}

void CheckLoadedModCatalogAndEmptyState(OverlayState& ov, const ui::PageRegistry& reg,
                                        ui::MenuContext& ctx,
                                        std::vector<std::pair<std::string, bool>>& local_mods)
{
    auto make_item = [](std::string id, std::string name, std::string category, bool installed,
                        bool update_available)
    {
        ModStoreItem item{};
        item.id = std::move(id);
        item.name = std::move(name);
        item.category = std::move(category);
        item.installed = installed;
        item.update_available = update_available;
        return item;
    };
    ov.mod_store_loaded = true;
    ov.mod_store_items = {
        make_item("a", "Pack A", "gameplay", true, true),
        make_item("b", "Pack B", "visuals", true, false),
        make_item("c", "Pack C", "language", false, false),
    };
    const ui::BuiltPage mods = reg.BuildPage("system.mods", ctx);
    const auto summary_it = std::ranges::find(mods.rows, "mods.summary", &ui::Row::id);
    CHECK((summary_it != mods.rows.end() && summary_it->label == "1 Active / 2 Installed"));
    CHECK((summary_it != mods.rows.end() && !summary_it->badges.empty()));
    CHECK(std::ranges::any_of(mods.rows,
                              [](const ui::Row& r) { return r.id == "group:active_packs"; }));
    CHECK(std::ranges::any_of(mods.rows, [](const ui::Row& r)
                              { return r.id == "group:disabled_store_packs"; }));
    const auto rm_it = std::ranges::find(mods.rows, "mods.store.remove:a", &ui::Row::id);
    CHECK((rm_it != mods.rows.end() && !rm_it->confirm.empty()));
    const ui::BuiltPage store = reg.BuildPage("system.mod_store", ctx);
    const auto filter_it = std::ranges::find(store.rows, "store.filter", &ui::Row::id);
    CHECK(filter_it != store.rows.end());
    if (filter_it != store.rows.end())
    {
        CHECK((filter_it->options.size() == 6U && filter_it->options[0] == "All (3)"));
        CHECK((filter_it->options[1] == "Installed (2)" && filter_it->options[2] == "Updates (1)"));
        CHECK(filter_it->options[5] == "Languages (1)");
    }
    local_mods.clear();
    ov.mod_store_items.clear();
    const ui::BuiltPage empty_mods = reg.BuildPage("system.mods", ctx);
    CHECK(std::ranges::any_of(
        empty_mods.rows, [](const ui::Row& r)
        { return r.kind == ui::Row::Kind::Link && r.link_page == "system.mod_store"; }));
}

void CheckModsAndStoreUXRework()
{
    Settings settings{};
    std::vector<std::pair<std::string, bool>> local_mods = {
        {"Pack A", true},
        {"Pack B", false},
    };
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    cfg.mods.count = [&local_mods] { return local_mods.size(); };
    cfg.mods.name = [&local_mods](std::size_t i) { return local_mods[i].first; };
    cfg.mods.enabled = [&local_mods](std::size_t i) { return local_mods[i].second; };
    cfg.mods.toggle = [&local_mods](std::size_t i)
    {
        local_mods[i].second = !local_mods[i].second;
        return true;
    };
    cfg.mods.store_refresh = [](std::vector<ModStoreItem>&) { return std::string{}; };
    cfg.mods.store_install = [](std::string_view)
    { return std::pair<bool, std::string>{true, {}}; };
    cfg.mods.store_remove = [](std::string_view) { return std::pair<bool, std::string>{true, {}}; };
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    const ui::BuiltPage idle_store = reg.BuildPage("system.mod_store", ctx);
    CHECK(std::ranges::any_of(idle_store.rows,
                              [](const ui::Row& r) { return r.id == "store.retry"; }));
    CheckLoadedModCatalogAndEmptyState(ov, reg, ctx, local_mods);
    controller.Close();
}

void CheckUpdatePromptInteractions(OverlayState& ov, const ui::Vec2& size, const ui::UIFrame& frame,
                                   const ui::UITheme& theme)
{
    ov.update_prompt.Show({
        .current_version = "1.0.0",
        .latest_version = "1.1.0",
        .title = "Release 1.1.0",
        .summary = "日本語の更新ノートが続く非常に長いリリースノート文字列です。"
                   "Improved menu UX, sharper badges, and safer update staging.",
    });
    CHECK(ov.update_prompt.phase == ui::detail::UpdateBannerPhase::Visible);
    ui::detail::DrawUpdatePromptBanner(ov, frame, theme);
    CHECK(ov.update_prompt.button_rects.size() == 4U);
    ov.focus_owner = ui::OverlayFocusOwner::Menu;
    SDL_Event key_ev{};
    key_ev.type = SDL_EVENT_KEY_DOWN;
    key_ev.key.key = SDLK_RETURN;
    CHECK((!ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(key_ev))) &&
           ov.update_prompt.IsVisible()));
    const auto& later_rect = ov.update_prompt.button_rects[3];
    const float bx = (later_rect.x0 + later_rect.x1) * 0.5F;
    const float by = (later_rect.y0 + later_rect.y1) * 0.5F;
    SDL_Event mouse_ev{};
    mouse_ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mouse_ev.button.button = SDL_BUTTON_RIGHT;
    mouse_ev.button.x = bx;
    mouse_ev.button.y = by;
    CHECK(!ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(mouse_ev))));
    mouse_ev.button.button = SDL_BUTTON_LEFT;
    mouse_ev.button.which = SDL_TOUCH_MOUSEID;
    CHECK(!ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(mouse_ev))));
    SDL_Event touch_ev{};
    touch_ev.type = SDL_EVENT_FINGER_DOWN;
    touch_ev.tfinger.fingerID = 7;
    touch_ev.tfinger.x = 0.05F;
    touch_ev.tfinger.y = 0.05F;
    CHECK(!ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(touch_ev))));
    touch_ev.tfinger.x = bx / size.x;
    touch_ev.tfinger.y = by / size.y;
    CHECK(ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(touch_ev))));
    touch_ev.type = SDL_EVENT_FINGER_UP;
    CHECK(ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(touch_ev))));
    CHECK(ov.update_prompt.phase == ui::detail::UpdateBannerPhase::Dismissed);
}

void CheckUpdatePromptFocusAndSuppress(OverlayState& ov)
{
    CHECK(!ov.update_prompt.ShouldPresent({.current_version = "1.0.0",
                                           .latest_version = "1.1.0",
                                           .title = "Release 1.1.0",
                                           .summary = "",
                                           .user_initiated = false}));
    CHECK(ov.update_prompt.ShouldPresent({.current_version = "1.0.0",
                                          .latest_version = "1.1.0",
                                          .title = "Release 1.1.0",
                                          .summary = "",
                                          .user_initiated = true}));
    CHECK(ov.update_prompt.ShouldPresent({.current_version = "1.0.0",
                                          .latest_version = "1.2.0",
                                          .title = "Release 1.2.0",
                                          .summary = "",
                                          .user_initiated = false}));
    ov.update_prompt.Show({
        .current_version = "1.0.0",
        .latest_version = "1.2.0",
        .title = "Release 1.2.0",
        .summary = "Follow-up release.",
        .user_initiated = true,
    });
    ui::detail::FocusUpdatePrompt(ov);
    CHECK(ui::detail::ResolveOverlayFocusOwner(ov) == ui::OverlayFocusOwner::UpdateBanner);
    SDL_Event key_ev{};
    key_ev.type = SDL_EVENT_KEY_DOWN;
    key_ev.key.key = SDLK_RIGHT;
    CHECK((ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(key_ev))) &&
           ov.update_prompt.focused == 1));
    key_ev.key.key = SDLK_ESCAPE;
    CHECK(ui::detail::HandleUpdatePromptEvent(ov, platform::detail::TranslateEvent(&(key_ev))));
    CHECK((ov.update_prompt.phase == ui::detail::UpdateBannerPhase::Dismissed &&
           !ov.update_prompt.IsVisible() &&
           ui::detail::ResolveOverlayFocusOwner(ov) != ui::OverlayFocusOwner::UpdateBanner));
}

void CheckDevHudBudgetPills(Gui& gui, const ui::UIFrame& frame, const ui::UITheme& theme)
{
    ui::DevHUDState hud{};
    hud.profiler_visible = true;
    InspectorSnapshot snap = MakeDevInspectorFixture();
    for (const float ms : {12.0F, 22.0F, 40.0F})
    {
        snap.frame_ms = ms;
        ui::Probe hud_probe;
        ui::DrawDevProfilerHUD(ui::Canvas(gui.backend.get(), frame, &hud_probe), hud, snap, theme);
        CHECK(std::ranges::any_of(hud_probe.items, [](const ui::ProbeItem& p)
                                  { return p.name == "dev-profiler-budget"; }));
    }
}

void CheckDevHudAndDevRoomUX(OverlayState& ov, Gui& gui, const ui::UIFrame& frame,
                             const ui::UITheme& theme)
{
    CheckDevHudBudgetPills(gui, frame, theme);
    runtime::Game game{};
    game.dev_room.area_count = [] { return 2; };
    game.dev_room.area = [](int id, runtime::DevRoomArea& out)
    {
        out = {};
        out.id = id;
        std::ranges::copy(id == 0 ? std::string_view("Cedar") : std::string_view("McNeil"),
                          out.name);
        return true;
    };
    ov.cfg.host.game = &game;
    ui::DevRoomState dr{};
    dr.initialized = true;
    dr.EnterMapView();
    runtime::DevRoomArea cedar{};
    cedar.id = 0;
    std::ranges::copy(std::string_view("Cedar"), cedar.name);
    runtime::DevRoomArea mcneil{};
    mcneil.id = 1;
    std::ranges::copy(std::string_view("McNeil"), mcneil.name);
    dr.areas = {cedar, mcneil};
    ui::TextInputEvent jump_ev{};
    jump_ev.text = "2";
    CHECK(!ui::UpdateDevRoom(dr, jump_ev, 0U, ov));
    CHECK((dr.focus_state == ui::DevRoomUIFocusState::ListPane && dr.map_room == 1));
    CHECK(ui::detail::ResolveOverlayScreenState(ov) == OverlayScreenState::Playing);
    ov.fast_forward_active = true;
    CHECK(ui::detail::ResolveOverlayScreenState(ov) == OverlayScreenState::PlayingFastForward);
    ov.fast_forward_active = false;
    dr.result = "Warped to area";
    ui::Probe dr_probe;
    ui::DrawDevRoom(ui::Canvas(gui.backend.get(), frame, &dr_probe), dr, ui::Device::Keyboard,
                    ov.bindings, theme);
    CHECK(std::ranges::any_of(dr_probe.items, [](const ui::ProbeItem& p)
                              { return p.name == "dev_room_match_count"; }));
    CHECK(std::ranges::any_of(dr_probe.items, [](const ui::ProbeItem& p)
                              { return p.name == "dev_room_status_pill"; }));
    ui::TextInputEvent type_ev{};
    type_ev.text = "ce";
    (void)ui::UpdateDevRoom(dr, type_ev, 0U, ov);
    CHECK(dr.search == "ce");
    ui::TextInputEvent clear_ev{};
    clear_ev.text = "\x15";
    (void)ui::UpdateDevRoom(dr, clear_ev, 0U, ov);
    CHECK(dr.search.empty());
    ov.cfg.host.game = nullptr;
}

void CheckUpdatePromptDevRoomAndHudUXRework(OverlayState& ov)
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme theme = ui::MakeNeutralTheme();
    gui.Begin(size);
    ov.active_backend = gui.backend.get();
    CheckUpdatePromptInteractions(ov, size, frame, theme);
    CheckUpdatePromptFocusAndSuppress(ov);
    ov.active_backend = nullptr;
    CheckDevHudAndDevRoomUX(ov, gui, frame, theme);
    gui.End();
}

void CheckTouchSafeAreaAndPresetPills(OverlayState& ov, Settings& settings)
{
    const core::Insets safe{.left = 44.0F, .top = 12.0F, .right = 44.0F, .bottom = 24.0F};
    const platform::input::TouchLayout layout = platform::input::TouchLayout::Place(
        {.size = {1280.0F, 720.0F}, .safe = safe, .shortcuts = true});
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        const core::Rect& r = layout.rects[i];
        CHECK((r.x0 >= safe.left && r.y0 >= safe.top && r.x1 <= 1280.0F - safe.right &&
               r.y1 <= 720.0F - safe.bottom));
    }
    ov.mode = OverlayMode::Hidden;
    CHECK(ui::detail::ResolveOverlayScreenState(ov) == OverlayScreenState::Playing);
    for (const OverlayMode mode : {OverlayMode::MainMenu, OverlayMode::Radial, OverlayMode::Console,
                                   OverlayMode::PocketGuide, OverlayMode::DevRoom,
                                   OverlayMode::QuickPause, OverlayMode::RewindBar})
    {
        ov.mode = mode;
        CHECK(ui::detail::ResolveOverlayScreenState(ov) != OverlayScreenState::Playing);
    }
    ov.mode = OverlayMode::Hidden;
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    for (const auto& [page_id, pill_id] :
         std::array<std::pair<std::string_view, std::string_view>, 3>{{
             {"gameplay", "gameplay.preset_pill"},
             {"display", "display.preset_pill"},
             {"audio", "audio.preset_pill"},
         }})
    {
        const ui::BuiltPage built = reg.BuildPage(page_id, ctx);
        const auto it = std::ranges::find(built.rows, pill_id, &ui::Row::id);
        CHECK((it != built.rows.end() && !it->badges.empty()));
    }
    ApplyAudioPreset(settings, static_cast<int>(AudioPreset::WideCinema));
    CHECK(ui::detail::ActivePresetSummaryLabel("audio.preset", settings) == "Wide Cinema");
    const ui::BuiltPage disp = reg.BuildPage("display", ctx);
    const auto reset_disp = std::ranges::find(disp.rows, "action:reset_display", &ui::Row::id);
    CHECK((reset_disp != disp.rows.end() && !reset_disp->badges.empty() &&
           reset_disp->badges.front() == "Page"));
}

void CheckTouchAutoHidePresetPillsAndMasterPreview()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    CheckTouchSafeAreaAndPresetPills(controller.State(), settings);
    const ui::detail::MasterGrowthPreview bunyan_start =
        ui::detail::FormatMasterGrowthPreview(0, 10, 10);
    CHECK((bunyan_start.stat_deltas.contains("PWR +2") &&
           bunyan_start.stat_deltas.contains("INT +0") &&
           bunyan_start.next_skill == "Next skill in 3 lv"));
    const ui::detail::MasterGrowthPreview bunyan_done =
        ui::detail::FormatMasterGrowthPreview(0, 20, 10);
    CHECK(bunyan_done.next_skill == "All learned");
    const ui::detail::MasterGrowthPreview bais = ui::detail::FormatMasterGrowthPreview(11, 10, 5);
    CHECK(bais.next_skill == "No skills (stat only)");
    CHECK(ui::detail::FormatMasterGrowthPreview(-1, 10, 5).stat_deltas.empty());
    controller.Close();
}

void TestDevUpdateModMenusUXRework()
{
    Settings settings{};
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    CheckDeveloperPageUXRework(ov, settings);
    CheckUpdatesPageUXRework(ov, settings);
    CheckUpdatePromptDevRoomAndHudUXRework(ov);
    controller.Close();
    CheckModsAndStoreUXRework();
    CheckTouchAutoHidePresetPillsAndMasterPreview();
}

} // namespace runtime::test
