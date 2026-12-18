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
    if (id == "video.vsync")
    {
        return Kind::None;
    }
    if (id.starts_with("video.tex") || id == "video.aa_mode" || id == "video.precise_geometry")
    {
        return Kind::TextureSettings;
    }
    if (id.starts_with("video.hud") || id == "video.metrics_hud_mode" ||
        id == "gameplay.input_display" || id == "video.flash_reduction")
    {
        return Kind::DisplayHud;
    }
    if (id == "video.scene_preset" || id == "video.motion_interpolation" ||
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
    constexpr unsigned kAllLevelLockMask = 0xFFU;
    return ui::Choice(
        "Level Lock (All)", {"Off", "On"},
        [&st]
        {
            return (static_cast<unsigned>(st.cheats.level_lock) & kAllLevelLockMask) ==
                           kAllLevelLockMask
                       ? 1
                       : 0;
        },
        [&st](int locked)
        { st.cheats.level_lock = locked != 0 ? static_cast<int>(kAllLevelLockMask) : 0; },
        "Hold EXP at next level - 1 for all party members until Masters are unlocked.");
}

constexpr std::array<std::string_view, 7> kLevelLockCharNames = {
    "Ryu", "Nina", "Garr", "Teepo", "Rei", "Momo", "Peco",
};

void AppendPerCharacterLevelLockRows(Settings& st, ui::Model& m)
{
    for (std::size_t idx = 0U; idx < kLevelLockCharNames.size(); ++idx)
    {
        const unsigned bit = 1U << static_cast<unsigned>(idx);
        const std::string_view name = kLevelLockCharNames[idx];
        m.sub_rows.push_back(ui::Choice(
            "Level Lock: " + std::string(name), {"Off", "On"}, [&st, bit]
            { return (static_cast<unsigned>(st.cheats.level_lock) & bit) != 0U ? 1 : 0; },
            [&st, bit](int locked)
            {
                const auto cur = static_cast<unsigned>(st.cheats.level_lock);
                st.cheats.level_lock = static_cast<int>(locked != 0 ? (cur | bit) : (cur & ~bit));
            },
            "Hold " + std::string(name) +
                "'s EXP at next level - 1 until unlocked so you can wait for Masters."));
    }
}

struct CheatGroupSpec
{
    ui::SubViewKind kind;
    const char* name;
    const char* help;
    static constexpr std::size_t kMaxSettings = 8;
    std::array<std::string_view, kMaxSettings> settings;
};

constexpr std::array<CheatGroupSpec, 5> kCheatGroups = {{
    {ui::SubViewKind::CheatsRewards,
     "Rewards & EXP",
     "EXP, Zenny, drop, and item multipliers, plus bench party EXP share.",
     {"cheats.exp_multiplier", "cheats.zenny_multiplier", "cheats.drop_rate_multiplier",
      "cheats.item_multiplier", "cheats.bench_exp_percent", "", "", ""}},
    {ui::SubViewKind::CheatsBattle,
     "Combat & Survival",
     "Post-battle recovery, AP costs, damage cap, magic INT scaling, escape, and RNG.",
     {"cheats.post_battle_recovery", "cheats.ap_cost_percent", "cheats.dragon_ap_percent",
      "cheats.uncapped_damage", "cheats.magic_int_boost", "cheats.escape_rate_mode",
      "cheats.rng_mode", ""}},
    {ui::SubViewKind::CheatsSkills,
     "Skills & Masters",
     "Enemy skill learning, stealing, Master lessons and penalties, and Skill Notes.",
     {"cheats.learn_rate_mode", "cheats.steal_rate_mode", "cheats.master_learn_all",
      "cheats.master_penalty_mode", "cheats.master_level_mode", "cheats.free_skill_notes", "", ""}},
    {ui::SubViewKind::CheatsExploration,
     "Field & Shops",
     "Random encounters, field step regen, desert water drain, and shop buy/sell prices.",
     {"cheats.no_random_encounters", "cheats.encounter_rate", "cheats.field_step_regen",
      "cheats.desert_water_mode", "cheats.shop_buy_percent", "cheats.shop_sell_percent", "", ""}},
    {ui::SubViewKind::CheatsMinigames,
     "Minigames",
     "Fishing catch multiplier, line tension forgiveness, and keeping lures on line snap.",
     {"cheats.fish_multiplier", "cheats.fishing_tension_mode", "cheats.keep_fishing_lure", "", "",
      "", "", ""}},
}};

