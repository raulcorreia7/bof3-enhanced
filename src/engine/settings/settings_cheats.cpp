#include "engine/core/math/math.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "scaling/formulas.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace runtime::detail
{
namespace
{

template <int CheatSettings::* Field> int GetCheatInt(const Settings& s)
{
    return s.cheats.*Field;
}

template <int CheatSettings::* Field> void SetCheatInt(Settings& s, int v)
{
    s.cheats.*Field = std::clamp(v, kMinCheatMultiplier, kMaxCheatMultiplier);
}

template <int CheatSettings::* Field> void SetCheatValue(Settings& s, int v)
{
    s.cheats.*Field = v;
}

int GetFastForwardModeInt(const Settings& s)
{
    return s.fast_forward_toggle ? 1 : 0;
}

void SetFastForwardModeInt(Settings& s, int v)
{
    s.fast_forward_toggle = (v != 0);
}

int NormalizeFastForwardSpeedValue(std::int64_t value)
{
    if (value <= 0)
    {
        return static_cast<int>(kUncappedFastForwardSpeed);
    }
    return static_cast<int>(
        core::math::Clamp<std::int64_t>(value, kMinFastForwardSpeed, kMaxFastForwardSpeed));
}

template <int Min, int Max> int ClampInt64Setting(std::int64_t raw) noexcept
{
    return static_cast<int>(core::math::Clamp<std::int64_t>(raw, Min, Max));
}

constexpr int kCombatScalingMin = scaling::kCombatScalingUIMinPercent;
constexpr int kCombatScalingMax = scaling::kCombatScalingUIMaxPercent;
constexpr int kCombatScalingHardMin = scaling::kCombatScalingMinPercent;
constexpr int kCombatScalingHardMax = scaling::kCombatScalingMaxPercent;
constexpr int kCombatScalingStep = scaling::kCombatScalingStepPercent;

scaling::DifficultyScalingState ReadDifficultyState(const Settings& s) noexcept
{
    return {
        .mode = s.cheats.difficulty_scaling_mode,
        .world_tier = s.cheats.world_tier,
        .director = s.cheats.dragon_trial_director,
        .monster_level_scaling = s.cheats.monster_level_scaling,
        .monster_level_offset = s.cheats.monster_level_offset,
        .monster_level_target = s.cheats.monster_level_target,
    };
}

void WriteDifficultyState(Settings& s, const scaling::DifficultyScalingState& st) noexcept
{
    s.cheats.difficulty_scaling_mode = st.mode;
    s.cheats.world_tier = st.world_tier;
    s.cheats.dragon_trial_director = st.director;
    s.cheats.monster_level_scaling = st.monster_level_scaling;
    s.cheats.monster_level_offset = st.monster_level_offset;
    s.cheats.monster_level_target = st.monster_level_target;
}

void SetDifficultyScalingMode(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionDifficultyMode(ReadDifficultyState(s), v));
}

void SetWorldTier(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionDragonTrialTier(ReadDifficultyState(s), v));
    if (s.cheats.world_tier > 0 || s.cheats.dragon_trial_director > 0)
    {
        s.cheats.boss_scaling_mode = scaling::kBossScalingTiered;
        s.cheats.enemy_pack_scaling = scaling::kEnemyPackAdaptive;
    }
    else
    {
        s.cheats.boss_scaling_mode = scaling::kBossScalingNative;
        s.cheats.enemy_pack_scaling = scaling::kEnemyPackOff;
    }
}

void SetDragonTrialDirector(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionDragonTrialDirector(ReadDifficultyState(s), v));
    if (s.cheats.dragon_trial_director > 0 || s.cheats.world_tier > 0)
    {
        s.cheats.boss_scaling_mode = scaling::kBossScalingTiered;
        s.cheats.enemy_pack_scaling = scaling::kEnemyPackAdaptive;
    }
    else
    {
        s.cheats.boss_scaling_mode = scaling::kBossScalingNative;
        s.cheats.enemy_pack_scaling = scaling::kEnemyPackOff;
    }
}

void SetScalingCurve(Settings& s, int v)
{
    ApplyScalingCurveDefaults(s.cheats, v);
}

constexpr std::array<ChoiceOption, 3> kPartyChangeChoices = {{
    {"off", "Off", runtime::kPartyChangeOff},
    {"joined", "Anywhere (Joined)", runtime::kPartyChangeJoined},
    {"all", "Anywhere (All)", runtime::kPartyChangeAll},
}};

bool GetDebugNoClip(const Settings& s)
{
    return s.debug_noclip || s.cheats.debug_noclip;
}

void SetDebugNoClip(Settings& s, bool v)
{
    s.debug_noclip = v;
    s.cheats.debug_noclip = v;
}

void SetMonsterLevelScaling(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionEnemyLevelPreset(ReadDifficultyState(s), v));
}

void SetMonsterLevelOffset(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionEnemyLevelOffset(ReadDifficultyState(s), v));
}

void SetMonsterLevelTarget(Settings& s, int v)
{
    WriteDifficultyState(s, scaling::TransitionEnemyLevelTarget(ReadDifficultyState(s), v));
}

void SetFieldStepRegen(Settings& s, int v)
{
    const int clamped =
        core::math::Clamp(v, runtime::kFieldStepRegenOff, runtime::kFieldStepRegenCustom);
    s.cheats.field_step_regen = clamped;
    bool matched = false;
    const int preset_percent = scaling::FieldRegenPresetPercent(clamped, matched);
    if (matched)
    {
        s.cheats.field_step_regen_percent = preset_percent;
    }
}

