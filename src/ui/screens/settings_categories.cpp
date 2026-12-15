#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

ui::SubViewKind GameCategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    if (spec.section == "cheats")
    {
        return Kind::None;
    }
    if (spec.section == "fixes")
    {
        return Kind::GameFixes;
    }
    if (spec.section == "qol")
    {
        return Kind::QualityOfLife;
    }
    if (id.starts_with("gameplay.rewind_") || id == "gameplay.async_rewind" ||
        id == "gameplay.suspend_on_quit" || id == "gameplay.crash_backup_minutes" ||
        id == "gameplay.auto_save_area")
    {
        return Kind::RecoverySettings;
    }
    if (id == "gameplay.developer_mode")
    {
        return Kind::None;
    }
    return Kind::GameplaySettings;
}

struct SceneGroup
{
    const char* name;
    const char* help;
    static constexpr std::size_t kMaxSettings = 5;
    std::array<std::string_view, kMaxSettings> settings;
};

constexpr std::array<SceneGroup, 4> kSceneGroups = {{
    {"Lighting",
     "Control how far light travels and how it catches the edges of sprites.",
     {"video.radiance_cascades", "video.light_intensity", "video.light_reach", "video.light_shafts",
      "video.rim_lighting"}},
    {"Shadows",
     "Ground characters and soften the corners of the scene.",
     {"video.soft_shadows", "video.shadow_strength", "video.ambient_occlusion"}},
    {"Time & Weather",
     "Choose a time of day, a moving sky and local weather outdoors.",
     {"video.day_night_cycle", "video.environment_light", "video.weather", "video.mist",
      "video.ambient_particles"}},
    {"Color & Surfaces",
     "Adjust the palette, texture detail, water and footstep effects.",
     {"video.color_grade", "video.scene_detail", "video.water_effects",
      "video.footstep_particles"}},
}};

ui::SubViewKind DisplayCategoryFor(std::string_view id)
{
    using Kind = ui::SubViewKind;
    if (id.starts_with("video.tex") || id == "video.aa_mode" || id == "video.precise_geometry" ||
        id == "video.motion_interpolation")
    {
        return Kind::TextureSettings;
    }
    if (id.starts_with("video.hud") || id == "video.metrics_hud_mode" ||
        id == "gameplay.input_display" || id == "video.flash_reduction")
    {
        return Kind::DisplayHud;
    }
    if (id == "video.scene_preset" ||
        std::ranges::any_of(kSceneGroups, [id](const auto& group)
                            { return std::ranges::contains(group.settings, id); }))
    {
        return Kind::DisplayExperimental;
    }
    if (id == "video.present_shader" || id == "video.post_aa" || id == "video.display_effect")
    {
        return Kind::DisplayFilters;
    }
    return Kind::DisplayColor;
}

ui::SubViewKind CategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    switch (spec.menu_page)
    {
    case SettingPage::Game:
        return GameCategoryFor(spec);
    case SettingPage::Display:
        return DisplayCategoryFor(id);
    case SettingPage::Sound:
        return id == "audio.device" || id == "audio.latency" || id == "audio.low_pass" ||
                       id == "audio.character"
                   ? Kind::SoundOutput
                   : Kind::SoundBehavior;
    default:
        return Kind::None;
    }
}

void AppendCategoryRows(std::vector<ui::Row>& rows, Settings& st, ui::SubViewKind kind,
                        bool vanilla, const DynamicChoicesRegistry* choices)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(vanilla && spec.vanilla_off) && HasRealChoice(spec, st, choices))
        {
            rows.push_back(RowForSetting(spec, st, choices));
        }
    }
}

[[nodiscard]] ui::Row LevelLockAllRow(Settings& st)
{
    constexpr int kAllLevelLockMask = 0xFF;
    return ui::Choice(
        "Level Lock (All)", {"Off", "On"},
        [&st] { return (st.cheats.level_lock & kAllLevelLockMask) == kAllLevelLockMask ? 1 : 0; },
        [&st](int locked) { st.cheats.level_lock = locked != 0 ? kAllLevelLockMask : 0; },
        "Freeze EXP gains for all party members (per-character locks are in Party Editor).");
}