bool IsCheatSettingNonDefault(std::string_view id, const Settings& st)
{
    const SettingSpec* spec = FindSetting(id);
    if (spec == nullptr)
    {
        return false;
    }
    if (spec->type == SettingType::Bool && spec->get_bool != nullptr)
    {
        return spec->get_bool(st) != spec->default_bool;
    }
    if ((spec->type == SettingType::Choice || spec->type == SettingType::IntRange) &&
        spec->get_int != nullptr)
    {
        return spec->get_int(st) != spec->default_int;
    }
    return false;
}

std::string CheatGroupSummary(const CheatGroupSpec& group, const Settings& st)
{
    int active = 0;
    for (const auto id : group.settings)
    {
        if (!id.empty() && IsCheatSettingNonDefault(id, st))
        {
            ++active;
        }
    }
    return active > 0 ? (std::to_string(active) + " active") : std::string();
}

std::string LevelLockSummary(const Settings& st)
{
    constexpr unsigned kAllPlayableMask = 0x7FU;
    const auto mask = static_cast<unsigned>(st.cheats.level_lock) & kAllPlayableMask;
    if (mask == 0U)
    {
        return {};
    }
    if (mask == kAllPlayableMask)
    {
        return "All locked";
    }
    int count = 0;
    for (std::size_t idx = 0U; idx < kLevelLockCharNames.size(); ++idx)
    {
        if ((mask & (1U << static_cast<unsigned>(idx))) != 0U)
        {
            ++count;
        }
    }
    return std::to_string(count) + " locked";
}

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

void BuildCheatsPartyActionsSubView(OverlayState& ov, ui::Model& m)
{
    static constexpr std::array<CmdRowSpec, 2> kBoosterCmds = {{
        {"Restore Party HP / AP", OverlayCommand::RestoreParty, "",
         "Refill active party members' HP and AP immediately."},
        {"Grant Max Zenny", OverlayCommand::GrantMaxZenny, "",
         "Set party Zenny to the maximum value."},
    }};
    m.sub_title = "Party Actions";
    if (AssistsLocked(ov))
    {
        return;
    }
    for (const CmdRowSpec& c : kBoosterCmds)
    {
        m.sub_rows.push_back(MakeCommandRow(ov, c));
    }
}

bool TryBuildCheatSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    using Kind = ui::SubViewKind;
    for (const CheatGroupSpec& group : kCheatGroups)
    {
        if (ov.menu.sub_view == group.kind)
        {
            m.sub_title = group.name;
            if (!AssistsLocked(ov))
            {
                AppendCheatSettings(group, st, m);
            }
            return true;
        }
    }
    if (ov.menu.sub_view == Kind::CheatsLevelLock)
    {
        m.sub_title = "Per-Character Level Lock";
        if (!AssistsLocked(ov))
        {
            m.sub_rows.push_back(LevelLockAllRow(st));
            AppendPerCharacterLevelLockRows(st, m);
        }
        return true;
    }
    if (ov.menu.sub_view == Kind::CheatsPartyActions)
    {
        BuildCheatsPartyActionsSubView(ov, m);
        return true;
    }
    return false;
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

bool IsQualityOfLifeRow(const SettingSpec& spec, const Settings& st, bool vanilla)
{
    static constexpr std::array<std::string_view, 3> kTopLevelElsewhere = {
        "message_speed",
        "fast_forward_speed",
        "fast_forward_audio",
    };
    const bool is_loading_perf =
        spec.section == "gameplay" && (spec.key == "loading_turbo" || spec.key == "asset_cache" ||
                                       spec.key == "async_texture_decode");
    if ((spec.section != "qol" && !is_loading_perf) || spec.menu_page == SettingPage::None)
    {
        return false;
    }
    if (spec.section == "qol" && std::ranges::contains(kTopLevelElsewhere, spec.key))
    {
        return false;
    }
    return !(vanilla && spec.vanilla_off) && HasRealChoice(spec, st);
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
        "fast_forward_mode", "battle_fast_forward", "fast_cd_load",
        "loading_turbo",     "asset_cache",         "async_texture_decode",
    };
    m.sub_title = "Quality of Life";
    std::vector<ui::Row> speed;
    std::vector<ui::Row> world;
    std::vector<ui::Row> startup;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!IsQualityOfLifeRow(spec, st, vanilla))
        {
            continue;
        }
        if (std::ranges::contains(kStartupKeys, spec.key))
        {
            startup.push_back(RowForSetting(spec, st));
        }
        else if (std::ranges::contains(kSpeedKeys, spec.key))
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
    if (ov.cfg.vanilla)
    {
        return;
    }
    AppendSettingById(m.sub_rows, st, "video.scene_preset", false);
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
    AppendSettingById(m.sub_rows, st, "video.motion_interpolation", false);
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

