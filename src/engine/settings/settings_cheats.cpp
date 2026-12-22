#include "api/runtime/gameplay.h"
#include "api/runtime/scaling_math.h"
#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"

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
    s.cheats.*Field = ClampCheatMultiplier(v);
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
        core::Clamp<std::int64_t>(value, kMinFastForwardSpeed, kMaxFastForwardSpeed));
}

template <int Min, int Max> int ClampInt64Setting(std::int64_t raw) noexcept
{
    return static_cast<int>(core::Clamp<std::int64_t>(raw, Min, Max));
}

constexpr int kCombatScalingMin = runtime::detail::kCombatScalingUiMinPercent;
constexpr int kCombatScalingMax = runtime::detail::kCombatScalingUiMaxPercent;
constexpr int kCombatScalingHardMin = runtime::detail::kCombatScalingMinPercent;
constexpr int kCombatScalingHardMax = runtime::detail::kCombatScalingMaxPercent;
constexpr int kCombatScalingStep = runtime::detail::kCombatScalingStepPercent;

void SetMonsterLevelScaling(Settings& s, int v)
{
    s.cheats.monster_level_scaling =
        core::Clamp(v, runtime::kAreaScalingOff, runtime::kAreaScalingCustom);
    bool is_preset = false;
    const int offset = runtime::detail::AreaPresetOffset(s.cheats.monster_level_scaling, is_preset);
    if (is_preset)
    {
        s.cheats.monster_level_offset = offset;
        s.cheats.monster_level_target = 0;
    }
}

void SetMonsterLevelOffset(Settings& s, int v)
{
    const int clamped =
        core::Clamp(v, runtime::kAreaScalingOffsetMin, runtime::kAreaScalingOffsetMax);
    s.cheats.monster_level_offset = clamped;
    if (s.cheats.monster_level_scaling != runtime::kAreaScalingOff)
    {
        bool is_preset = false;
        const int preset_offset =
            runtime::detail::AreaPresetOffset(s.cheats.monster_level_scaling, is_preset);
        if (!is_preset || s.cheats.monster_level_target > 0 || clamped != preset_offset)
        {
            s.cheats.monster_level_scaling = runtime::kAreaScalingCustom;
        }
    }
}

void SetMonsterLevelTarget(Settings& s, int v)
{
    const int clamped =
        core::Clamp(v, runtime::kAreaScalingTargetMin, runtime::kAreaScalingTargetMax);
    s.cheats.monster_level_target = clamped;
    if (clamped > 0 && s.cheats.monster_level_scaling != runtime::kAreaScalingOff)
    {
        s.cheats.monster_level_scaling = runtime::kAreaScalingCustom;
    }
}

void SetFieldStepRegen(Settings& s, int v)
{
    const int clamped = core::Clamp(v, runtime::kFieldStepRegenOff, runtime::kFieldStepRegenCustom);
    s.cheats.field_step_regen = clamped;
    bool matched = false;
    const int preset_percent = runtime::detail::FieldRegenPresetPercent(clamped, matched);
    if (matched)
    {
        s.cheats.field_step_regen_percent = preset_percent;
    }
}

void SetFieldStepRegenPercent(Settings& s, int v)
{
    const int clamped =
        core::Clamp(v, runtime::kFieldStepRegenPercentMin, runtime::kFieldStepRegenPercentMax);
    s.cheats.field_step_regen_percent = clamped;
    s.cheats.field_step_regen = runtime::detail::FieldRegenModeForPercent(clamped);
}