struct CheatGroupSpec
{
    const char* name;
    const char* help;
    static constexpr std::size_t kMaxSettings = 8;
    std::array<std::string_view, kMaxSettings> settings;
};

constexpr std::array<CheatGroupSpec, 4> kCheatGroups = {{
    {"Rewards & Multipliers",
     "EXP, Zenny, drop, item, fish multipliers, bench EXP share, Shared Training, and Level Lock.",
     {"cheats.exp_multiplier", "cheats.zenny_multiplier", "cheats.drop_rate_multiplier",
      "cheats.item_multiplier", "cheats.fish_multiplier", "cheats.bench_exp_percent",
      "cheats.shared_training", ""}},
    {"Battle & Combat",
     "Post-battle recovery, Second Wind, AP costs, escape rates, and RNG mode.",
     {"cheats.second_wind", "cheats.post_battle_recovery", "cheats.ap_cost_percent",
      "cheats.dragon_ap_percent", "cheats.escape_rate_mode", "cheats.rng_mode", "", ""}},
    {"Skills, Steal & Masters",
     "Enemy skill learning, stealing, Master lessons and penalties, and Skill Notes.",
     {"cheats.learn_rate_mode", "cheats.steal_rate_mode", "cheats.master_learn_all",
      "cheats.master_penalty_mode", "cheats.master_level_mode", "cheats.free_skill_notes", "", ""}},
    {"Exploration, Fishing & Shops",
     "Random encounters, field regen, fishing line & lure, desert water, and shop prices.",
     {"cheats.no_random_encounters", "cheats.encounter_rate", "cheats.field_step_regen",
      "cheats.fishing_tension_mode", "cheats.keep_fishing_lure", "cheats.desert_water_mode",
      "cheats.shop_buy_percent", "cheats.shop_sell_percent"}},
}};

void AppendCheatSettings(const CheatGroupSpec& group, Settings& st, ui::Model& m)
{
    for (const auto id : group.settings)
    {
        if (!id.empty())
        {
            AppendSettingById(m.sub_rows, st, id, false);
        }
    }
}

void AppendRowGroup(std::vector<ui::Row>& rows, std::string_view header,
                    std::vector<ui::Row>& group)
{
    if (group.empty())
    {
        return;
    }
    rows.push_back(ui::Header(std::string(header)));
    for (ui::Row& row : group)
    {
        rows.push_back(std::move(row));
    }
}

void BuildQualityOfLifeSubView(Settings& st, ui::Model& m, bool vanilla)
{
    static constexpr std::array<std::string_view, 4> kStartupKeys = {
        "skip_logo",
        "quick_title",
        "intro_fade",
        "title_settings_shortcut",
    };
    static constexpr std::array<std::string_view, 6> kSpeedKeys = {
        "fast_forward_speed", "fast_forward_mode", "battle_fast_forward",
        "mute_fast_forward",  "message_speed",     "fast_cd_load",
    };
    m.sub_title = "Quality of Life";
    std::vector<ui::Row> speed;
    std::vector<ui::Row> world;
    std::vector<ui::Row> startup;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section != "qol" || spec.menu_page == SettingPage::None ||
            (vanilla && spec.vanilla_off) || !HasRealChoice(spec, st))
        {
            continue;
        }
        if (std::ranges::find(kStartupKeys, spec.key) != kStartupKeys.end())
        {
            startup.push_back(RowForSetting(spec, st));
        }
        else if (std::ranges::find(kSpeedKeys, spec.key) != kSpeedKeys.end())
        {
            speed.push_back(RowForSetting(spec, st));
        }
        else
        {
            world.push_back(RowForSetting(spec, st));
        }
    }
    AppendRowGroup(m.sub_rows, "Speed & Loading", speed);
    AppendRowGroup(m.sub_rows, "Movement & World", world);
    AppendRowGroup(m.sub_rows, "Startup & Title", startup);
}

