#include "api/runtime/gameplay.h"
#include "base/math.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"
#include "features/cheats/cheats.h"

#include <array>
#include <cstdint>
#include <span>
#include <utility>

namespace engine::settings_detail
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
    constexpr unsigned kSpeed2x = 2U;
    constexpr unsigned kSpeed3x = 3U;
    constexpr unsigned kSpeed4x = 4U;
    constexpr unsigned kSpeed8x = 8U;
    constexpr unsigned kSpeed16x = 16U;
    constexpr std::int64_t kSpeed4xMax = 6;
    constexpr std::int64_t kSpeed8xMax = 12;
    constexpr std::int64_t kSpeed16xMax = 24;
    if (value <= 0)
    {
        return static_cast<int>(kUncappedFastForwardSpeed);
    }
    if (std::cmp_less_equal(value, kSpeed2x))
    {
        return static_cast<int>(kSpeed2x);
    }
    if (std::cmp_equal(value, kSpeed3x))
    {
        return static_cast<int>(kSpeed3x);
    }
    if (value <= kSpeed4xMax)
    {
        return static_cast<int>(kSpeed4x);
    }
    if (value <= kSpeed8xMax)
    {
        return static_cast<int>(kSpeed8x);
    }
    if (value <= kSpeed16xMax)
    {
        return static_cast<int>(kSpeed16x);
    }
    return static_cast<int>(kMaxFastForwardSpeed);
}

int NormalizeCheatMult(std::int64_t raw)
{
    return static_cast<int>(
        core::Clamp<std::int64_t>(raw, kMinCheatMultiplier, kMaxCheatMultiplier));
}

int NormalizeLevelingSpeedValue(std::int64_t raw)
{
    return static_cast<int>(
        core::Clamp<std::int64_t>(raw, kLevelingSpeedMinPercent, kLevelingSpeedMaxPercent));
}

int NormalizeAreaScalingValue(std::int64_t raw)
{
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kAreaScalingMaxPercent));
}

constexpr int kEncounterRateMin = 0;
constexpr int kEncounterRateMax = 300;
constexpr int kEncounterRateStep = 10;
constexpr int kCombatScalingMin = 0;
constexpr int kCombatScalingMax = 200;
constexpr int kCombatScalingStep = 5;

