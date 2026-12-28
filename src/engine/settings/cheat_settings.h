#pragma once

#include "sdk/runtime/gameplay.h"

#include <cstdint>

namespace runtime
{

inline constexpr int kMinCheatMultiplier = scaling::kMinCheatMultiplier;
inline constexpr int kMaxCheatMultiplier = scaling::kMaxCheatMultiplier;
inline constexpr int kMaxFishMultiplier = scaling::kMaxFishMultiplier;
inline constexpr int kApCostPercentMin = scaling::kApCostPercentMin;
inline constexpr int kApCostPercentMax = scaling::kApCostPercentMax;
inline constexpr int kApCostPercentDefault = scaling::kApCostPercentDefault;
inline constexpr int kApCostPercentStep = scaling::kApCostPercentStep;
inline constexpr int kLevelingSpeedMinPercent = scaling::kLevelingSpeedMinPercent;
inline constexpr int kLevelingSpeedMaxPercent = scaling::kLevelingSpeedMaxPercent;
inline constexpr int kLevelingSpeedStepPercent = scaling::kLevelingSpeedStepPercent;
inline constexpr int kLevelingSpeedNeutralPercent = scaling::kLevelingSpeedNeutralPercent;
inline constexpr int kLevelingSpeedDefaultPercent = scaling::kLevelingSpeedDefaultPercent;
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
    int learn_rate_percent = scaling::kRatePercentDefault;
    int steal_rate_percent = scaling::kRatePercentDefault;
    int escape_rate_percent = scaling::kRatePercentDefault;
    int scaling_curve = 0;
    int enemy_pack_scaling = scaling::kEnemyPackDefault;
    int boss_scaling_mode = scaling::kBossScalingNative;
    int max_level = scaling::kMaxLevelRetail;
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
    int world_tier = scaling::kWorldTierNeutral;
    int dragon_trial_director = runtime::kDirectorOff;
    int enemy_action_tickets = runtime::kEnemyTicketModeAuto;
    int enemy_ticket_attackers = runtime::kEnemyTicketAttackersDefault;
    int enemy_ticket_aoe = runtime::kEnemyTicketAoeDefault;
    int enemy_ticket_support = runtime::kEnemyTicketSupportDefault;
    int enemy_ticket_defend = runtime::kEnemyTicketDefendDefault;
    bool enemy_ticket_anti_dogpile = true;
    bool enemy_ticket_allow_examine = true;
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