void BuildExperimental(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Experimental";
    if (ov.cfg.vanilla || !AppendSettingById(m.sub_rows, st, "video.scene_preset", false))
    {
        return;
    }
    for (std::size_t i = 0; i < kSceneGroups.size(); ++i)
    {
        const auto& group = kSceneGroups[i];
        bool& open = ov.menu.scene_groups.at(i);
        m.sub_rows.push_back(ui::Expander(group.name, open, [&open] { open = !open; }, group.help));
        if (open)
        {
            for (const auto id : group.settings)
            {
                if (!id.empty())
                {
                    AppendSettingById(m.sub_rows, st, id, false);
                }
            }
        }
    }
}

}

void AddCategory(OverlayState& ov, Settings& st, ui::Tab& t, ui::SubViewKind kind,
                 const char* label, const char* help)
{
    // Do not show empty categories when a feature or platform is stripped.
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(ov.cfg.vanilla && spec.vanilla_off) && HasRealChoice(spec, st, &ov.dynamic_choices))
        {
            t.rows.push_back(MakeSubRow(ov, label, kind, {}, help));
            return;
        }
    }
}

void BuildBoostersSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    static constexpr std::array<CmdRowSpec, 2> kBoosterCmds = {{
        {"Restore Party HP / AP", OverlayCommand::RestoreParty, "",
         "Refill active party members' HP and AP immediately."},
        {"Grant Max Zenny", OverlayCommand::GrantMaxZenny, "",
         "Set party Zenny to the maximum value."},
    }};
    m.sub_title = "Cheats";
    for (std::size_t i = 0; i < kCheatGroups.size(); ++i)
    {
        const auto& group = kCheatGroups[i];
        bool& open = ov.menu.cheat_groups.at(i);
        m.sub_rows.push_back(ui::Expander(group.name, open, [&open] { open = !open; }, group.help));
        if (!open)
        {
            continue;
        }
        AppendCheatSettings(group, st, m);
        if (i == 0U)
        {
            m.sub_rows.push_back(LevelLockAllRow(st));
        }
    }
    bool& actions_open = ov.menu.cheat_groups.at(kCheatGroups.size());
    m.sub_rows.push_back(ui::Expander(
        "Party Actions", actions_open, [&actions_open] { actions_open = !actions_open; },
        "One-shot party restore and currency actions."));
    if (actions_open)
    {
        for (const CmdRowSpec& c : kBoosterCmds)
        {
            m.sub_rows.push_back(MakeCommandRow(ov, c));
        }
    }
    if (HasPartyEditor(ov))
    {
        m.sub_rows.push_back(ui::SubViewRow(
            "Party Editor",
            [&ov] { ov.menu.ShowSubView(ui::SubViewKind::PartyEditor, ui::SubViewKind::Boosters); },
            {}, "Edit character levels, base stats, Masters, and move skills to the Skill Note."));
    }
}

void BuildCategorySubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    using Kind = ui::SubViewKind;

    if (ov.menu.sub_view == Kind::GameFixes)
    {
        m.sub_title = "Game Fixes";
        AppendSectionRows(m.sub_rows, st, "fixes", ov.cfg.vanilla);
        return;
    }
    if (ov.menu.sub_view == Kind::QualityOfLife)
    {
        BuildQualityOfLifeSubView(st, m, ov.cfg.vanilla);
        return;
    }

    if (ov.menu.sub_view == Kind::DisplayExperimental)
    {
        BuildExperimental(ov, st, m);
        return;
    }

    struct CategoryTitle
    {
        Kind kind;
        const char* title;
    };

    static constexpr std::array<CategoryTitle, 7> kTitles = {{
        {Kind::GameplaySettings, "Speed & Loading"},
        {Kind::RecoverySettings, "Autosave & Rewind"},
        {Kind::StartupSettings, "Startup & Title"},
        {Kind::DisplayFilters, "Screen Filters"},
        {Kind::TextureSettings, "Rendering & Textures"},
        {Kind::DisplayColor, "Color & Sync"},
        {Kind::DisplayHud, "HUD & Accessibility"},
    }};
    for (const auto& entry : kTitles)
    {
        if (entry.kind == ov.menu.sub_view)
        {
            m.sub_title = entry.title;
            AppendCategoryRows(m.sub_rows, st, entry.kind, ov.cfg.vanilla, &ov.dynamic_choices);
            return;
        }
    }
}

}