int NormalizeEncounterRateValue(std::int64_t value)
{
    return static_cast<int>(core::Clamp<std::int64_t>(value, kEncounterRateMin, kEncounterRateMax));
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
constexpr std::array<ChoiceOption, 4> kStepRegenChoices = {{
    {"off", "Off", 0},
    {"light", "Light", 1},
    {"medium", "Medium", 2},
    {"strong", "Strong", 3},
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
        .help = "Fast-forward speed multiplier (2, 3, 4, 8, 16, 32, or 0 for uncapped)",
        .default_int = static_cast<int>(kDefaultFastForwardSpeed),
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
        .help = "Running speed while Fast Run is enabled (100%-200%, default 150%)",
        .default_int = machine::kFastRunSpeedDefaultPercent,
        .int_min = machine::kFastRunSpeedMinPercent,
        .int_max = machine::kFastRunSpeedMaxPercent,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::fast_run_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fast_run_speed>,
        .normalize_int =
            [](std::int64_t value)
        {
            return static_cast<int>(core::Clamp<std::int64_t>(
                value, machine::kFastRunSpeedMinPercent, machine::kFastRunSpeedMaxPercent));
        },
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
        .help =
            "Limit stored rewind history. Lowering the limit removes the oldest snapshots first.",
        .default_int = kDefaultRewindMemoryMb,
        .int_min = kMinRewindMemoryMb,
        .int_max = kMaxRewindMemoryMb,
        .int_step = 8,
        .unit = "MiB",
        .get_int = &GetIntField<&Settings::rewind_memory_mb>,
        .set_int = &SetIntField<&Settings::rewind_memory_mb>,
    },
    {
        .id = "cheats.exp_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "exp_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "EXP Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle experience point multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::exp_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::exp_multiplier>,
        .normalize_int = &NormalizeCheatMult,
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
        .help = "Multiplier applied to all EXP rewards (50%-300%, default 150%; 100% is retail)",
        .default_int = kLevelingSpeedDefaultPercent,
        .int_min = kLevelingSpeedMinPercent,
        .int_max = kLevelingSpeedMaxPercent,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::leveling_speed>,
        .set_int = &SetCheatValue<&CheatSettings::leveling_speed>,
        .normalize_int = &NormalizeLevelingSpeedValue,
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
        .help = "Battle zenny reward multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::zenny_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::zenny_multiplier>,
        .normalize_int = &NormalizeCheatMult,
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
        .help = "Battle item drop rate multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .normalize_int = &NormalizeCheatMult,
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
        .help = "Multiplier applied to received item quantities",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::item_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::item_multiplier>,
        .normalize_int = &NormalizeCheatMult,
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
        .help = "Multiplier applied to caught fish quantities (1x-10x)",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxFishMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fish_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::fish_multiplier>,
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
        .help = "Random battle frequency in percent of retail (0%-300%, default 100%; 0% off)",
        .default_int = 100,
        .int_min = kEncounterRateMin,
        .int_max = kEncounterRateMax,
        .int_step = kEncounterRateStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::encounter_rate>,
        .set_int = &SetCheatValue<&CheatSettings::encounter_rate>,
        .normalize_int = &NormalizeEncounterRateValue,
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
        .help = "Raise the 9999 battle damage limit to 32767 (via HOOK_CAP)",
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
        .help = "Scale player offensive magic damage more strongly with high Intelligence",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::magic_int_boost>,
        .set_bool = &SetCheatBool<&CheatSettings::magic_int_boost>,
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
        .help = "Share of battle EXP that benched party members earn",
        .default_int = 0,
        .int_min = 0,
        .int_max = 100,
        .int_step = 25,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::bench_exp_percent>,
        .set_int = &SetCheatValue<&CheatSettings::bench_exp_percent>,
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
        .help = "End-of-round HP/AP regeneration in combat (0%-200%, 0% off; HP scales with "
                "DEF, AP with INT, stops at full HP/AP, and Peco heals more)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 200,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::battle_regen_percent>,
        .set_int = &SetCheatValue<&CheatSettings::battle_regen_percent>,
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
        .help = "Modestly boost party HP healing with Intelligence (0%-200%, 0% off; capped at "
                "+150%)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::healing_int_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::healing_int_scaling>,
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
        .help = "Modestly boost non-magic party attacks with Power and Agility (0%-200%, 0% off; "
                "capped at +120%)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::skill_pwr_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::skill_pwr_scaling>,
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
        .help = "Add a modest Agility bonus to party critical and reprisal chance (0%-200%, 0% "
                "off; capped at +45)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::crit_agi_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::crit_agi_scaling>,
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
        .help = "Modestly boost party turn-order priority with Agility (0%-200%, 0% off; capped "
                "at +60%)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kCombatScalingMax,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::turn_speed_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::turn_speed_scaling>,
    },
    {
        .id = "cheats.monster_level_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "monster_level_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Monster Level Scaling (Area)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Scale enemy levels and base stats toward the party average in percent of the "
                "level gap (0%-200%, 0% off; 100% matches party level)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kAreaScalingMaxPercent,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::monster_level_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::monster_level_scaling>,
        .normalize_int = &NormalizeAreaScalingValue,
    },
    {
        .id = "cheats.area_exp_scaling",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "area_exp_scaling",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "XP Scaling (Area)",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Boost enemy EXP in outleveled areas by the squared party/native level ratio "
                "(0%-200%, 0% off; 100% full ratio)",
        .default_int = 0,
        .int_min = kCombatScalingMin,
        .int_max = kAreaScalingMaxPercent,
        .int_step = kCombatScalingStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::area_exp_scaling>,
        .set_int = &SetCheatValue<&CheatSettings::area_exp_scaling>,
        .normalize_int = &NormalizeAreaScalingValue,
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
        .help = "Recover HP and AP while walking on the field (light, medium, strong)",
        .default_int = 0,
        .choices = kStepRegenChoices,
        .get_int = &GetCheatInt<&CheatSettings::field_step_regen>,
        .set_int = &SetCheatValue<&CheatSettings::field_step_regen>,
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
        .help =
            "Ability AP cost in percent of retail (0%-200%, default 100%; 0% free, 200% double)",
        .default_int = kApCostPercentDefault,
        .int_min = kApCostPercentMin,
        .int_max = kApCostPercentMax,
        .int_step = kApCostPercentStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::ap_cost_percent>,
        .set_int = &SetCheatValue<&CheatSettings::ap_cost_percent>,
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
        .help = "Dragon transformation AP cost in percent of retail (0%-200%, default 100%; 0% "
                "free, 200% double)",
        .default_int = kApCostPercentDefault,
        .int_min = kApCostPercentMin,
        .int_max = kApCostPercentMax,
        .int_step = kApCostPercentStep,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::dragon_ap_percent>,
        .set_int = &SetCheatValue<&CheatSettings::dragon_ap_percent>,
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
        .help = "Shop buying price multiplier (25%-300%, default 100%; cheaper or pricier)",
        .default_int = 100,
        .int_min = 25,
        .int_max = 300,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_buy_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_buy_percent>,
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
        .help = "Shop selling price multiplier (25%-300%, default 100%; lower or higher)",
        .default_int = 100,
        .int_min = 25,
        .int_max = 300,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetCheatInt<&CheatSettings::shop_sell_percent>,
        .set_int = &SetCheatValue<&CheatSettings::shop_sell_percent>,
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
        .help = "Fairy Village progression ticks per battle (1x is retail, up to 5x)",
        .default_int = 1,
        .int_min = 1,
        .int_max = 5,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::fairy_speed>,
        .set_int = &SetCheatValue<&CheatSettings::fairy_speed>,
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