std::string ActiveModsBannerText(const OverlayState& ov)
{
    if (!ov.cfg.mod_count || !ov.cfg.mod_enabled || !ov.cfg.mod_name)
    {
        return {};
    }
    const std::size_t total = ov.cfg.mod_count();
    std::string names;
    std::size_t active = 0U;
    constexpr std::size_t kMaxListedMods = 2U;
    for (std::size_t i = 0U; i < total; ++i)
    {
        if (!ov.cfg.mod_enabled(i))
        {
            continue;
        }
        ++active;
        if (active <= kMaxListedMods)
        {
            if (!names.empty())
            {
                names += ", ";
            }
            names += ov.cfg.mod_name(i);
        }
    }
    if (active == 0U)
    {
        return {};
    }
    if (active > kMaxListedMods)
    {
        names += " +" + std::to_string(active - kMaxListedMods) + " more";
    }
    return "Active Mods (" + std::to_string(active) + "): " + names +
           " (may override combat/EXP cheats)";
}

void AppendBoosterTailGroups(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_rows.push_back(ui::SubViewRow(
        "Per-Character Level Lock",
        [&ov] { ov.menu.ShowSubView(ui::SubViewKind::CheatsLevelLock, ui::SubViewKind::Boosters); },
        [&st] { return LevelLockSummary(st); },
        "Hold EXP at next level - 1 for individual characters until Masters are unlocked."));
    m.sub_rows.push_back(ui::SubViewRow(
        "Party Actions", [&ov]
        { ov.menu.ShowSubView(ui::SubViewKind::CheatsPartyActions, ui::SubViewKind::Boosters); },
        {}, "One-shot party restore and currency actions."));
}

void BuildBoostersSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Cheats";
    if (AssistsLocked(ov))
    {
        return;
    }
    if (std::string notice = ActiveModsBannerText(ov); !notice.empty())
    {
        ui::Row banner = ui::Header(std::move(notice));
        banner.help = "External .pk4 mods are enabled in Play > Mods and may override built-in "
                      "combat, recovery, or EXP rules.";
        m.sub_rows.push_back(std::move(banner));
    }
    for (const CheatGroupSpec& group : kCheatGroups)
    {
        m.sub_rows.push_back(ui::SubViewRow(
            group.name,
            [&ov, kind = group.kind] { ov.menu.ShowSubView(kind, ui::SubViewKind::Boosters); },
            [&st, &group] { return CheatGroupSummary(group, st); }, group.help));
    }
    AppendBoosterTailGroups(ov, st, m);
}

namespace
{
struct CategoryTitle
{
    ui::SubViewKind kind;
    const char* title;
    bool gameplay_assist;
};

constexpr std::array<CategoryTitle, 7> kCategoryTitles = {{
    {ui::SubViewKind::GameplaySettings, "Speed & Loading", true},
    {ui::SubViewKind::RecoverySettings, "Autosave & Rewind", true},
    {ui::SubViewKind::StartupSettings, "Startup & Title", true},
    {ui::SubViewKind::DisplayFilters, "Screen Filters", false},
    {ui::SubViewKind::TextureSettings, "Rendering & Textures", false},
    {ui::SubViewKind::DisplayColor, "Color & Sync", false},
    {ui::SubViewKind::DisplayHud, "HUD & Accessibility", false},
}};
} // namespace

void BuildCategorySubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    using Kind = ui::SubViewKind;
    const bool locked = AssistsLocked(ov);
    if (TryBuildCheatSubView(ov, st, m))
    {
        return;
    }
    if (ov.menu.sub_view == Kind::GameFixes)
    {
        m.sub_title = "Game Fixes";
        AppendSectionRows(m.sub_rows, st, "fixes", locked);
        return;
    }
    if (ov.menu.sub_view == Kind::QualityOfLife)
    {
        BuildQualityOfLifeSubView(st, m, locked);
        return;
    }
    if (ov.menu.sub_view == Kind::DisplayExperimental)
    {
        BuildExperimental(ov, st, m);
        return;
    }
    for (const auto& entry : kCategoryTitles)
    {
        if (entry.kind == ov.menu.sub_view)
        {
            m.sub_title = entry.title;
            AppendCategoryRows(m.sub_rows, st, entry.kind,
                               entry.gameplay_assist ? locked : ov.cfg.vanilla,
                               &ov.dynamic_choices);
            return;
        }
    }
}

}