void SetFieldStepRegenPercent(Settings& s, int v)
{
    const int clamped = core::math::Clamp(v, runtime::kFieldStepRegenPercentMin,
                                          runtime::kFieldStepRegenPercentMax);
    s.cheats.field_step_regen_percent = clamped;
    s.cheats.field_step_regen = scaling::FieldRegenModeForPercent(clamped);
}

constexpr std::array<ChoiceOption, 5> kLearnRateChoices = {{
    {"retail", "Retail", 0},
    {"smooth", "Smooth Pity", 1},
    {"double", "2x", 2},
    {"guaranteed", "Guaranteed", 3},
    {"fast", "Fast Pity", 4},
}};
constexpr std::array<ChoiceOption, 5> kStealRateChoices = {{
    {"retail", "Retail", 0},
    {"pity", "Pity", 1},
    {"double", "2x", 2},
    {"triple", "3x", 3},
    {"guaranteed", "Guaranteed", 4},
}};
constexpr std::array<ChoiceOption, 4> kEscapeRateChoices = {{
    {"retail", "Retail", 0},
    {"double", "2x", 1},
    {"guaranteed", "Guaranteed", 2},
    {"pity", "Smart Pity", 3},
}};
constexpr std::array<ChoiceOption, 5> kScalingCurveChoices = {{
    {"off", "Off (Retail)", 0},
    {"balanced", "Balanced", 1},
    {"dynamic", "Dynamic", 2},
    {"challenge", "Challenge", 3},
    {"overdrive", "Overdrive", 4},
}};
constexpr std::array<ChoiceOption, 3> kDifficultyScalingModeChoices = {{
    {"off", "Off", 0},
    {"dragon_trial", "Dragon Trial (Adaptive)", 1},
    {"enemy_level", "Enemy Level Scaling", 2},
}};
constexpr std::array<ChoiceOption, 4> kDragonTrialDirectorChoices = {{
    {"off", "Off", 0},
    {"gentle", "Gentle", 1},
    {"standard", "Standard", 2},
    {"aggressive", "Aggressive", 3},
}};
constexpr std::array<ChoiceOption, 5> kEnemyActionTicketChoices = {{
    {"off", "Off", runtime::kEnemyTicketModeOff},
    {"auto", "Auto (Large Packs)", runtime::kEnemyTicketModeAuto},
    {"tactical", "Tactical", runtime::kEnemyTicketModeTactical},
    {"aggressive", "Aggressive", runtime::kEnemyTicketModeAggressive},
    {"custom", "Custom", runtime::kEnemyTicketModeCustom},
}};

constexpr std::array<ChoiceOption, 5> kEnemyPackScalingChoices = {{
    {"off", "Off", 0},
    {"adaptive", "Adaptive (Dragon Trial)", 4},
    {"subtle", "Subtle (+1 max)", 1},
    {"balanced", "Balanced (+2 max)", 2},
    {"swarm", "Swarm (+3 max)", 3},
}};
constexpr std::array<ChoiceOption, 3> kBossScalingModeChoices = {{
    {"native", "Native / Off", 0},
    {"matched", "Level Matched", 1},
    {"tiered", "Tiered Bosses", 2},
}};
constexpr std::array<ChoiceOption, 4> kMasterPenaltyChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"none", "None", 2},
    {"floor", "Floor >= 1", 3},
}};
constexpr std::array<ChoiceOption, 4> kMasterLevelChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"one", "1 Level", 2},
    {"faster", "Faster (-1)", 3},
}};
constexpr std::array<ChoiceOption, 5> kRecoveryChoices = {{
    {"off", "Off", runtime::kPostBattleRecoveryOff},
    {"cleanse", "Cleanse", runtime::kPostBattleRecoveryCleanse},
    {"revive", "Revive", runtime::kPostBattleRecoveryRevive},
    {"revive_cleanse", "Revive + Cleanse", runtime::kPostBattleRecoveryReviveCleanse},
    {"full", "Full Restore", runtime::kPostBattleRecoveryFull},
}};
constexpr std::array<ChoiceOption, 7> kAreaScalingChoices = {{
    {"off", "Off", runtime::kAreaScalingOff},
    {"under", "Under (-2)", runtime::kAreaScalingUnder},
    {"close", "Close (-1)", runtime::kAreaScalingClose},
    {"equal", "Equal (0)", runtime::kAreaScalingEqual},
    {"over", "Over (+2)", runtime::kAreaScalingOver},
    {"hard", "Hard (+4)", runtime::kAreaScalingHard},
    {"custom", "Custom", runtime::kAreaScalingCustom},
}};
constexpr std::array<ChoiceOption, 5> kStepRegenChoices = {{
    {"off", "Off", runtime::kFieldStepRegenOff},
    {"light", "Light", runtime::kFieldStepRegenLight},
    {"medium", "Medium", runtime::kFieldStepRegenMedium},
    {"strong", "Strong", runtime::kFieldStepRegenStrong},
    {"custom", "Custom", runtime::kFieldStepRegenCustom},
}};
constexpr std::array<ChoiceOption, 4> kFishingTensionChoices = {{
    {"retail", "Retail", 0},
    {"forgiving", "Forgiving", 1},
    {"relaxed", "Relaxed", 2},
    {"no_snap", "No Snap", 3},
}};
constexpr std::array<ChoiceOption, 3> kDesertWaterChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"none", "None", 2},
}};

constexpr std::array<ChoiceOption, 7> kFastForwardSpeedChoices = {{
    {"2", "2x", 2},
    {"3", "3x", 3},
    {"4", "4x", 4},
    {"8", "8x", 8},
    {"16", "16x", 16},
    {"32", "32x", 32},
    {"0", "Max", 0},
}};