constexpr std::array<ChoiceOption, 4> kLearnRateChoices = {{
    {"retail", "Retail", 0},
    {"smooth", "Smooth", 1},
    {"double", "2x", 2},
    {"guaranteed", "Guaranteed", 3},
}};
constexpr std::array<ChoiceOption, 5> kStealRateChoices = {{
    {"retail", "Retail", 0},
    {"pity", "Pity", 1},
    {"double", "2x", 2},
    {"triple", "3x", 3},
    {"guaranteed", "Guaranteed", 4},
}};
constexpr std::array<ChoiceOption, 3> kEscapeRateChoices = {{
    {"retail", "Retail", 0},
    {"double", "2x", 1},
    {"guaranteed", "Guaranteed", 2},
}};
constexpr std::array<ChoiceOption, 3> kMasterPenaltyChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"none", "None", 2},
}};
constexpr std::array<ChoiceOption, 3> kMasterLevelChoices = {{
    {"retail", "Retail", 0},
    {"half", "Half", 1},
    {"one", "1 Level", 2},
}};
constexpr std::array<ChoiceOption, 4> kRecoveryChoices = {{
    {"off", "Off", 0},
    {"cleanse", "Cleanse", 1},
    {"revive", "Revive 1 HP", 2},
    {"full", "Full Heal", 3},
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
        .help = "Field walking and running speed (10%-1000%, default 150%; exact harmonic cadence)",
        .default_int = runtime::kFastRunSpeedDefaultPercent,
        .int_min = runtime::detail::kFastRunSpeedUiMinPercent,
        .int_max = runtime::detail::kFastRunSpeedUiMaxPercent,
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
        .menu_tier = SettingTier::Advanced,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Rewind Memory",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Limit stored rewind history (0-4096 MiB). Lowering removes oldest snapshots "
                "first.",
        .default_int = kDefaultRewindMemoryMb,
        .int_min = kMinRewindMemoryUiMb,
        .int_max = kMaxRewindMemoryUiMb,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Leveling Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Global EXP multiplier for all rewards (-10000% to +10000%, default 150%; <=0% = "
                "none, 100% is retail)",
        .default_int = kLevelingSpeedDefaultPercent,
        .int_min = runtime::detail::kLevelingSpeedUiMinPercent,
        .int_max = runtime::detail::kLevelingSpeedUiMaxPercent,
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
        .help = "Battle zenny reward multiplier (-1000 to +1000x; <=0 = none)",
        .default_int = 1,
        .int_min = runtime::detail::kCheatMultiplierUiMin,
        .int_max = runtime::detail::kCheatMultiplierUiMax,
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
        .help = "Battle item drop rate multiplier (-1000 to +1000x; <=0 = none)",
        .default_int = 1,
        .int_min = runtime::detail::kCheatMultiplierUiMin,
        .int_max = runtime::detail::kCheatMultiplierUiMax,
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
        .help = "Multiplier applied to received item quantities (-1000 to +1000x; <=0 = none)",
        .default_int = 1,
        .int_min = runtime::detail::kCheatMultiplierUiMin,
        .int_max = runtime::detail::kCheatMultiplierUiMax,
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
        .help = "Multiplier applied to caught fish quantities (-1000 to +1000x; <=0 = none, 99 "
                "stack)",
        .default_int = 1,
        .int_min = runtime::detail::kFishMultiplierUiMin,
        .int_max = runtime::detail::kFishMultiplierUiMax,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Encounter Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Random battle frequency in percent of retail (-10000% to +10000%, default 100%; "
                "<=0% off)",
        .default_int = 100,
        .int_min = runtime::detail::kEncounterRateUiMinPercent,
        .int_max = runtime::detail::kEncounterRateUiMaxPercent,
        .int_step = runtime::detail::kEncounterRateStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::detail::kEncounterRateMinPercent,
        .hard_int_max = runtime::detail::kEncounterRateMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::encounter_rate>,
        .set_int = &SetCheatValue<&CheatSettings::encounter_rate>,
        .normalize_int = &ClampInt64Setting<runtime::detail::kEncounterRateMinPercent,
                                            runtime::detail::kEncounterRateMaxPercent>,
    },
    {
        .id = "cheats.uncapped_damage",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "uncapped_damage",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Uncapped Damage (32767)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Raise damage (9999 -> 32767), battle stat (999 -> 32767), and enemy level "
                "(999 -> 9999) limits via HOOK_CAP",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::uncapped_damage>,
        .set_bool = &SetCheatBool<&CheatSettings::uncapped_damage>,
    },
    {
        .id = "cheats.magic_int_boost",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "magic_int_boost",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Magic INT Scaling Boost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale offensive magic and dragon damage for party and enemies with soft-capped "
                "Intelligence (preset toggle; use Magic INT Scaling for -5000% to +5000%)",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::magic_int_boost>,
        .set_bool = &SetCheatBool<&CheatSettings::magic_int_boost>,
    },
    {
        .id = "cheats.magic_int_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "magic_int_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Magic INT Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale offensive magic and dragon damage for party and enemies with soft-capped "
                "Intelligence (-5000% to +5000%, 0% follows toggle; uncapped curve, party "
                "+10% edge)",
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
        .id = "cheats.bench_exp_percent",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "bench_exp_percent",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Bench EXP",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Share of battle EXP that benched party members earn (-10000% to +10000%)",
        .default_int = 0,
        .int_min = runtime::detail::kBenchExpUiMinPercent,
        .int_max = runtime::detail::kBenchExpUiMaxPercent,
        .int_step = runtime::detail::kBenchExpStepPercent,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::detail::kBenchExpMinPercent,
        .hard_int_max = runtime::detail::kBenchExpMaxPercent,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::bench_exp_percent>,
        .set_int = &SetCheatValue<&CheatSettings::bench_exp_percent>,
        .normalize_int = &ClampInt64Setting<runtime::detail::kBenchExpMinPercent,
                                            runtime::detail::kBenchExpMaxPercent>,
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
        .help = "Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed)",
        .default_int = 0,
        .choices = kLearnRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::learn_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::learn_rate_mode>,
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
        .id = "cheats.escape_rate_mode",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "escape_rate_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Escape Rate",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Escape success (retail, 2x, guaranteed outside boss battles)",
        .default_int = 0,
        .choices = kEscapeRateChoices,
        .get_int = &GetCheatInt<&CheatSettings::escape_rate_mode>,
        .set_int = &SetCheatValue<&CheatSettings::escape_rate_mode>,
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
        .help = "Negative master level-up modifiers (retail, half, none)",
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
        .help = "Levels needed per master lesson (retail, half, one)",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Post-Battle Recovery",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "After a win: cleanse survivors, also revive at 1 HP, or restore full HP and AP",
        .default_int = 0,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Combat Regeneration",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "End-of-round HP/AP regen or drain for party and enemies (-5000% to +5000%, "
                "0% off; HP 2% + soft-capped DEF, AP 1.5% + soft-capped INT, non-lethal drain, "
                "party +10% edge, Peco extra +10%)",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Healing INT Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale HP healing (and Heal vs undead) for party and enemies with soft-capped "
                "Intelligence (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Skill PWR/AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale physical attacks, skills and breath for party and enemies with soft-capped "
                "Power+Agility/2 (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Crit & Reprisal AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Adjust critical and reprisal chance with soft-capped Agility for party and "
                "enemies (-5000% to +5000%, 0% off; clamped 0-100%, party +10% edge)",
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
        .menu_tier = SettingTier::Advanced,
        .label = "Turn Speed AGI Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale turn-order priority for party and enemies with soft-capped Agility "
                "(-5000% to +5000%, 0% off; s16 max 32767, party +10% edge)",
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
        .id = "cheats.monster_level_scaling",
        .type = SettingType::Choice,
        .section = "cheats",
        .key = "monster_level_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Level Scaling (Area)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale area enemies up or down to a party-level band or custom offset/target "
                "(off, under -2, close -1, equal, over +2, hard +4, custom); +10% EXP/Zenny",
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
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Level Offset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Relative enemy level offset from party average (-9999 to +9999; editing "
                "switches preset to custom when scaling is active)",
        .default_int = runtime::kAreaScalingOffsetDefault,
        .int_min = runtime::detail::kAreaScalingOffsetUiMin,
        .int_max = runtime::detail::kAreaScalingOffsetUiMax,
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
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Target Level",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fixed enemy target level (0 = use offset, 1-9999 = force exact level; switches "
                "preset to custom when scaling is active)",
        .default_int = 0,
        .int_min = runtime::detail::kAreaScalingTargetUiMin,
        .int_max = runtime::detail::kAreaScalingTargetUiMax,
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
        .default_int = 0,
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
        .help = "Exact HP and AP regen/drain rate while walking (-5000% drain to +5000% "
                "regen; non-lethal HP floor 1, AP floor 0)",
        .default_int = 0,
        .int_min = runtime::detail::kFieldStepRegenPercentUiMin,
        .int_max = runtime::detail::kFieldStepRegenPercentUiMax,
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
        .menu_tier = SettingTier::Advanced,
        .label = "AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Ability AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% "
                "free, 255 AP cap)",
        .default_int = kApCostPercentDefault,
        .int_min = runtime::detail::kApCostPercentUiMin,
        .int_max = runtime::detail::kApCostPercentUiMax,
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
        .menu_tier = SettingTier::Advanced,
        .label = "Dragon AP Cost",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Dragon transformation AP cost in percent of retail (-10000% to +10000%, default "
                "100%; <=0% free, 255 AP cap)",
        .default_int = kApCostPercentDefault,
        .int_min = runtime::detail::kApCostPercentUiMin,
        .int_max = runtime::detail::kApCostPercentUiMax,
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
        .help = "Shop buying price multiplier (-10000% to +10000%, default 100%; <=0% = free)",
        .default_int = 100,
        .int_min = runtime::detail::kShopPricePercentUiMin,
        .int_max = runtime::detail::kShopPricePercentUiMax,
        .int_step = runtime::detail::kShopPricePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::detail::kShopPricePercentMin,
        .hard_int_max = runtime::detail::kShopPricePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_buy_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_buy_percent>,
        .normalize_int = &ClampInt64Setting<runtime::detail::kShopPricePercentMin,
                                            runtime::detail::kShopPricePercentMax>,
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
        .help = "Shop selling price multiplier (-10000% to +10000%, default 100%; <=0% = 0 sell)",
        .default_int = 100,
        .int_min = runtime::detail::kShopPricePercentUiMin,
        .int_max = runtime::detail::kShopPricePercentUiMax,
        .int_step = runtime::detail::kShopPricePercentStep,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::detail::kShopPricePercentMin,
        .hard_int_max = runtime::detail::kShopPricePercentMax,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_sell_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_sell_percent>,
        .normalize_int = &ClampInt64Setting<runtime::detail::kShopPricePercentMin,
                                            runtime::detail::kShopPricePercentMax>,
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
        .help = "Fairy Village progression ticks per battle (0-1000x; 0 = off, 1x is retail)",
        .default_int = 1,
        .int_min = runtime::detail::kFairySpeedMin,
        .int_max = runtime::detail::kFairySpeedUiMax,
        .int_step = 1,
        .has_hard_int_bounds = true,
        .hard_int_min = runtime::detail::kFairySpeedMin,
        .hard_int_max = runtime::detail::kFairySpeedMax,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fairy_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fairy_speed>,
        .normalize_int =
            &ClampInt64Setting<runtime::detail::kFairySpeedMin, runtime::detail::kFairySpeedMax>,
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
