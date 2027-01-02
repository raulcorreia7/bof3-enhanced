#pragma once

#include "engine/scaling/plan.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace scaling
{
// Tiered enemy scaling exponents (DEF < PWR at every tier) shared across stats and abilities.
struct EnemyTierExponents
{
    double hp = 0.0;
    double ap = 0.0;
    double power = 0.0;
    double defense = 0.0;
    double agility = 0.0;
    double intelligence = 0.0;
    double ability = 0.0;

    [[nodiscard]] constexpr bool operator==(const EnemyTierExponents&) const noexcept = default;
};

inline constexpr std::array<EnemyTierExponents, 5> kEnemyTierExponents = {{
    {.hp = 1.08,
     .ap = 0.80,
     .power = 0.86,
     .defense = 0.74,
     .agility = 0.50,
     .intelligence = 0.80,
     .ability = 0.40}, // Normal
    {}, // ScriptedEvent
    {.hp = 1.12,
     .ap = 0.84,
     .power = 0.88,
     .defense = 0.76,
     .agility = 0.52,
     .intelligence = 0.83,
     .ability = 0.44}, // MiniBoss
    {.hp = 1.16,
     .ap = 0.86,
     .power = 0.90,
     .defense = 0.78,
     .agility = 0.54,
     .intelligence = 0.85,
     .ability = 0.47}, // MajorBoss
    {.hp = 1.20,
     .ap = 0.88,
     .power = 0.92,
     .defense = 0.80,
     .agility = 0.56,
     .intelligence = 0.87,
     .ability = 0.50}, // SuperBoss
}};

[[nodiscard]] constexpr EnemyTierExponents GetEnemyTierExponents(EnemyEncounterTier tier) noexcept
{
    const auto idx = static_cast<std::size_t>(tier);
    return idx < kEnemyTierExponents.size() ? kEnemyTierExponents[idx] : kEnemyTierExponents[0];
}

[[nodiscard]] constexpr EnemyEncounterTier EffectiveEnemyTierForScaling(EnemyEncounterTier tier,
                                                                        bool is_boss_fallback,
                                                                        int boss_scaling_mode,
                                                                        bool& skip_level) noexcept
{
    skip_level = false;
    if (tier == EnemyEncounterTier::ScriptedEvent)
    {
        skip_level = true;
        return EnemyEncounterTier::ScriptedEvent;
    }
    const EnemyEncounterTier resolved = (tier == EnemyEncounterTier::Normal && is_boss_fallback)
                                            ? EnemyEncounterTier::MajorBoss
                                            : tier;
    if (!IsBossEncounterTier(resolved))
    {
        return EnemyEncounterTier::Normal;
    }
    const int mode = std::clamp(boss_scaling_mode, kBossScalingNative, kMaxBossScalingMode);
    if (mode == kBossScalingNative)
    {
        skip_level = true;
        return resolved;
    }
    if (mode == kBossScalingMatched)
    {
        return EnemyEncounterTier::Normal;
    }
    return resolved;
}

struct ScaleCurveProfile
{
    double stat_tail_k = 0.0;
    double skill_cap_pct = kSkillPwrMaxBonusPct;
    double magic_cap_pct = kMagicIntMaxBonusPct;
    double heal_cap_pct = kHealIntMaxBonusPct;
    double breath_cap_pct = kBreathHpMaxBonusPct;
    double crit_cap_pct = kCritAgiMaxBonusPct;
    std::int32_t spell_crit_bonus_pct = kDefaultSpellCritBonusPct;
    std::int32_t comeback_peak_pct = kDefaultComebackPeakPct;
    std::int32_t party_edge_pct = kDefaultPartyEdgePct;
    std::int64_t opposed_min_pct = kOpposedMinPct;
    std::int64_t opposed_max_pct = kOpposedMaxPct;
    double boss_pressure_mult = 1.00;
    double post_table_exp = kDefaultPostTableExp;
    std::int32_t player_growth_pct = kPercent;
    double enemy_stat_mult = 1.00;
    double enemy_reward_mult = 1.00;
    double item_effect_mult = 1.00;
    double weapon_effect_mult = 1.00;
    double buff_max_bonus_pct = kDefaultBuffMaxBonusPct;
    double debuff_ratio_scale = kDefaultDebuffRatioScale;
    std::int32_t hit_evade_bias_pct = 0;
    std::int32_t status_hit_bias_pct = 0;
    double stat_leverage_mult = 1.00;
    double regen_mult = 1.00;
    std::int32_t percent_hp_bonus_pct = 0;
    // Extended all-domain levers (Classic strictly neutral: 1.00 / 0 / kSpellCritDamagePercent).
    double enemy_hp_mult = 1.00;
    double enemy_def_mult = 1.00;
    double turn_speed_cap_pct = kTurnSpeedMaxBonusPct;
    std::int32_t reprisal_bias_pct = 0;
    std::int64_t spell_crit_dmg_pct = kSpellCritDamagePercent;
    double mechanics_rate_mult = 1.00;
    double ap_cost_mult = 1.00;
    double dragon_ap_mult = 1.00;
    std::int32_t formation_synergy_pct = 0;
    double weakness_mult = 1.00;
    std::int32_t resistance_pen_pct = 0;
    std::int32_t status_resist_shift_pct = 0;

    [[nodiscard]] constexpr bool operator==(const ScaleCurveProfile&) const noexcept = default;
};

inline constexpr std::array<ScaleCurveProfile, 5> kScaleCurveProfiles = {{
    // Off / Classic: retail-faithful anchored power-law (all extended levers neutral)
    {
        .stat_tail_k = 0.0,
        .skill_cap_pct = 28.0,
        .magic_cap_pct = 26.0,
        .heal_cap_pct = 30.0,
        .breath_cap_pct = 28.0,
        .crit_cap_pct = 6.0,
        .spell_crit_bonus_pct = 0,
        .comeback_peak_pct = 0,
        .party_edge_pct = 4,
        .opposed_min_pct = 85,
        .opposed_max_pct = 118,
        .boss_pressure_mult = 1.00,
        .post_table_exp = 1.00,
        .player_growth_pct = 100,
        .enemy_stat_mult = 1.00,
        .enemy_reward_mult = 1.00,
        .item_effect_mult = 1.00,
        .weapon_effect_mult = 1.00,
        .buff_max_bonus_pct = 20.0,
        .debuff_ratio_scale = 0.20,
        .hit_evade_bias_pct = 0,
        .status_hit_bias_pct = 0,
        .stat_leverage_mult = 0.90,
        .regen_mult = 1.00,
        .percent_hp_bonus_pct = 0,
        .enemy_hp_mult = 1.00,
        .enemy_def_mult = 1.00,
        .turn_speed_cap_pct = kTurnSpeedMaxBonusPct,
        .reprisal_bias_pct = 0,
        .spell_crit_dmg_pct = 150,
        .mechanics_rate_mult = 1.00,
        .ap_cost_mult = 1.00,
        .dragon_ap_mult = 1.00,
        .formation_synergy_pct = 0,
        .weakness_mult = 1.00,
        .resistance_pen_pct = 0,
        .status_resist_shift_pct = 0,
    },
    // Balanced: smooth flat-HTK modern balance with physical edge and crisp enemy bite
    {
        .stat_tail_k = 0.50,
        .skill_cap_pct = 36.0,
        .magic_cap_pct = 23.0,
        .heal_cap_pct = 38.0,
        .breath_cap_pct = 30.0,
        .crit_cap_pct = 9.5,
        .spell_crit_bonus_pct = 1,
        .comeback_peak_pct = 16,
        .party_edge_pct = 6,
        .opposed_min_pct = 84,
        .opposed_max_pct = 118,
        .boss_pressure_mult = 1.02,
        .post_table_exp = 1.12,
        .player_growth_pct = 102,
        .enemy_stat_mult = 1.02,
        .enemy_reward_mult = 1.00,
        .item_effect_mult = 1.06,
        .weapon_effect_mult = 1.12,
        .buff_max_bonus_pct = 40.0,
        .debuff_ratio_scale = 0.35,
        .hit_evade_bias_pct = 0,
        .status_hit_bias_pct = 0,
        .stat_leverage_mult = 1.00,
        .regen_mult = 1.06,
        .percent_hp_bonus_pct = 6,
        .enemy_hp_mult = 1.10,
        .enemy_def_mult = 1.02,
        .turn_speed_cap_pct = 20.0,
        .reprisal_bias_pct = 2,
        .spell_crit_dmg_pct = 145,
        .mechanics_rate_mult = 1.04,
        .ap_cost_mult = 1.00,
        .dragon_ap_mult = 1.00,
        .formation_synergy_pct = 4,
        .weakness_mult = 1.20,
        .resistance_pen_pct = 8,
        .status_resist_shift_pct = 0,
    },
    // Dynamic: lively adaptive pacing with punchy physical/enemy stakes
    {
        .stat_tail_k = 0.65,
        .skill_cap_pct = 48.0,
        .magic_cap_pct = 30.0,
        .heal_cap_pct = 42.0,
        .breath_cap_pct = 36.0,
        .crit_cap_pct = 11.0,
        .spell_crit_bonus_pct = 1,
        .comeback_peak_pct = 20,
        .party_edge_pct = 10,
        .opposed_min_pct = 80,
        .opposed_max_pct = 125,
        .boss_pressure_mult = 1.03,
        .post_table_exp = 1.10,
        .player_growth_pct = 109,
        .enemy_stat_mult = 1.03,
        .enemy_reward_mult = 1.06,
        .item_effect_mult = 1.10,
        .weapon_effect_mult = 1.18,
        .buff_max_bonus_pct = 50.0,
        .debuff_ratio_scale = 0.42,
        .hit_evade_bias_pct = 2,
        .status_hit_bias_pct = 3,
        .stat_leverage_mult = 1.06,
        .regen_mult = 1.10,
        .percent_hp_bonus_pct = 8,
        .enemy_hp_mult = 0.94,
        .enemy_def_mult = 1.00,
        .turn_speed_cap_pct = 24.0,
        .reprisal_bias_pct = 4,
        .spell_crit_dmg_pct = 150,
        .mechanics_rate_mult = 1.06,
        .ap_cost_mult = 0.95,
        .dragon_ap_mult = 0.94,
        .formation_synergy_pct = 5,
        .weakness_mult = 1.26,
        .resistance_pen_pct = 10,
        .status_resist_shift_pct = 2,
    },
    // Challenge: difficult tactical high-stakes curve
    {
        .stat_tail_k = 0.68,
        .skill_cap_pct = 52.0,
        .magic_cap_pct = 32.0,
        .heal_cap_pct = 44.0,
        .breath_cap_pct = 38.0,
        .crit_cap_pct = 10.5,
        .spell_crit_bonus_pct = 1,
        .comeback_peak_pct = 24,
        .party_edge_pct = 4,
        .opposed_min_pct = 76,
        .opposed_max_pct = 130,
        .boss_pressure_mult = 1.04,
        .post_table_exp = 1.12,
        .player_growth_pct = 104,
        .enemy_stat_mult = 1.01,
        .enemy_reward_mult = 1.15,
        .item_effect_mult = 1.12,
        .weapon_effect_mult = 1.22,
        .buff_max_bonus_pct = 54.0,
        .debuff_ratio_scale = 0.45,
        .hit_evade_bias_pct = -1,
        .status_hit_bias_pct = 4,
        .stat_leverage_mult = 1.22,
        .regen_mult = 0.95,
        .percent_hp_bonus_pct = 8,
        .enemy_hp_mult = 0.98,
        .enemy_def_mult = 1.03,
        .turn_speed_cap_pct = 24.0,
        .reprisal_bias_pct = 6,
        .spell_crit_dmg_pct = 155,
        .mechanics_rate_mult = 1.04,
        .ap_cost_mult = 1.05,
        .dragon_ap_mult = 1.05,
        .formation_synergy_pct = 12,
        .weakness_mult = 1.30,
        .resistance_pen_pct = 12,
        .status_resist_shift_pct = -2,
    },
    // Overdrive: heroic power fantasy with dangerous, high-impact enemies
    {
        .stat_tail_k = 0.85,
        .skill_cap_pct = 78.0,
        .magic_cap_pct = 50.0,
        .heal_cap_pct = 52.0,
        .breath_cap_pct = 52.0,
        .crit_cap_pct = 13.0,
        .spell_crit_bonus_pct = 3,
        .comeback_peak_pct = 28,
        .party_edge_pct = 14,
        .opposed_min_pct = 84,
        .opposed_max_pct = 135,
        .boss_pressure_mult = 1.03,
        .post_table_exp = 1.06,
        .player_growth_pct = 111,
        .enemy_stat_mult = 1.05,
        .enemy_reward_mult = 1.18,
        .item_effect_mult = 1.20,
        .weapon_effect_mult = 1.32,
        .buff_max_bonus_pct = 60.0,
        .debuff_ratio_scale = 0.46,
        .hit_evade_bias_pct = 4,
        .status_hit_bias_pct = 6,
        .stat_leverage_mult = 1.10,
        .regen_mult = 1.18,
        .percent_hp_bonus_pct = 12,
        .enemy_hp_mult = 0.94,
        .enemy_def_mult = 1.00,
        .turn_speed_cap_pct = 30.0,
        .reprisal_bias_pct = 10,
        .spell_crit_dmg_pct = 165,
        .mechanics_rate_mult = 1.10,
        .ap_cost_mult = 0.88,
        .dragon_ap_mult = 0.88,
        .formation_synergy_pct = 6,
        .weakness_mult = 1.35,
        .resistance_pen_pct = 16,
        .status_resist_shift_pct = 4,
    },
}};

[[nodiscard]] constexpr ScaleCurveProfile GetScaleCurveProfile(ScaleCurve curve) noexcept
{
    const auto idx =
        static_cast<std::size_t>(std::clamp(static_cast<int>(curve), 0, kMaxScaleCurve));
    return kScaleCurveProfiles[idx];
}

struct DirectorModeTuning
{
    int max_drift = 0;
    int escalate_tension = 120;
    int stomp_threshold = kDirectorStompStreakGentle;
    int boss_clean_delta = 45;
    int chain_step_battles = 4;
    int chain_tension_bonus = 10;
    int rest_relax_steps = 1;

    [[nodiscard]] constexpr bool operator==(const DirectorModeTuning&) const noexcept = default;
};

inline constexpr std::array<DirectorModeTuning, 4> kDirectorModeTuning = {{
    {.max_drift = 0,
     .escalate_tension = 120,
     .stomp_threshold = 4,
     .boss_clean_delta = 45,
     .chain_step_battles = 4,
     .chain_tension_bonus = 10,
     .rest_relax_steps = 1},
    {.max_drift = 4,
     .escalate_tension = 90,
     .stomp_threshold = 4,
     .boss_clean_delta = 40,
     .chain_step_battles = 5,
     .chain_tension_bonus = 8,
     .rest_relax_steps = 1},
    {.max_drift = 8,
     .escalate_tension = 60,
     .stomp_threshold = 3,
     .boss_clean_delta = 45,
     .chain_step_battles = 4,
     .chain_tension_bonus = 10,
     .rest_relax_steps = 1},
    {.max_drift = 20,
     .escalate_tension = 40,
     .stomp_threshold = 2,
     .boss_clean_delta = 55,
     .chain_step_battles = 3,
     .chain_tension_bonus = 15,
     .rest_relax_steps = 1},
}};

[[nodiscard]] constexpr DirectorModeTuning GetDirectorModeTuning(int mode) noexcept
{
    const auto idx = static_cast<std::size_t>(std::clamp(mode, kDirectorOff, kMaxDirectorMode));
    return kDirectorModeTuning[idx];
}

// Unified value-type scaling configuration for dynamic, data-driven player/modder tuning.
struct DragonTierTuning
{
    int max_tier = kWorldTierMax;
    double hp_base = kWorldTierPosHpBase;
    double ap_base = kWorldTierPosApBase;
    double core_base = kWorldTierPosCoreBase;
    double def_base = kWorldTierPosDefBase;
    double agi_base = kWorldTierPosAgiBase;
    double ability_base = kWorldTierPosAbilityBase;
    double exp_base = kWorldTierPosExpBase;
    double zenny_base = kWorldTierPosZennyBase;
    int rate_bonus_per_tier = kWorldTierPosRateBonusPerTier;
    int pack_divisor = kWorldTierPosPackDivisor;
    double boss_hp_per_tier = kBossDragonTrialHpBonusPerTier;
    double boss_off_per_tier = kBossDragonTrialOffBonusPerTier;
    int enemy_crit_divisor = 2;
    int enemy_crit_cap = 10;
    double enemy_status_per_tier = 0.4;
    double party_offense_base = kWorldTierPartyOffenseBase;
    double party_defense_base = kWorldTierPartyDefenseBase;
    double party_heal_base = kWorldTierPartyHealBase;
    double party_growth_base = kWorldTierPartyGrowthBase;
    double party_buff_pct_per_tier = kWorldTierPartyBuffPctPerTier;
    double party_crit_pct_per_tier = kWorldTierPartyCritPctPerTier;
    double party_agi_base = kWorldTierPartyAgiBase;
    double party_ap_cost_base = kWorldTierPartyApCostBase;
    double post_game_log_coeff = kPostGameLogCoeff;
    double post_game_log_knee = kPostGameLogKnee;

    [[nodiscard]] constexpr bool operator==(const DragonTierTuning&) const noexcept = default;
};

struct EnemyReferenceTuning
{
    double hp_coeff = 2.2;
    double hp_exp = 1.65;
    double ap_coeff = 0.95;
    double ap_exp = 1.38;
    double pwr_low_slope = 2.70;
    double pwr_high_slope = 5.80;
    double def_slope = 1.38;
    double agi_slope = 1.20;
    double int_coeff = 1.25;
    double int_exp = 1.08;
    double archetype_min = 0.55;
    double archetype_max = 2.25;
    double linear_max_level = kGrowthLinearMaxLevel;
    double mid_slope = kGrowthMidSlope;
    double post_slope = kGrowthPostSlope;

    [[nodiscard]] constexpr bool operator==(const EnemyReferenceTuning&) const noexcept = default;
};

struct CombatBoundsTuning
{
    std::int64_t enemy_physical_opposed_max_pct = kEnemyPhysicalOpposedMaxPct;
    std::int64_t enemy_magic_opposed_max_pct = kEnemyMagicOpposedMaxPct;
    std::int64_t buff_step_cap_pct = kBuffStepCapPct;
    std::int64_t debuff_cap_normal = kDebuffCapNormal;
    std::int64_t debuff_cap_boss = kDebuffCapBoss;
    double boss_debuff_base_factor = kBossDebuffBaseFactor;
    double drain_excess_cap = 1.10;
    double drain_excess_half_k = 1.00;
    std::int64_t enemy_spell_crit_dmg_pct = kSpellCritDamagePercent;
    double dt_debuff_per_tier = 0.015;
    double tiny_stat_bump_threshold = 1.04;
    std::int32_t enemy_spell_crit_dt_cap = 8;
    double enemy_exp_exp = kEnemyExpExponent;
    double enemy_zenny_exp = kEnemyZennyExponent;
    std::int64_t boss_reward_bonus_pct = kBossRewardBonusPct;
    double enemy_turn_regen_normal_factor = 0.65;
    double enemy_turn_regen_boss_factor = 0.20;
    std::int32_t crit_soft_knee_pct = 22;
    std::int32_t max_non_guaranteed_crit_pct = 40;

    [[nodiscard]] constexpr bool operator==(const CombatBoundsTuning&) const noexcept = default;
};

// Generic per-enemy, per-encounter, per-family, or global dynamic scaling override.
struct EnemyScalingOverride
{
    double hp_mult = 1.0;
    double ap_mult = 1.0;
    double power_mult = 1.0;
    double defense_mult = 1.0;
    double agility_mult = 1.0;
    double intelligence_mult = 1.0;
    double ability_mult = 1.0;
    double heal_mult = 1.0;
    double exp_mult = 1.0;
    double zenny_mult = 1.0;
    int level_offset = 0;
    bool active = false;

    [[nodiscard]] constexpr bool operator==(const EnemyScalingOverride&) const noexcept = default;

    [[nodiscard]] constexpr double StatMult(EnemyStatKind kind) const noexcept
    {
        switch (kind)
        {
        case EnemyStatKind::Hp:
            return hp_mult;
        case EnemyStatKind::Ap:
            return ap_mult;
        case EnemyStatKind::Power:
            return power_mult;
        case EnemyStatKind::Defense:
            return defense_mult;
        case EnemyStatKind::Agility:
            return agility_mult;
        case EnemyStatKind::Intelligence:
            return intelligence_mult;
        default:
            return 1.0;
        }
    }

    constexpr void Compose(const EnemyScalingOverride& other) noexcept
    {
        if (!other.active)
        {
            return;
        }
        hp_mult *= other.hp_mult;
        ap_mult *= other.ap_mult;
        power_mult *= other.power_mult;
        defense_mult *= other.defense_mult;
        agility_mult *= other.agility_mult;
        intelligence_mult *= other.intelligence_mult;
        ability_mult *= other.ability_mult;
        heal_mult *= other.heal_mult;
        exp_mult *= other.exp_mult;
        zenny_mult *= other.zenny_mult;
        level_offset += other.level_offset;
        active = true;
    }
};

struct ScalingConfig
{
    DragonTierTuning dragon_tier{};
    std::array<EnemyTierExponents, 5> enemy_tiers = kEnemyTierExponents;
    std::array<ScaleCurveProfile, 5> curves = kScaleCurveProfiles;
    EnemyReferenceTuning enemy_reference{};
    CombatBoundsTuning combat{};
    std::array<DirectorModeTuning, 4> director = kDirectorModeTuning;

    [[nodiscard]] constexpr bool operator==(const ScalingConfig&) const noexcept = default;

    [[nodiscard]] constexpr const ScaleCurveProfile& Curve(ScaleCurve curve) const noexcept
    {
        const auto idx =
            static_cast<std::size_t>(std::clamp(static_cast<int>(curve), 0, kMaxScaleCurve));
        return curves[idx];
    }

    [[nodiscard]] constexpr const EnemyTierExponents& Tier(EnemyEncounterTier tier) const noexcept
    {
        const auto idx = static_cast<std::size_t>(tier);
        return idx < enemy_tiers.size() ? enemy_tiers[idx] : enemy_tiers[0];
    }

    [[nodiscard]] constexpr const DirectorModeTuning& Director(int mode) const noexcept
    {
        const auto idx = static_cast<std::size_t>(std::clamp(mode, kDirectorOff, kMaxDirectorMode));
        return director[idx];
    }

    [[nodiscard]] constexpr double StatExponent(EnemyStatKind kind,
                                                EnemyEncounterTier tier) const noexcept
    {
        const EnemyTierExponents& e = Tier(tier);
        switch (kind)
        {
        case EnemyStatKind::Hp:
            return e.hp;
        case EnemyStatKind::Ap:
            return e.ap;
        case EnemyStatKind::Power:
            return e.power;
        case EnemyStatKind::Defense:
            return e.defense;
        case EnemyStatKind::Agility:
            return e.agility;
        case EnemyStatKind::Intelligence:
            return e.intelligence;
        default:
            return 0.0;
        }
    }

    [[nodiscard]] constexpr double EffectiveGrowthLevel(double lvl) const noexcept
    {
        const double clamped = lvl > 0.0 ? lvl : 0.0;
        const double lin_max = enemy_reference.linear_max_level;
        if (clamped <= lin_max)
        {
            return clamped + kEnemyLevelAnchor;
        }
        const double mid_base = lin_max + kEnemyLevelAnchor;
        if (clamped <= kGrowthRetailMaxLevel)
        {
            return mid_base + (enemy_reference.mid_slope * (clamped - lin_max));
        }
        const double post_base =
            mid_base + (enemy_reference.mid_slope * (kGrowthRetailMaxLevel - lin_max));
        return post_base + (enemy_reference.post_slope * (clamped - kGrowthRetailMaxLevel));
    }

    [[nodiscard]] constexpr double BossDtStatMult(int world_tier, bool is_boss, EnemyStatKind kind,
                                                  int boss_scaling_mode) const noexcept
    {
        if (!is_boss || world_tier <= kWorldTierNeutral || boss_scaling_mode != kBossScalingTiered)
        {
            return 1.0;
        }
        const auto t = static_cast<double>(std::clamp(world_tier, 0, dragon_tier.max_tier));
        if (kind == EnemyStatKind::Hp)
        {
            return 1.0 + (dragon_tier.boss_hp_per_tier * t);
        }
        if (kind == EnemyStatKind::Power || kind == EnemyStatKind::Intelligence)
        {
            return 1.0 + (dragon_tier.boss_off_per_tier * t);
        }
        return 1.0;
    }

    [[nodiscard]] constexpr std::int32_t EnemyCritDtBonus(int world_tier) const noexcept
    {
        if (world_tier <= kWorldTierNeutral)
        {
            return 0;
        }
        const int div = std::max(1, dragon_tier.enemy_crit_divisor);
        return static_cast<std::int32_t>(std::min(world_tier / div, dragon_tier.enemy_crit_cap));
    }

    [[nodiscard]] constexpr std::int64_t SpellCritDamagePct(bool is_party,
                                                            ScaleCurve curve) const noexcept
    {
        return is_party ? Curve(curve).spell_crit_dmg_pct : combat.enemy_spell_crit_dmg_pct;
    }
};

[[nodiscard]] constexpr ScalingConfig DefaultScalingConfig() noexcept
{
    return ScalingConfig{};
}

[[nodiscard]] const ScalingConfig& ActiveScalingConfig() noexcept;
void SetActiveScalingConfig(const ScalingConfig& config) noexcept;
void ResetActiveScalingConfig() noexcept;

void SetGlobalEnemyScalingOverride(const EnemyScalingOverride& override_cfg) noexcept;
void SetEnemyTypeScalingOverride(std::uint8_t enemy_type,
                                 const EnemyScalingOverride& override_cfg) noexcept;
void SetEncounterScalingOverride(int encounter_id,
                                 const EnemyScalingOverride& override_cfg) noexcept;
void SetFamilyScalingOverride(EnemyFamily family,
                              const EnemyScalingOverride& override_cfg) noexcept;
void ResetEnemyScalingOverrides() noexcept;
[[nodiscard]] EnemyScalingOverride ResolveEnemyScalingOverride(int enemy_type, int encounter_id,
                                                               EnemyFamily family) noexcept;

} // namespace scaling