constexpr std::array<ChoiceOption, 2> kFastForwardModeChoices = {{
    {"hold", "Hold", 0},
    {"toggle", "Toggle", 1},
}};

constexpr std::array<ChoiceOption, 3> kFastForwardAudioChoices = {{
    {"time_stretch", "Time Stretch", kFastForwardAudioTimeStretch},
    {"pitch_shift", "Pitch Shift", kFastForwardAudioPitchShift},
    {"mute", "Mute", kFastForwardAudioMute},
}};

constexpr auto kCheatsSettings = std::to_array<SettingSpec>({
    {
        .id = "qol.fast_forward_speed",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "fast_forward_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast-Forward Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fast-forward speed multiplier (0 for uncapped, or 1-100 exact; quick presets: "
                "2, 3, 4, 8, 16, 32, 0)",
        .default_int = static_cast<int>(kDefaultFastForwardSpeed),
        .has_hard_int_bounds = true,
        .hard_int_min = 0,
        .hard_int_max = kMaxFastForwardSpeed,
        .choices = kFastForwardSpeedChoices,
        .get_int = &GetUIntField<&Settings::fast_forward_speed>,
        .set_int = &SetUIntField<&Settings::fast_forward_speed>,
        .normalize_int = &NormalizeFastForwardSpeedValue,
    },
    {
        .id = "cheats.no_random_encounters",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "no_random_encounters",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "No Random Encounters",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Disable random battles on the field and world map",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::no_random_encounters>,
        .set_bool = &SetCheatBool<&CheatSettings::no_random_encounters>,
    },
    {
        .id = "qol.fast_run",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "fast_run",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast Run",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Run faster on the field and world map using the configured Fast Run speed",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::fast_run>,
        .set_bool = &SetCheatBool<&CheatSettings::fast_run>,
    },
    {
        .id = "qol.fast_run_speed",
        .type = SettingType::IntRange,
        .section = "qol",
        .key = "fast_run_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast Run Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Field running speed (50% to 300%, keeps walking speed untouched)",
        .default_int = runtime::kFastRunSpeedDefaultPercent,
        .int_min = scaling::kFastRunSpeedUIMinPercent,
        .int_max = scaling::kFastRunSpeedUIMaxPercent,
        .int_step = 5,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kFastRunSpeedMinPercent,
        .hard_int_max = runtime::kFastRunSpeedMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::fast_run_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fast_run_speed>,
        .normalize_int =
            &ClampInt64Setting<runtime::kFastRunSpeedMinPercent, runtime::kFastRunSpeedMaxPercent>,
    },
    {
        .id = "qol.fast_forward_mode",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "fast_forward_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast-Forward Mode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fast-forward activation mode (hold or toggle)",
        .default_int = 0,
        .choices = kFastForwardModeChoices,
        .get_int = &GetFastForwardModeInt,
        .set_int = &SetFastForwardModeInt,
    },
    {
        .id = "qol.fast_forward_audio",
        .type = SettingType::Choice,
        .section = "qol",
        .key = "fast_forward_audio",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast-Forward Audio",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Audio while fast-forwarding: time stretch keeps pitch, pitch shift follows "
                "speed, mute fades to silence",
        .default_int = kFastForwardAudioTimeStretch,
        .choices = kFastForwardAudioChoices,
        .get_int = &GetIntField<&Settings::fast_forward_audio>,
        .set_int = &SetIntField<&Settings::fast_forward_audio>,
    },
    {
        .id = "gameplay.rewind_enabled",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "rewind_enabled",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Rewind History",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Record periodic snapshots for live rewind",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::rewind_enabled>,
        .set_bool = &SetBoolField<&Settings::rewind_enabled>,
    },
    {
        .id = "gameplay.rewind_memory_mb",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "rewind_memory_mb",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Rewind Memory",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Limit stored rewind history (0-4096 MiB). Lowering removes oldest snapshots "
                "first.",
        .default_int = kDefaultRewindMemoryMb,
        .int_min = kMinRewindMemoryUIMb,
        .int_max = kMaxRewindMemoryUIMb,
        .int_step = 8,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinRewindMemoryMb,
        .hard_int_max = kMaxRewindMemoryMb,
        .unit = "MiB",
        .get_int = &GetIntField<&Settings::rewind_memory_mb>,
        .set_int = &SetIntField<&Settings::rewind_memory_mb>,
        .normalize_int = &ClampInt64Setting<kMinRewindMemoryMb, kMaxRewindMemoryMb>,
    },
    {
        .id = "cheats.leveling_speed",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "leveling_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Leveling Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Global EXP multiplier for all rewards (0% to 500%, default 150%; 0% = "
                "none, 100% is retail)",
        .default_int = kLevelingSpeedDefaultPercent,
        .int_min = scaling::kLevelingSpeedUIMinPercent,
        .int_max = scaling::kLevelingSpeedUIMaxPercent,
        .int_step = kLevelingSpeedStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = kLevelingSpeedMinPercent,
        .hard_int_max = kLevelingSpeedMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::leveling_speed>,
        .set_int = &SetCheatValue<&CheatSettings::leveling_speed>,
        .normalize_int = &ClampInt64Setting<kLevelingSpeedMinPercent, kLevelingSpeedMaxPercent>,
    },
    {
        .id = "cheats.zenny_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "zenny_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Zenny Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle zenny reward multiplier (0 to 10x; 0 = none)",
        .default_int = 1,
        .int_min = scaling::kCheatMultiplierUIMin,
        .int_max = scaling::kCheatMultiplierUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinCheatMultiplier,
        .hard_int_max = kMaxCheatMultiplier,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::zenny_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::zenny_multiplier>,
        .normalize_int = &ClampInt64Setting<kMinCheatMultiplier, kMaxCheatMultiplier>,
    },
    {
        .id = "cheats.drop_rate_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "drop_rate_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Drop Rate Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle item drop rate multiplier (0 to 10x; 0 = none)",
        .default_int = 1,
        .int_min = scaling::kCheatMultiplierUIMin,
        .int_max = scaling::kCheatMultiplierUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinCheatMultiplier,
        .hard_int_max = kMaxCheatMultiplier,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .normalize_int = &ClampInt64Setting<kMinCheatMultiplier, kMaxCheatMultiplier>,
    },
    {
        .id = "cheats.item_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "item_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Item Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Multiplier applied to received item quantities (0 to 10x; 0 = none)",
        .default_int = 1,
        .int_min = scaling::kCheatMultiplierUIMin,
        .int_max = scaling::kCheatMultiplierUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinCheatMultiplier,
        .hard_int_max = kMaxCheatMultiplier,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::item_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::item_multiplier>,
        .normalize_int = &ClampInt64Setting<kMinCheatMultiplier, kMaxCheatMultiplier>,
    },
    {
        .id = "cheats.fish_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "fish_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fish Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Multiplier applied to caught fish quantities (0 to 10x; 0 = none, 99 "
                "stack)",
        .default_int = 1,
        .int_min = scaling::kFishMultiplierUIMin,
        .int_max = scaling::kFishMultiplierUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = kMinCheatMultiplier,
        .hard_int_max = kMaxFishMultiplier,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fish_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::fish_multiplier>,
        .normalize_int = &ClampInt64Setting<kMinCheatMultiplier, kMaxFishMultiplier>,
    },
    {
        .id = "cheats.keep_fishing_lure",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "keep_fishing_lure",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Never Lose Fishing Lure",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Keep your equipped lure if the fishing line snaps",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::keep_fishing_lure>,
        .set_bool = &SetCheatBool<&CheatSettings::keep_fishing_lure>,
    },
    {
        .id = "cheats.master_learn_all",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "master_learn_all",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Master: Learn All at Once",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "A master teaches every skill a member qualifies for in one talk, one message each",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::master_learn_all>,
        .set_bool = &SetCheatBool<&CheatSettings::master_learn_all>,
    },
    {
        .id = "cheats.free_skill_notes",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "free_skill_notes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Free Skill Notes",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Allow transferring skills in camp without spending Skill Ink",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::free_skill_notes>,
        .set_bool = &SetCheatBool<&CheatSettings::free_skill_notes>,
    },
    {
        .id = "cheats.encounter_rate",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "encounter_rate",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Encounter Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Random battle frequency in percent of retail (0% to 400%, default 100%; "
                "<=0% off)",
        .default_int = 100,
        .int_min = scaling::kEncounterRateUIMinPercent,
        .int_max = scaling::kEncounterRateUIMaxPercent,
        .int_step = scaling::kEncounterRateStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kEncounterRateMinPercent,
        .hard_int_max = scaling::kEncounterRateMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::encounter_rate>,
        .set_int = &SetCheatValue<&CheatSettings::encounter_rate>,
        .normalize_int = &ClampInt64Setting<scaling::kEncounterRateMinPercent,
                                            scaling::kEncounterRateMaxPercent>,
    },
    {
        .id = "cheats.uncapped_damage",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "uncapped_damage",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Uncapped Damage (32767)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Raise damage (9999 to 32767), battle stat (999 to 32767), and enemy level "
                "(99 to 255) caps",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::uncapped_damage>,
        .set_bool = &SetCheatBool<&CheatSettings::uncapped_damage>,
    },
    {
        .id = "cheats.scaling_curve",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "scaling_curve",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Scaling Curve",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Progression formula for combat and level scaling (Off, Balanced, Dynamic, "
                "Challenge, or Overdrive)",
        .default_int = 0,
        .choices = kScalingCurveChoices,
        .get_int = &GetCheatInt<&CheatSettings::scaling_curve>,
        .set_int = &SetScalingCurve,
    },
    {
        .id = "cheats.enemy_pack_scaling",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "enemy_pack_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Enemy Pack Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Add extra enemy reinforcements in normal random encounters only (never affects "
                "bosses or scripted fights; Adaptive follows Dragon Trial tier)",
        .default_int = scaling::kEnemyPackDefault,
        .choices = kEnemyPackScalingChoices,
        .get_int = &GetCheatInt<&CheatSettings::enemy_pack_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_pack_scaling>,
    },
    {
        .id = "cheats.boss_scaling_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "boss_scaling_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Boss Scaling Mode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Control boss level scaling independently (Native/Off, Level Matched to regular "
                "curve, or Tiered Bosses)",
        .default_int = scaling::kBossScalingNative,
        .choices = kBossScalingModeChoices,
        .get_int = &GetCheatInt<&CheatSettings::boss_scaling_mode>,
        .set_int = &SetCheatValue<&CheatSettings::boss_scaling_mode>,
    },
    {
        .id = "cheats.max_level",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "max_level",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Max Party Level",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Maximum reachable party level (99 retail, up to 255 unlocked with extended "
                "growth and caps)",
        .default_int = scaling::kMaxLevelRetail,
        .int_min = scaling::kMaxLevelRetail,
        .int_max = scaling::kMaxLevelUnlocked,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kMaxLevelRetail,
        .hard_int_max = scaling::kMaxLevelUnlocked,
        .get_int = &GetCheatInt<&CheatSettings::max_level>,
        .set_int = &SetCheatValue<&CheatSettings::max_level>,
        .normalize_int = &ClampInt64Setting<scaling::kMaxLevelRetail, scaling::kMaxLevelUnlocked>,
    },
    {
        .id = "cheats.magic_int_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "magic_int_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Magic INT Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale offensive magic and dragon damage for party and enemies with Intelligence "
                "(-200% to +300%, 0% off; party +10% edge)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::magic_int_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::magic_int_scaling>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "qol.desert_compass",
        .type = SettingType::Bool,
        .section = "qol",
        .key = "desert_compass",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Desert of Death Compass",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Show live compass heading, Oasis direction, and route hint in the Desert of Death",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::desert_compass>,
        .set_bool = &SetCheatBool<&CheatSettings::desert_compass>,
    },
    {
        .id = "debug.noclip",
        .type = SettingType::Bool,
        .section = "debug",
        .key = "noclip",
        .config_section = "system.developer",
        .config_key = "noclip",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "No-Clip (Walk Through Walls)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Bypass field and world-map wall, cliff, water, and NPC collisions while staying "
                "safely inside map bounds",
        .default_bool = false,
        .get_bool = &GetDebugNoClip,
        .set_bool = &SetDebugNoClip,
    },
    {
        .id = "cheats.party_change_anywhere",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "party_change_anywhere",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Party Change Anywhere",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Allow swapping active party members outside the world map (joined roster or all "
                "characters)",
        .default_int = runtime::kPartyChangeOff,
        .choices = kPartyChangeChoices,
        .get_int = &GetCheatInt<&CheatSettings::party_change_anywhere>,
        .set_int = &SetCheatValue<&CheatSettings::party_change_anywhere>,
    },
    {
        .id = "cheats.bench_exp_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "bench_exp_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Bench EXP",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Share of battle EXP that benched party members earn (0% to 200%)",
        .default_int = 0,
        .int_min = scaling::kBenchExpUIMinPercent,
        .int_max = scaling::kBenchExpUIMaxPercent,
        .int_step = scaling::kBenchExpStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kBenchExpMinPercent,
        .hard_int_max = scaling::kBenchExpMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::bench_exp_percent>,
        .set_int = &SetCheatValue<&CheatSettings::bench_exp_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kBenchExpMinPercent, scaling::kBenchExpMaxPercent>,
    },
    {
        .id = "cheats.level_lock",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "level_lock",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Level Lock",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Per-character EXP lock bitmask (0 = none, 255 = all characters)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 255,
        .int_step = 1,
        .get_int = &GetCheatInt<&CheatSettings::level_lock>,
        .set_int = &SetCheatValue<&CheatSettings::level_lock>,
    },
    {
        .id = "cheats.learn_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "learn_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skill Learn Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed, fast pity)",
        .default_int = 0,
        .choices = kLearnRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::learn_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::learn_rate_mode>,
    },
    {
        .id = "cheats.learn_rate_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "learn_rate_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skill Learn Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fine multiplier for Examine skill learn odds (0% blocks learning, 100% default, "
                "up to 500%)",
        .default_int = scaling::kRatePercentDefault,
        .int_min = scaling::kRatePercentMin,
        .int_max = scaling::kLearnRatePercentUIMax,
        .int_step = scaling::kRatePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kRatePercentMin,
        .hard_int_max = scaling::kLearnRatePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::learn_rate_percent>,
        .set_int = &SetCheatValue<&CheatSettings::learn_rate_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kRatePercentMin, scaling::kLearnRatePercentMax>,
    },
    {
        .id = "cheats.steal_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "steal_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Steal Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Steal success (retail, pity per miss, 2x, 3x, guaranteed)",
        .default_int = 0,
        .choices = kStealRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::steal_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::steal_rate_mode>,
    },
    {
        .id = "cheats.steal_rate_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "steal_rate_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Steal Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fine multiplier for Steal and Pilfer odds (0% blocks, 100% default, up to "
                "500%)",
        .default_int = scaling::kRatePercentDefault,
        .int_min = scaling::kRatePercentMin,
        .int_max = scaling::kStealRatePercentUIMax,
        .int_step = scaling::kRatePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kRatePercentMin,
        .hard_int_max = scaling::kStealRatePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::steal_rate_percent>,
        .set_int = &SetCheatValue<&CheatSettings::steal_rate_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kRatePercentMin, scaling::kStealRatePercentMax>,
    },
    {
        .id = "cheats.escape_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "escape_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Escape Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Escape success (retail, 2x, guaranteed, smart pity outside boss battles)",
        .default_int = 0,
        .choices = kEscapeRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::escape_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::escape_rate_mode>,
    },
    {
        .id = "cheats.escape_rate_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "escape_rate_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Escape Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fine multiplier for flee odds (0% blocks escaping, 100% default, up to 500%)",
        .default_int = scaling::kRatePercentDefault,
        .int_min = scaling::kRatePercentMin,
        .int_max = scaling::kEscapeRatePercentUIMax,
        .int_step = scaling::kRatePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kRatePercentMin,
        .hard_int_max = scaling::kEscapeRatePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::escape_rate_percent>,
        .set_int = &SetCheatValue<&CheatSettings::escape_rate_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kRatePercentMin, scaling::kEscapeRatePercentMax>,
    },
    {
        .id = "cheats.master_penalty_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "master_penalty_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Master Penalties",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Negative master level-up modifiers (retail, half, none, or floor >= 1)",
        .default_int = 0,
        .choices = kMasterPenaltyChoices,
        .get_int = &GetCheatInt<&CheatSettings::master_penalty_mode>,
        .set_int = &SetCheatValue<&CheatSettings::master_penalty_mode>,
    },
    {
        .id = "cheats.master_level_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "master_level_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Master Lessons",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Levels needed per master lesson (retail, half, one, or faster -1)",
        .default_int = 0,
        .choices = kMasterLevelChoices,
        .get_int = &GetCheatInt<&CheatSettings::master_level_mode>,
        .set_int = &SetCheatValue<&CheatSettings::master_level_mode>,
    },
    {
        .id = "cheats.post_battle_recovery",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "post_battle_recovery",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Post-Battle Recovery",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "After a fight (all party members): cleanse, revive, revive + cleanse, or full restore",
        .default_int = runtime::kPostBattleRecoveryOff,
        .choices = kRecoveryChoices,
        .get_int = &GetCheatInt<&CheatSettings::post_battle_recovery>,
        .set_int = &SetCheatValue<&CheatSettings::post_battle_recovery>,
    },
    {
        .id = "cheats.battle_regen_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "battle_regen_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Combat Regeneration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Restores or drains a small amount of HP and AP for everyone each turn "
                "(negative drains, never fatal)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::battle_regen_percent>,
        .set_int = &SetCheatValue<&CheatSettings::battle_regen_percent>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "cheats.healing_int_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "healing_int_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Healing INT Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Makes healing stronger or weaker based on Intelligence for both party and "
                "enemies (0% is original)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::healing_int_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::healing_int_scaling>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "cheats.skill_pwr_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "skill_pwr_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Skill PWR/AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scales physical attacks, skills, and breath damage based on Power and Agility "
                "(0% is original)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::skill_pwr_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::skill_pwr_scaling>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "cheats.crit_agi_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "crit_agi_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Crit & Reprisal AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Adjusts critical hit and counter chance based on Agility for both sides "
                "(0% is original)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::crit_agi_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::crit_agi_scaling>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "cheats.turn_speed_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "turn_speed_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Turn Speed AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Changes how strongly Agility decides who acts first in battle "
                "(0% is original)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kCombatScalingHardMin,
        .hard_int_max = kCombatScalingHardMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::turn_speed_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::turn_speed_scaling>,
        .normalize_int = &ClampInt64Setting<kCombatScalingHardMin, kCombatScalingHardMax>,
    },
    {
        .id = "cheats.spell_crit_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "spell_crit_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Spell Crit Chance",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Base chance for offensive spells, dragon forms, breath, and INT drains to crit "
                "for 1.5x damage (0% off, 100% guaranteed)",
        .default_int = 0,
        .int_min = scaling::kSpellCritPercentMin,
        .int_max = scaling::kSpellCritUIMax,
        .int_step = scaling::kSpellCritStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kSpellCritPercentMin,
        .hard_int_max = scaling::kSpellCritPercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::spell_crit_percent>,
        .set_int = &SetCheatValue<&CheatSettings::spell_crit_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kSpellCritPercentMin, scaling::kSpellCritPercentMax>,
    },
    {
        .id = "cheats.difficulty_scaling_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "difficulty_scaling_mode",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Difficulty Scaling Mode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Choose Off, Dragon Trial (scales enemy levels with your party plus tier "
                "difficulty), or Area Level Scaling (matches enemies to your party)",
        .default_int = runtime::kDifficultyModeOff,
        .choices = kDifficultyScalingModeChoices,
        .get_int = &GetCheatInt<&CheatSettings::difficulty_scaling_mode>,
        .set_int = &SetDifficultyScalingMode,
    },
    {
        .id = "cheats.monster_level_scaling",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "monster_level_scaling",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Level Scaling (Area)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Matches regular area enemies near your party's level for steadier challenge "
                "with +10% EXP and Zenny",
        .default_int = runtime::kAreaScalingDefault,
        .choices = kAreaScalingChoices,
        .get_int = &GetCheatInt<&CheatSettings::monster_level_scaling>,
        .set_int = &SetMonsterLevelScaling,
    },
    {
        .id = "cheats.monster_level_offset",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "monster_level_offset",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Level Offset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Relative enemy level offset from party average (-50 to +50; editing switches "
                "preset to custom when scaling is active)",
        .default_int = runtime::kAreaScalingOffsetDefault,
        .int_min = scaling::kAreaScalingOffsetUIMin,
        .int_max = scaling::kAreaScalingOffsetUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kAreaScalingOffsetMin,
        .hard_int_max = runtime::kAreaScalingOffsetMax,
        .get_int = &GetCheatInt<&CheatSettings::monster_level_offset>,
        .set_int = &SetMonsterLevelOffset,
        .normalize_int =
            &ClampInt64Setting<runtime::kAreaScalingOffsetMin, runtime::kAreaScalingOffsetMax>,
    },
    {
        .id = "cheats.monster_level_target",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "monster_level_target",
        .menu_page = SettingPage::None,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Target Level",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fixed enemy target level (0 = use offset, 1-255 = force exact level; switches "
                "preset to custom when scaling is active)",
        .default_int = 0,
        .int_min = scaling::kAreaScalingTargetUIMin,
        .int_max = scaling::kAreaScalingTargetUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kAreaScalingTargetMin,
        .hard_int_max = runtime::kAreaScalingTargetMax,
        .get_int = &GetCheatInt<&CheatSettings::monster_level_target>,
        .set_int = &SetMonsterLevelTarget,
        .normalize_int =
            &ClampInt64Setting<runtime::kAreaScalingTargetMin, runtime::kAreaScalingTargetMax>,
    },
    {
        .id = "cheats.dragon_trial",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "dragon_trial",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Dragon Tier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Challenge and reward tier (0 Off, 1 to 20 Dragon Tier I through XX). Scales "
                "enemy levels, stats, packs, EXP, Zenny, and drop rates together. Adjust anytime "
                "outside battle, or let the Director adapt it.",
        .default_int = scaling::kWorldTierNeutral,
        .int_min = scaling::kWorldTierMin,
        .int_max = scaling::kWorldTierMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kWorldTierMin,
        .hard_int_max = scaling::kWorldTierMax,
        .get_int = &GetCheatInt<&CheatSettings::world_tier>,
        .set_int = &SetWorldTier,
        .normalize_int = &ClampInt64Setting<scaling::kWorldTierMin, scaling::kWorldTierMax>,
    },
    {
        .id = "cheats.dragon_trial_director",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "dragon_trial_director",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Dragon Trial Director",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Adapts Dragon Tier around your baseline as you play: rises on clean streaks, "
                "flawless boss wins, and long dungeon runs; eases at Camp or Inns, when HP/AP "
                "runs low, on chapter changes, and right away after a party wipe.",
        .default_int = runtime::kDirectorOff,
        .choices = kDragonTrialDirectorChoices,
        .get_int = &GetCheatInt<&CheatSettings::dragon_trial_director>,
        .set_int = &SetDragonTrialDirector,
    },
    {
        .id = "gameplay.enemy_action_tickets",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "enemy_action_tickets",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Enemy Action Tickets",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Coordinate oversized random enemy packs (>3 enemies) with Attack, AoE, Support, "
                "and Defend budgets so large battles stay tactical and readable. Never alters "
                "bosses, scripted fights, confused/charging foes, or small packs.",
        .default_int = runtime::kEnemyTicketModeAuto,
        .choices = kEnemyActionTicketChoices,
        .get_int = &GetCheatInt<&CheatSettings::enemy_action_tickets>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_action_tickets>,
    },
    {
        .id = "gameplay.enemy_ticket_attackers",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "enemy_ticket_attackers",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Max Enemy Attackers",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Maximum enemies granted offensive tickets per round when using Custom mode",
        .default_int = runtime::kEnemyTicketAttackersDefault,
        .int_min = runtime::kEnemyTicketAttackersMin,
        .int_max = runtime::kEnemyTicketAttackersMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kEnemyTicketAttackersMin,
        .hard_int_max = runtime::kEnemyTicketAttackersMax,
        .get_int = &GetCheatInt<&CheatSettings::enemy_ticket_attackers>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_ticket_attackers>,
        .normalize_int = &ClampInt64Setting<runtime::kEnemyTicketAttackersMin,
                                            runtime::kEnemyTicketAttackersMax>,
    },
    {
        .id = "gameplay.enemy_ticket_aoe",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "enemy_ticket_aoe",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Max Enemy AoE",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Maximum AoE offensive skills allowed per round when using Custom mode",
        .default_int = runtime::kEnemyTicketAoeDefault,
        .int_min = runtime::kEnemyTicketAoeMin,
        .int_max = runtime::kEnemyTicketAoeMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kEnemyTicketAoeMin,
        .hard_int_max = runtime::kEnemyTicketAoeMax,
        .get_int = &GetCheatInt<&CheatSettings::enemy_ticket_aoe>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_ticket_aoe>,
        .normalize_int =
            &ClampInt64Setting<runtime::kEnemyTicketAoeMin, runtime::kEnemyTicketAoeMax>,
    },
    {
        .id = "gameplay.enemy_ticket_support",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "enemy_ticket_support",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Max Enemy Support",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Maximum heal/buff/debuff support tickets per round when using Custom mode",
        .default_int = runtime::kEnemyTicketSupportDefault,
        .int_min = runtime::kEnemyTicketSupportMin,
        .int_max = runtime::kEnemyTicketSupportMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kEnemyTicketSupportMin,
        .hard_int_max = runtime::kEnemyTicketSupportMax,
        .get_int = &GetCheatInt<&CheatSettings::enemy_ticket_support>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_ticket_support>,
        .normalize_int =
            &ClampInt64Setting<runtime::kEnemyTicketSupportMin, runtime::kEnemyTicketSupportMax>,
    },
    {
        .id = "gameplay.enemy_ticket_defend",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "enemy_ticket_defend",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Max Enemy Defenders",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Maximum defend tickets per round when using Custom mode",
        .default_int = runtime::kEnemyTicketDefendDefault,
        .int_min = runtime::kEnemyTicketDefendMin,
        .int_max = runtime::kEnemyTicketDefendMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kEnemyTicketDefendMin,
        .hard_int_max = runtime::kEnemyTicketDefendMax,
        .get_int = &GetCheatInt<&CheatSettings::enemy_ticket_defend>,
        .set_int = &SetCheatValue<&CheatSettings::enemy_ticket_defend>,
        .normalize_int =
            &ClampInt64Setting<runtime::kEnemyTicketDefendMin, runtime::kEnemyTicketDefendMax>,
    },
    {
        .id = "gameplay.enemy_ticket_anti_dogpile",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "enemy_ticket_anti_dogpile",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Anti-Dogpile Targeting",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Spread single-target offensive enemy hits across living party members instead "
                "of random focus-fire dogpiles",
        .default_bool = true,
        .get_bool = &GetCheatBool<&CheatSettings::enemy_ticket_anti_dogpile>,
        .set_bool = &SetCheatBool<&CheatSettings::enemy_ticket_anti_dogpile>,
    },
    {
        .id = "gameplay.enemy_ticket_allow_examine",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "enemy_ticket_allow_examine",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Reserve Enemies Observe",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Let reserve enemies without tickets observe/examine instead of defending",
        .default_bool = true,
        .get_bool = &GetCheatBool<&CheatSettings::enemy_ticket_allow_examine>,
        .set_bool = &SetCheatBool<&CheatSettings::enemy_ticket_allow_examine>,
    },
    {
        .id = "cheats.field_step_regen",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "field_step_regen",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Field Step Regen",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "HP and AP regen/drain preset while walking (off, light 50%, medium 100%, strong "
                "200%, custom)",
        .default_int = runtime::kFieldStepRegenDefault,
        .choices = kStepRegenChoices,
        .get_int = &GetCheatInt<&CheatSettings::field_step_regen>,
        .set_int = &SetFieldStepRegen,
    },
    {
        .id = "cheats.field_step_regen_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "field_step_regen_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Field Step Regen Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Exact HP and AP regen/drain rate while walking (-200% drain to +300% "
                "regen; non-lethal HP floor 1, AP floor 0)",
        .default_int = runtime::kFieldStepRegenDefaultPercent,
        .int_min = scaling::kFieldStepRegenPercentUIMin,
        .int_max = scaling::kFieldStepRegenPercentUIMax,
        .int_step = 5,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::kFieldStepRegenPercentMin,
        .hard_int_max = runtime::kFieldStepRegenPercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::field_step_regen_percent>,
        .set_int = &SetFieldStepRegenPercent,
        .normalize_int = &ClampInt64Setting<runtime::kFieldStepRegenPercentMin,
                                            runtime::kFieldStepRegenPercentMax>,
    },
    {
        .id = "cheats.ap_cost_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "ap_cost_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Ability AP cost in percent of retail (0% to 300%, default 100%; 0% "
                "free, 255 AP cap)",
        .default_int = kApCostPercentDefault,
        .int_min = scaling::kApCostPercentUIMin,
        .int_max = scaling::kApCostPercentUIMax,
        .int_step = kApCostPercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kApCostPercentMin,
        .hard_int_max = kApCostPercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::ap_cost_percent>,
        .set_int = &SetCheatValue<&CheatSettings::ap_cost_percent>,
        .normalize_int = &ClampInt64Setting<kApCostPercentMin, kApCostPercentMax>,
    },
    {
        .id = "cheats.dragon_ap_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "dragon_ap_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Dragon AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Per-turn dragon form AP upkeep in percent of retail (0% to 300%, default "
                "100%; <=0% free, 255 AP cap)",
        .default_int = kApCostPercentDefault,
        .int_min = scaling::kApCostPercentUIMin,
        .int_max = scaling::kApCostPercentUIMax,
        .int_step = kApCostPercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = kApCostPercentMin,
        .hard_int_max = kApCostPercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::dragon_ap_percent>,
        .set_int = &SetCheatValue<&CheatSettings::dragon_ap_percent>,
        .normalize_int = &ClampInt64Setting<kApCostPercentMin, kApCostPercentMax>,
    },
    {
        .id = "cheats.shop_buy_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "shop_buy_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Shop Buy Price",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shop buying price multiplier (10% to 300%, default 100%)",
        .default_int = 100,
        .int_min = scaling::kShopPricePercentUIMin,
        .int_max = scaling::kShopPricePercentUIMax,
        .int_step = scaling::kShopPricePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kShopPricePercentMin,
        .hard_int_max = scaling::kShopPricePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_buy_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_buy_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kShopPricePercentMin, scaling::kShopPricePercentMax>,
    },
    {
        .id = "cheats.shop_sell_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "shop_sell_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Shop Sell Price",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Shop selling price multiplier (10% to 300%, default 100%)",
        .default_int = 100,
        .int_min = scaling::kShopPricePercentUIMin,
        .int_max = scaling::kShopPricePercentUIMax,
        .int_step = scaling::kShopPricePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kShopPricePercentMin,
        .hard_int_max = scaling::kShopPricePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_sell_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_sell_percent>,
        .normalize_int =
            &ClampInt64Setting<scaling::kShopPricePercentMin, scaling::kShopPricePercentMax>,
    },
    {
        .id = "qol.fairy_speed",
        .type = SettingType::IntRange,
        .section = "qol",
        .key = "fairy_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fairy Village Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fairy Village progression ticks per battle (1-10x; 1x is retail)",
        .default_int = 1,
        .int_min = scaling::kFairySpeedMin,
        .int_max = scaling::kFairySpeedUIMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = scaling::kFairySpeedMin,
        .hard_int_max = scaling::kFairySpeedMax,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fairy_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fairy_speed>,
        .normalize_int = &ClampInt64Setting<scaling::kFairySpeedMin, scaling::kFairySpeedMax>,
    },
    {
        .id = "cheats.fishing_tension_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "fishing_tension_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fishing Line",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Line tension before it snaps (retail, forgiving, relaxed, no snap)",
        .default_int = 0,
        .choices = kFishingTensionChoices,
        .get_int = &GetCheatInt<&CheatSettings::fishing_tension_mode>,
        .set_int = &SetCheatValue<&CheatSettings::fishing_tension_mode>,
    },
    {
        .id = "cheats.desert_water_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "desert_water_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Desert Water",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Water drain in the desert (retail, half, none)",
        .default_int = 0,
        .choices = kDesertWaterChoices,
        .get_int = &GetCheatInt<&CheatSettings::desert_water_mode>,
        .set_int = &SetCheatValue<&CheatSettings::desert_water_mode>,
    },
});

}

std::span<const SettingSpec> CheatsSettings() noexcept
{
    return kCheatsSettings;
}

}
