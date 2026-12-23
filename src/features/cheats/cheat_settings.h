#pragma once

#include "api/runtime/gameplay.h"

#include <cstdint>

namespace runtime
{

inline constexpr int kMinCheatMultiplier = runtime::detail::kMinCheatMultiplier;
inline constexpr int kMaxCheatMultiplier = runtime::detail::kMaxCheatMultiplier;
inline constexpr int kMaxFishMultiplier = runtime::detail::kMaxFishMultiplier;
inline constexpr int kApCostPercentMin = runtime::detail::kApCostPercentMin;
inline constexpr int kApCostPercentMax = runtime::detail::kApCostPercentMax;
inline constexpr int kApCostPercentDefault = runtime::detail::kApCostPercentDefault;
inline constexpr int kApCostPercentStep = runtime::detail::kApCostPercentStep;
inline constexpr int kLevelingSpeedMinPercent = runtime::detail::kLevelingSpeedMinPercent;
inline constexpr int kLevelingSpeedMaxPercent = runtime::detail::kLevelingSpeedMaxPercent;
inline constexpr int kLevelingSpeedStepPercent = runtime::detail::kLevelingSpeedStepPercent;
inline constexpr int kLevelingSpeedNeutralPercent = runtime::detail::kLevelingSpeedNeutralPercent;
inline constexpr int kLevelingSpeedDefaultPercent = runtime::detail::kLevelingSpeedDefaultPercent;
inline constexpr std::uint32_t kTurboConfirmDelayFrames = 12U;

struct CheatSettings
{
    bool no_random_encounters = false;
    bool fast_run = false;
    int fast_run_speed = runtime::kFastRunSpeedDefaultPercent;
    int leveling_speed = kLevelingSpeedDefaultPercent;
    int zenny_multiplier = 1;
    int drop_rate_multiplier = 1;
    int item_multiplier = 1;
    int fish_multiplier = 1;
    int encounter_rate = 100;
    int bench_exp_percent = 0;
    int learn_rate_mode = 0;
    int steal_rate_mode = 0;
    int escape_rate_mode = 0;
    int learn_rate_percent = runtime::detail::kRatePercentDefault;
    int steal_rate_percent = runtime::detail::kRatePercentDefault;
    int escape_rate_percent = runtime::detail::kRatePercentDefault;
    int scaling_curve = 0;
    bool overdrive_scaling = false;
    int enemy_pack_scaling = runtime::detail::kEnemyPackDefault;
    int boss_scaling_mode = runtime::detail::kBossScalingNative;
    int max_level = runtime::detail::kMaxLevelRetail;
    int master_penalty_mode = 0;
    int master_level_mode = 0;
    int post_battle_recovery = runtime::kPostBattleRecoveryOff;
    int battle_regen_percent = 0;
    int magic_int_scaling = 0;
    int healing_int_scaling = 0;
    int skill_pwr_scaling = 0;
    int crit_agi_scaling = 0;
    int turn_speed_scaling = 0;
    int spell_crit_percent = 0;
    int difficulty_scaling_mode = runtime::kDifficultyModeOff;
    int monster_level_scaling = runtime::kAreaScalingDefault;
    int monster_level_offset = runtime::kAreaScalingOffsetDefault;
    int monster_level_target = 0;
    int world_tier = runtime::detail::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int field_step_regen = runtime::kFieldStepRegenDefault;
    int field_step_regen_percent = runtime::kFieldStepRegenDefaultPercent;
    int ap_cost_percent = 100;
    int dragon_ap_percent = 100;
    int shop_buy_percent = 100;
    int shop_sell_percent = 100;
    int fairy_speed = 1;
    int fishing_tension_mode = 0;
    int desert_water_mode = 0;
    bool always_run = false;
    bool always_sort = false;
    bool second_wind = false;
    bool shared_training = false;
    bool keep_fishing_lure = false;
    bool master_learn_all = false;
    bool free_skill_notes = false;
    bool uncapped_damage = false;
    bool desert_compass = false;
    bool debug_noclip = false;
    int party_change_anywhere = runtime::kPartyChangeOff;
    int level_lock = 0;

    [[nodiscard]] constexpr bool operator==(const CheatSettings&) const noexcept = default;
};

} // namespace runtime
