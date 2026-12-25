#pragma once

#include "scaling_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace runtime::detail
{
// Core units and fixed-point scales.
inline constexpr int kPercent = 100;
inline constexpr int kPartyEdgeMaxPct = 10;
inline constexpr std::uint64_t kFixedPointScale = 10000U;
inline constexpr double kEnemyLevelAnchor = 2.0;
inline constexpr double kMaxSettingFactorForHyperbolic = 1.5;

// Encounter tiers, boss scaling modes, and enemy pack scaling modes.
enum class EnemyEncounterTier : std::uint8_t
{
    Normal = 0,
    ScriptedEvent = 1,
    MiniBoss = 2,
    MajorBoss = 3,
    SuperBoss = 4,
};

inline constexpr int kBossScalingMatched = 1;
inline constexpr int kBossScalingTiered = 2;
inline constexpr int kMaxBossScalingMode = 2;

inline constexpr int kEnemyPackOff = kEnemyPackDefault;
inline constexpr int kEnemyPackSubtle = 1;
inline constexpr int kEnemyPackBalanced = 2;
inline constexpr int kEnemyPackSwarm = 3;
inline constexpr int kEnemyPackAdaptive = 4;
inline constexpr int kMaxEnemyPackScaling = 4;

inline constexpr int kMaxDifficultyMode = 2;

[[nodiscard]] constexpr bool IsBossEncounterTier(EnemyEncounterTier tier) noexcept
{
    return tier == EnemyEncounterTier::MiniBoss || tier == EnemyEncounterTier::MajorBoss ||
           tier == EnemyEncounterTier::SuperBoss;
}

enum class EnemyFamily : std::uint8_t
{
    None = 0,
    Dragon = 1,
    Demon = 4,
};

// True ABI, integer-width, and engine-safety ceilings.
inline constexpr int64_t kSafeRewardCeiling = 2'000'000'000; // s32 compare in Char_ApplyLevelUps
inline constexpr int kEnemyHpCap = 32767; // s16 cap (65535 is infinite HP sentinel)
inline constexpr int kEnemyHpSentinel = 65535;
inline constexpr int kEnemyApCap = 32767; // s16 cap (65535 is infinite AP sentinel)
inline constexpr int kEnemyApSentinel = 65535;
inline constexpr int kEnemyExpCap = 65535; // EnemyBattler.exp is u16
inline constexpr int kEnemyZennyCap = 65535; // EnemyBattler.zenny is u16
inline constexpr int kChanceCeiling = 255; // drop roll is u8
inline constexpr int kStealCeiling = 256;
inline constexpr int kEscapeCeiling = 64;
inline constexpr int kItemStackCeiling = 99; // inventory count ceiling

inline constexpr int kAreaScalingOffsetUiMin = -25;
inline constexpr int kAreaScalingOffsetUiMax = 25;
inline constexpr int kAreaScalingTargetUiMin = 0;
inline constexpr int kAreaScalingTargetUiMax = kEnemyLevelCap;

inline constexpr int kMaxLevelUnlocked = 255;

// Signed Dragon Trial bounds (-5 Whelp V .. 0 Standard .. +12 Brood XII .. +16 Kaiser XVI).
inline constexpr int kWorldTierMin = -5;
inline constexpr int kWorldTierMax = 16;
inline constexpr double kWorldTierPosHpBase = 1.10;
inline constexpr double kWorldTierPosApBase = 1.06;
inline constexpr double kWorldTierPosCoreBase = 1.032;
inline constexpr double kWorldTierPosDefBase = 1.016;
inline constexpr double kWorldTierPosAgiBase = 1.015;
inline constexpr double kWorldTierPosAbilityBase = 1.035;
inline constexpr double kWorldTierPosExpBase = 1.14;
inline constexpr double kWorldTierPosZennyBase = 1.12;
inline constexpr int kWorldTierPosRateBonusPerTier = 8;
inline constexpr int kWorldTierPosPackDivisor = 4;
inline constexpr double kWorldTierNegHpBase = 0.86;
inline constexpr double kWorldTierNegCoreBase = 0.92;
inline constexpr double kWorldTierNegAgiBase = 0.95;
inline constexpr double kWorldTierNegRewardBase = 0.94;
inline constexpr double kWorldTierNegRewardFloor = 0.70;
inline constexpr double kPostGameLogCoeff = 0.08;
inline constexpr double kPostGameLogKnee = 50.0;
inline constexpr double kMagicWardHalfK = 250.0;

// Effective growth level curve compressing enemy scaling past Lv 40 and Lv 99.
inline constexpr double kGrowthLinearMaxLevel = 40.0;
inline constexpr double kGrowthMidBase = 42.0;
inline constexpr double kGrowthMidSlope = 0.28;
inline constexpr double kGrowthRetailMaxLevel = 99.0;
inline constexpr double kGrowthPostBase = 58.52;
inline constexpr double kGrowthPostSlope = 0.14;

[[nodiscard]] constexpr double EvalEffectiveGrowthLevel(double lvl) noexcept
{
    if (lvl <= kGrowthLinearMaxLevel)
    {
        return lvl + kEnemyLevelAnchor;
    }
    if (lvl <= kGrowthRetailMaxLevel)
    {
        return kGrowthMidBase + (kGrowthMidSlope * (lvl - kGrowthLinearMaxLevel));
    }
    return kGrowthPostBase + (kGrowthPostSlope * (lvl - kGrowthRetailMaxLevel));
}

[[nodiscard]] constexpr double EvalHyperbolicCap(double raw, double max_cap, double half_k) noexcept
{
    if (raw <= 0.0 || max_cap <= 0.0 || half_k <= 0.0)
    {
        return 0.0;
    }
    return max_cap * (raw / (raw + half_k));
}

struct WorldTierProfile
{
    int tier = kWorldTierNeutral;
    double hp_mult = 1.0;
    double ap_mult = 1.0;
    double core_mult = 1.0;
    double def_mult = 1.0;
    double agi_mult = 1.0;
    double ability_mult = 1.0;
    double exp_mult = 1.0;
    double zenny_mult = 1.0;
    int pack_delta = 0;
    int rate_bonus_pct = 0;
};

[[nodiscard]] double EvalDragonTrialProgression(int tier, int party_avg_level,
                                                int max_level) noexcept;

[[nodiscard]] WorldTierProfile EvalWorldTierProfile(int raw_tier, int party_avg_level = 1,
                                                    int max_level = kMaxLevelRetail) noexcept;

struct ModeValue
{
    int mode;
    int value;
};

inline constexpr std::array<ModeValue, 5> kAreaScalingPresets = {{
    {kAreaScalingUnder, -2},
    {kAreaScalingClose, -1},
    {kAreaScalingEqual, 0},
    {kAreaScalingOver, 2},
    {kAreaScalingHard, 4},
}};

// Retail encounter pack spawn chances out of 16 (Area_EncounterRollEnemies).
inline constexpr std::array<std::uint8_t, 8> kRetailEncounterSpawnChances = {
    0x10U, 0x10U, 0x10U, 0x0AU, 0x08U, 0x06U, 0x04U, 0x02U,
};

// Field step regen/drain modes and presets.
inline constexpr int kFieldStepRegenPercentUiMin = -100;
inline constexpr int kFieldStepRegenPercentUiMax = 200;

inline constexpr std::array<ModeValue, 4> kFieldStepRegenPresets = {{
    {kFieldStepRegenOff, 0},
    {kFieldStepRegenLight, 50},
    {kFieldStepRegenMedium, 100},
    {kFieldStepRegenStrong, 200},
}};

// Lifted user-configurable setting bounds (hard bounds vs ergonomic UI slider hints).
inline constexpr int kCombatScalingUiMinPercent = -100;
inline constexpr int kCombatScalingUiMaxPercent = 200;
inline constexpr int kCombatScalingStepPercent = 5;

inline constexpr int kFastRunSpeedUiMinPercent = 50;
inline constexpr int kFastRunSpeedUiMaxPercent = 250;

inline constexpr int kLevelingSpeedUiMinPercent = 0;
inline constexpr int kLevelingSpeedUiMaxPercent = 400;

inline constexpr int kCheatMultiplierUiMin = 0;
inline constexpr int kCheatMultiplierUiMax = 10;
inline constexpr int kFishMultiplierUiMin = 0;
inline constexpr int kFishMultiplierUiMax = 10;

inline constexpr int kEncounterRateMinPercent = 0;
inline constexpr int kEncounterRateMaxPercent = 400;
inline constexpr int kEncounterRateUiMinPercent = 0;
inline constexpr int kEncounterRateUiMaxPercent = 300;
inline constexpr int kEncounterRateStepPercent = 10;

inline constexpr int kBenchExpMinPercent = 0;
inline constexpr int kBenchExpMaxPercent = 200;
inline constexpr int kBenchExpUiMinPercent = 0;
inline constexpr int kBenchExpUiMaxPercent = 150;
inline constexpr int kBenchExpStepPercent = 25;

inline constexpr int kApCostPercentUiMin = 0;
inline constexpr int kApCostPercentUiMax = 200;

inline constexpr int kShopPricePercentMin = 10;
inline constexpr int kShopPricePercentMax = 300;
inline constexpr int kShopPricePercentUiMin = 25;
inline constexpr int kShopPricePercentUiMax = 200;
inline constexpr int kShopPricePercentStep = 5;

inline constexpr int kFairySpeedMin = 1;
inline constexpr int kFairySpeedMax = 10;
inline constexpr int kFairySpeedUiMax = 10;

inline constexpr int kRatePercentMin = 0;
inline constexpr int kRatePercentStep = 25;
inline constexpr int kLearnRatePercentMax = 500;
inline constexpr int kLearnRatePercentUiMax = 400;
inline constexpr int kStealRatePercentMax = 500;
inline constexpr int kStealRatePercentUiMax = 400;
inline constexpr int kEscapeRatePercentMax = 500;
inline constexpr int kEscapeRatePercentUiMax = 400;

inline constexpr int kMaxScaleCurve = 8;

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
};

inline constexpr EnemyTierExponents kNormalTierExponents{
    .hp = 1.08,
    .ap = 0.80,
    .power = 0.86,
    .defense = 0.74,
    .agility = 0.50,
    .intelligence = 0.80,
    .ability = 0.40,
};
inline constexpr EnemyTierExponents kMiniBossTierExponents{
    .hp = 1.12,
    .ap = 0.84,
    .power = 0.88,
    .defense = 0.76,
    .agility = 0.52,
    .intelligence = 0.83,
    .ability = 0.44,
};
inline constexpr EnemyTierExponents kMajorBossTierExponents{
    .hp = 1.16,
    .ap = 0.86,
    .power = 0.90,
    .defense = 0.78,
    .agility = 0.54,
    .intelligence = 0.85,
    .ability = 0.47,
};
inline constexpr EnemyTierExponents kSuperBossTierExponents{
    .hp = 1.20,
    .ap = 0.88,
    .power = 0.92,
    .defense = 0.80,
    .agility = 0.56,
    .intelligence = 0.87,
    .ability = 0.50,
};

[[nodiscard]] constexpr EnemyTierExponents GetEnemyTierExponents(EnemyEncounterTier tier) noexcept
{
    switch (tier)
    {
    case EnemyEncounterTier::ScriptedEvent:
        return EnemyTierExponents{};
    case EnemyEncounterTier::MiniBoss:
        return kMiniBossTierExponents;
    case EnemyEncounterTier::MajorBoss:
        return kMajorBossTierExponents;
    case EnemyEncounterTier::SuperBoss:
        return kSuperBossTierExponents;
    case EnemyEncounterTier::Normal:
    default:
        return kNormalTierExponents;
    }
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

inline constexpr double kEnemyHpExponent = kNormalTierExponents.hp;
inline constexpr double kEnemyApExponent = kNormalTierExponents.ap;
inline constexpr double kEnemyCoreStatExponent = kNormalTierExponents.power;
inline constexpr double kEnemyAgiExponent = kNormalTierExponents.agility;
inline constexpr double kEnemyAbilityExponent = kNormalTierExponents.ability;
inline constexpr double kBossHpExponent = kMajorBossTierExponents.hp;
inline constexpr double kBossApExponent = kMajorBossTierExponents.ap;
inline constexpr double kBossCoreStatExponent = kMajorBossTierExponents.power;
inline constexpr double kBossAgiExponent = kMajorBossTierExponents.agility;
inline constexpr double kBossAbilityExponent = kMajorBossTierExponents.ability;
inline constexpr double kBossDragonTrialHpBonusPerTier = 0.012;
inline constexpr double kBossDragonTrialOffBonusPerTier = 0.006;
inline constexpr std::int64_t kBossRewardBonusPct = 25;
inline constexpr double kEnemyExpExponent = 2.00;
inline constexpr double kEnemyZennyExponent = 1.60;

// Hyperbolic player stat bonus caps and half-saturation constants.
inline constexpr double kSkillPwrMaxBonusPct = 38.0;
inline constexpr double kSkillPwrHalfK = 220.0;
inline constexpr double kMagicIntMaxBonusPct = 44.0;
inline constexpr double kMagicIntHalfK = 200.0;
inline constexpr double kHealIntMaxBonusPct = 42.0;
inline constexpr double kHealIntHalfK = 200.0;
inline constexpr double kBreathHpMaxBonusPct = 36.0;
inline constexpr double kBreathHpHalfK = 1000.0;
inline constexpr double kCritAgiMaxBonusPct = 8.0;
inline constexpr double kCritAgiHalfK = 300.0;
inline constexpr double kTurnSpeedMaxBonusPct = 20.0;
inline constexpr double kTurnSpeedHalfK = 240.0;
inline constexpr double kOverdriveCapBonusPct = 20.0;
inline constexpr std::int32_t kOverdriveSpellCritBonusPct = 2;
inline constexpr std::int32_t kOverdriveComebackBonusPct = 6;
inline constexpr std::int32_t kOverdrivePartyEdgeBonusPct = 4;
inline constexpr double kOverdriveBossPressureMult = 1.03;

// Spell critting constants shared between settings, combat hooks, and tests.
inline constexpr int kSpellCritPercentMin = 0;
inline constexpr int kSpellCritPercentMax = 100;
inline constexpr int kSpellCritUiMax = 50;
inline constexpr int kSpellCritStep = 5;
inline constexpr int kSpellCritDefaultModern = 5;
inline constexpr std::int64_t kSpellCritIntDivisor = 45;
inline constexpr std::int32_t kSpellCritPhysicalShareDivisor = 6;
inline constexpr std::int32_t kSpellCritMaxNonGuaranteedPct = 45;
inline constexpr std::int32_t kSpellCritSmoothBonus = 0;
inline constexpr std::int32_t kSpellCritLuckyBonus = 2;
inline constexpr std::int64_t kSpellCritDamagePercent = 150;

// Shared combat, consumable, breath, equipment regen, and field hazard reference constants.
inline constexpr std::int64_t kMagicIntSoftCap = 200;
inline constexpr std::int64_t kMagicIntDivisor = 400;
inline constexpr std::int64_t kHealIntSoftCap = 200;
inline constexpr std::int64_t kCritAgiSoftCap = 120;
inline constexpr std::int64_t kTurnSpeedAgiSoftCap = 120;
inline constexpr std::int64_t kSkillStatSoftCap = 250;
inline constexpr std::int64_t kSkillPwrDivisor = 500;
inline constexpr std::int64_t kSkillAgiHalfDivisor = 2;
inline constexpr std::int64_t kBreathHpSoftCap = 1200;
inline constexpr std::int64_t kConsumableIntScaleFactor = 2; // 0.5x dampened INT bonus vs spells
inline constexpr std::int64_t kRetailPoolRefHp = 999;
inline constexpr std::int64_t kRetailPoolRefAp = 999;
inline constexpr std::int64_t kEquipRegenRefHp = 500;
inline constexpr std::int64_t kEquipRegenMax = 999;
inline constexpr std::int64_t kFloorDamageRefHp = 999;
inline constexpr std::int64_t kFloorDamageMax = 255;
inline constexpr std::int64_t kFishingBiteChanceMax = 16;
inline constexpr std::int64_t kCoreStatHpDivisor = 4; // Normalizes max_hp to PWR-like scale
inline constexpr std::int64_t kOpposedAnchor = 120;
inline constexpr std::int64_t kOpposedMinPct = 82;
inline constexpr std::int64_t kOpposedMaxPct = 122;
inline constexpr double kOpposedStrengthDivisor = 220.0;
inline constexpr std::int64_t kTriageMaxBonusPct = 15;
inline constexpr std::int64_t kDifficultyLevelStepPct = 0;
inline constexpr std::int64_t kDifficultyPackStepPct = 6;
inline constexpr std::int64_t kDifficultyMaxPct = 124;
inline constexpr std::int64_t kBreathDefAgiOrLvlWeight = 4;

enum class EnemyStatKind : std::uint8_t
{
    Hp,
    Ap,
    Power,
    Defense,
    Agility,
    Intelligence,
};

enum class AbilityStatAxis : std::uint8_t
{
    None,
    MaxHp,
    MaxAp,
    Power,
    Defense,
    Agility,
    Intelligence,
    Level,
};

struct CombatStatBlock
{
    std::int64_t max_hp = 0;
    std::int64_t max_ap = 0;
    std::int64_t power = 0;
    std::int64_t defense = 0;
    std::int64_t agility = 0;
    std::int64_t intelligence = 0;
    std::int64_t level = 0;
};

struct CombatantSnapshot
{
    std::int32_t level = 0;
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t ap = 0;
    std::int32_t max_ap = 0;
    std::int32_t power = 0;
    std::int32_t defense = 0;
    std::int32_t agility = 0;
    std::int32_t intelligence = 0;
    bool is_party = false;

    [[nodiscard]] constexpr CombatStatBlock ToStatBlock() const noexcept
    {
        return CombatStatBlock{
            .max_hp = max_hp,
            .max_ap = max_ap,
            .power = power,
            .defense = defense,
            .agility = agility,
            .intelligence = intelligence,
            .level = level,
        };
    }
};

inline constexpr std::int32_t kDefaultSpellCritBonusPct = 1;
inline constexpr std::int32_t kDefaultComebackPeakPct = 10;
inline constexpr std::int32_t kDefaultPartyEdgePct = 10;
inline constexpr std::int32_t kPartyEdgeHardCapPct = 15;
inline constexpr double kDefaultPostTableExp = 1.12;
inline constexpr double kDrainApCapScale = 0.5;
inline constexpr std::int64_t kComebackHpThresholdDivisor = 4;

inline constexpr std::int32_t kOverdriveGrowthBonusPct = 6;
inline constexpr double kDefenseMultDamp = 0.5;
inline constexpr double kDefaultBuffMaxBonusPct = 40.0;
inline constexpr double kDefaultDebuffRatioScale = 0.35;

struct ScaleCurveProfile
{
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
};

struct ScaleCurveProfileEntry
{
    ScaleCurve curve;
    ScaleCurveProfile profile;
};

inline constexpr std::array<ScaleCurveProfileEntry, 9> kScaleCurveProfileEntries = {{
    {ScaleCurve::Classic,
     // Classic: gentle retail-faithful anchored power-law (all extended levers neutral)
     {
         .skill_cap_pct = 28.0,
         .magic_cap_pct = 32.0,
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
     }},
    {ScaleCurve::Balanced,
     // Balanced (default Modern): ~10% slight player/build-expression edge, flat HTK Lv 5..255
     {
         .skill_cap_pct = 32.0,
         .magic_cap_pct = 36.0,
         .heal_cap_pct = 38.0,
         .breath_cap_pct = 32.0,
         .crit_cap_pct = 8.0,
         .spell_crit_bonus_pct = 1,
         .comeback_peak_pct = 10,
         .party_edge_pct = 10,
         .opposed_min_pct = 82,
         .opposed_max_pct = 122,
         .boss_pressure_mult = 1.00,
         .post_table_exp = 1.12,
         .player_growth_pct = 104,
         .enemy_stat_mult = 1.00,
         .enemy_reward_mult = 1.00,
         .item_effect_mult = 1.04,
         .weapon_effect_mult = 1.06,
         .buff_max_bonus_pct = 40.0,
         .debuff_ratio_scale = 0.35,
         .hit_evade_bias_pct = 0,
         .status_hit_bias_pct = 0,
         .stat_leverage_mult = 1.00,
         .regen_mult = 1.06,
         .percent_hp_bonus_pct = 6,
         .enemy_hp_mult = 1.00,
         .enemy_def_mult = 1.00,
         .turn_speed_cap_pct = 20.0,
         .reprisal_bias_pct = 2,
         .spell_crit_dmg_pct = 150,
         .mechanics_rate_mult = 1.04,
         .ap_cost_mult = 1.00,
         .dragon_ap_mult = 1.00,
         .formation_synergy_pct = 6,
         .weakness_mult = 1.10,
         .resistance_pen_pct = 8,
         .status_resist_shift_pct = 0,
     }},
    {ScaleCurve::Dynamic,
     // Dynamic: mild mid-game progression curve + crisp ~10% opposed payoff
     {
         .skill_cap_pct = 38.0,
         .magic_cap_pct = 44.0,
         .heal_cap_pct = 44.0,
         .breath_cap_pct = 38.0,
         .crit_cap_pct = 9.0,
         .spell_crit_bonus_pct = 2,
         .comeback_peak_pct = 12,
         .party_edge_pct = 7,
         .opposed_min_pct = 80,
         .opposed_max_pct = 125,
         .boss_pressure_mult = 1.00,
         .post_table_exp = 1.10,
         .player_growth_pct = 106,
         .enemy_stat_mult = 1.00,
         .enemy_reward_mult = 1.04,
         .item_effect_mult = 1.08,
         .weapon_effect_mult = 1.10,
         .buff_max_bonus_pct = 45.0,
         .debuff_ratio_scale = 0.40,
         .hit_evade_bias_pct = 2,
         .status_hit_bias_pct = 3,
         .stat_leverage_mult = 1.08,
         .regen_mult = 1.08,
         .percent_hp_bonus_pct = 8,
         .enemy_hp_mult = 1.00,
         .enemy_def_mult = 1.00,
         .turn_speed_cap_pct = 24.0,
         .reprisal_bias_pct = 4,
         .spell_crit_dmg_pct = 155,
         .mechanics_rate_mult = 1.06,
         .ap_cost_mult = 0.96,
         .dragon_ap_mult = 0.96,
         .formation_synergy_pct = 8,
         .weakness_mult = 1.10,
         .resistance_pen_pct = 8,
         .status_resist_shift_pct = 2,
     }},
    {ScaleCurve::Tactical,
     // Tactical: tighter base edge, ~10% payoff on weakness/formation/debuff mastery
     {
         .skill_cap_pct = 36.0,
         .magic_cap_pct = 42.0,
         .heal_cap_pct = 42.0,
         .breath_cap_pct = 36.0,
         .crit_cap_pct = 7.0,
         .spell_crit_bonus_pct = 1,
         .comeback_peak_pct = 8,
         .party_edge_pct = 6,
         .opposed_min_pct = 78,
         .opposed_max_pct = 128,
         .boss_pressure_mult = 1.04,
         .post_table_exp = 1.14,
         .player_growth_pct = 102,
         .enemy_stat_mult = 1.03,
         .enemy_reward_mult = 1.08,
         .item_effect_mult = 1.10,
         .weapon_effect_mult = 1.14,
         .buff_max_bonus_pct = 50.0,
         .debuff_ratio_scale = 0.48,
         .hit_evade_bias_pct = -2,
         .status_hit_bias_pct = 4,
         .stat_leverage_mult = 1.25,
         .regen_mult = 1.02,
         .percent_hp_bonus_pct = 7,
         .enemy_hp_mult = 1.02,
         .enemy_def_mult = 1.02,
         .turn_speed_cap_pct = 22.0,
         .reprisal_bias_pct = 6,
         .spell_crit_dmg_pct = 160,
         .mechanics_rate_mult = 1.02,
         .ap_cost_mult = 1.05,
         .dragon_ap_mult = 1.05,
         .formation_synergy_pct = 12,
         .weakness_mult = 1.18,
         .resistance_pen_pct = 8,
         .status_resist_shift_pct = -4,
     }},
    {ScaleCurve::Overdrive,
     // Overdrive: heroic high-power curve with escalated boss counter-pressure
     {
         .skill_cap_pct = 65.0,
         .magic_cap_pct = 75.0,
         .heal_cap_pct = 70.0,
         .breath_cap_pct = 58.0,
         .crit_cap_pct = 11.0,
         .spell_crit_bonus_pct = 4,
         .comeback_peak_pct = 18,
         .party_edge_pct = 10,
         .opposed_min_pct = 84,
         .opposed_max_pct = 126,
         .boss_pressure_mult = 1.06,
         .post_table_exp = 1.06,
         .player_growth_pct = 112,
         .enemy_stat_mult = 1.05,
         .enemy_reward_mult = 1.12,
         .item_effect_mult = 1.20,
         .weapon_effect_mult = 1.25,
         .buff_max_bonus_pct = 55.0,
         .debuff_ratio_scale = 0.45,
         .hit_evade_bias_pct = 4,
         .status_hit_bias_pct = 6,
         .stat_leverage_mult = 1.12,
         .regen_mult = 1.18,
         .percent_hp_bonus_pct = 12,
         .enemy_hp_mult = 1.05,
         .enemy_def_mult = 1.00,
         .turn_speed_cap_pct = 30.0,
         .reprisal_bias_pct = 10,
         .spell_crit_dmg_pct = 165,
         .mechanics_rate_mult = 1.10,
         .ap_cost_mult = 0.88,
         .dragon_ap_mult = 0.88,
         .formation_synergy_pct = 10,
         .weakness_mult = 1.14,
         .resistance_pen_pct = 14,
         .status_resist_shift_pct = 4,
     }},
    {ScaleCurve::GlassCannon,
     // GlassCannon: fast lethal offense, brittle defense, crisp high-stakes pacing
     {
         .skill_cap_pct = 56.0,
         .magic_cap_pct = 60.0,
         .heal_cap_pct = 32.0,
         .breath_cap_pct = 55.0,
         .crit_cap_pct = 12.0,
         .spell_crit_bonus_pct = 5,
         .comeback_peak_pct = 20,
         .party_edge_pct = 10,
         .opposed_min_pct = 76,
         .opposed_max_pct = 132,
         .boss_pressure_mult = 1.08,
         .post_table_exp = 1.08,
         .player_growth_pct = 106,
         .enemy_stat_mult = 1.06,
         .enemy_reward_mult = 1.15,
         .item_effect_mult = 1.12,
         .weapon_effect_mult = 1.22,
         .buff_max_bonus_pct = 48.0,
         .debuff_ratio_scale = 0.48,
         .hit_evade_bias_pct = 2,
         .status_hit_bias_pct = 4,
         .stat_leverage_mult = 1.20,
         .regen_mult = 0.92,
         .percent_hp_bonus_pct = 10,
         .enemy_hp_mult = 0.95,
         .enemy_def_mult = 0.95,
         .turn_speed_cap_pct = 28.0,
         .reprisal_bias_pct = 14,
         .spell_crit_dmg_pct = 170,
         .mechanics_rate_mult = 1.06,
         .ap_cost_mult = 0.95,
         .dragon_ap_mult = 0.95,
         .formation_synergy_pct = 12,
         .weakness_mult = 1.24,
         .resistance_pen_pct = 12,
         .status_resist_shift_pct = -2,
     }},
    {ScaleCurve::ArcaneSurge,
     // ArcaneSurge: spellcaster fantasy with elemental mastery and AP efficiency
     {
         .skill_cap_pct = 32.0,
         .magic_cap_pct = 60.0,
         .heal_cap_pct = 54.0,
         .breath_cap_pct = 50.0,
         .crit_cap_pct = 7.0,
         .spell_crit_bonus_pct = 6,
         .comeback_peak_pct = 10,
         .party_edge_pct = 6,
         .opposed_min_pct = 82,
         .opposed_max_pct = 128,
         .boss_pressure_mult = 1.02,
         .post_table_exp = 1.10,
         .player_growth_pct = 105,
         .enemy_stat_mult = 1.00,
         .enemy_reward_mult = 1.06,
         .item_effect_mult = 1.15,
         .weapon_effect_mult = 1.05,
         .buff_max_bonus_pct = 52.0,
         .debuff_ratio_scale = 0.46,
         .hit_evade_bias_pct = 0,
         .status_hit_bias_pct = 8,
         .stat_leverage_mult = 1.15,
         .regen_mult = 1.12,
         .percent_hp_bonus_pct = 8,
         .enemy_hp_mult = 1.02,
         .enemy_def_mult = 1.02,
         .turn_speed_cap_pct = 24.0,
         .reprisal_bias_pct = 0,
         .spell_crit_dmg_pct = 175,
         .mechanics_rate_mult = 1.05,
         .ap_cost_mult = 0.85,
         .dragon_ap_mult = 0.90,
         .formation_synergy_pct = 10,
         .weakness_mult = 1.18,
         .resistance_pen_pct = 12,
         .status_resist_shift_pct = 2,
     }},
    {ScaleCurve::IronVanguard,
     // IronVanguard: durable tactical endurance with strong formations and regen
     {
         .skill_cap_pct = 40.0,
         .magic_cap_pct = 42.0,
         .heal_cap_pct = 58.0,
         .breath_cap_pct = 44.0,
         .crit_cap_pct = 7.0,
         .spell_crit_bonus_pct = 1,
         .comeback_peak_pct = 14,
         .party_edge_pct = 7,
         .opposed_min_pct = 86,
         .opposed_max_pct = 118,
         .boss_pressure_mult = 1.01,
         .post_table_exp = 1.12,
         .player_growth_pct = 104,
         .enemy_stat_mult = 1.00,
         .enemy_reward_mult = 1.10,
         .item_effect_mult = 1.20,
         .weapon_effect_mult = 1.12,
         .buff_max_bonus_pct = 48.0,
         .debuff_ratio_scale = 0.42,
         .hit_evade_bias_pct = 2,
         .status_hit_bias_pct = 2,
         .stat_leverage_mult = 1.05,
         .regen_mult = 1.22,
         .percent_hp_bonus_pct = 8,
         .enemy_hp_mult = 1.05,
         .enemy_def_mult = 1.04,
         .turn_speed_cap_pct = 18.0,
         .reprisal_bias_pct = 8,
         .spell_crit_dmg_pct = 145,
         .mechanics_rate_mult = 1.06,
         .ap_cost_mult = 0.94,
         .dragon_ap_mult = 0.92,
         .formation_synergy_pct = 14,
         .weakness_mult = 1.10,
         .resistance_pen_pct = 6,
         .status_resist_shift_pct = 6,
     }},
    {ScaleCurve::ChaosTrial,
     // ChaosTrial: swingy high-variance mastery curve with huge weakness & crit payoff
     {
         .skill_cap_pct = 58.0,
         .magic_cap_pct = 64.0,
         .heal_cap_pct = 52.0,
         .breath_cap_pct = 52.0,
         .crit_cap_pct = 13.0,
         .spell_crit_bonus_pct = 5,
         .comeback_peak_pct = 22,
         .party_edge_pct = 8,
         .opposed_min_pct = 74,
         .opposed_max_pct = 136,
         .boss_pressure_mult = 1.06,
         .post_table_exp = 1.10,
         .player_growth_pct = 108,
         .enemy_stat_mult = 1.05,
         .enemy_reward_mult = 1.18,
         .item_effect_mult = 1.18,
         .weapon_effect_mult = 1.22,
         .buff_max_bonus_pct = 55.0,
         .debuff_ratio_scale = 0.50,
         .hit_evade_bias_pct = -3,
         .status_hit_bias_pct = 6,
         .stat_leverage_mult = 1.28,
         .regen_mult = 1.10,
         .percent_hp_bonus_pct = 12,
         .enemy_hp_mult = 1.08,
         .enemy_def_mult = 1.04,
         .turn_speed_cap_pct = 32.0,
         .reprisal_bias_pct = 20,
         .spell_crit_dmg_pct = 180,
         .mechanics_rate_mult = 1.15,
         .ap_cost_mult = 0.92,
         .dragon_ap_mult = 0.90,
         .formation_synergy_pct = 16,
         .weakness_mult = 1.26,
         .resistance_pen_pct = 16,
         .status_resist_shift_pct = -5,
     }},
}};

[[nodiscard]] consteval auto BuildScaleCurveProfiles() noexcept
{
    std::array<ScaleCurveProfile, 9> table{};
    for (const auto& entry : kScaleCurveProfileEntries)
    {
        table[static_cast<std::size_t>(entry.curve)] = entry.profile;
    }
    return table;
}

inline constexpr auto kScaleCurveProfiles = BuildScaleCurveProfiles();

[[nodiscard]] constexpr ScaleCurveProfile GetScaleCurveProfile(ScaleCurve curve) noexcept
{
    const auto idx =
        static_cast<std::size_t>(std::clamp(static_cast<int>(curve), 0, kMaxScaleCurve));
    return kScaleCurveProfiles[idx];
}

struct DynamicDifficultyCoupling
{
    std::int32_t growth_bonus_pct = 0;
    double heal_item_mult = 1.0;
    double buff_dt_bonus_pct = 0.0;
    double regen_dt_mult = 1.0;
};

[[nodiscard]] DynamicDifficultyCoupling
EvalDynamicDifficultyCoupling(int world_tier, [[maybe_unused]] int party_avg_level = 1,
                              ScaleCurve curve = ScaleCurve::Balanced) noexcept;

[[nodiscard]] constexpr bool HeroicBoostActive(ScaleCurve curve, bool overdrive_scaling) noexcept
{
    return overdrive_scaling && curve != ScaleCurve::Overdrive;
}

[[nodiscard]] std::int64_t ScalePlayerLevelUpGain(std::int64_t gain, ScaleCurve curve,
                                                  bool overdrive_scaling = false,
                                                  int world_tier = kWorldTierNeutral) noexcept;

[[nodiscard]] constexpr double EffectiveBossPressureMult(ScaleCurve curve,
                                                         bool overdrive_scaling) noexcept
{
    const double base = GetScaleCurveProfile(curve).boss_pressure_mult;
    return HeroicBoostActive(curve, overdrive_scaling) ? (base * kOverdriveBossPressureMult) : base;
}

[[nodiscard]] constexpr int EffectivePartyEdgeForCurve(ScaleCurve curve, std::int32_t setting_pct,
                                                       bool overdrive_scaling) noexcept
{
    if (setting_pct <= 0)
    {
        return 0;
    }
    const int base = GetScaleCurveProfile(curve).party_edge_pct;
    return base + (HeroicBoostActive(curve, overdrive_scaling) ? kOverdrivePartyEdgeBonusPct : 0);
}

struct StageCurveSpec
{
    double knee_early = 0.0;
    double knee_late = 0.0;
    double mid_boost = 0.0;
    double mid_exp = 1.0;
    double late_exp = 1.0;
};

[[nodiscard]] constexpr int AreaPresetOffset(int mode, bool& matched) noexcept
{
    for (const ModeValue& entry : kAreaScalingPresets)
    {
        if (entry.mode == mode)
        {
            matched = true;
            return entry.value;
        }
    }
    matched = false;
    return 0;
}

[[nodiscard]] constexpr int AreaPresetOffset(int mode) noexcept
{
    bool matched = false;
    return AreaPresetOffset(mode, matched);
}

[[nodiscard]] constexpr int EvalDragonTrialTargetLevel(int base_level, int party_avg_level,
                                                       int world_tier) noexcept
{
    if (base_level <= 0 || party_avg_level <= 0)
    {
        return base_level;
    }
    const int tier = std::clamp(world_tier, kWorldTierMin, kWorldTierMax);
    if (tier < kWorldTierNeutral)
    {
        constexpr int kWhelpBaseAllowance = 4;
        const int cap = std::max(1, party_avg_level + kWhelpBaseAllowance + tier);
        return std::clamp(std::min(base_level, cap), 1, kEnemyLevelCap);
    }
    constexpr int kTrialLevelBiasDivisor = 4;
    const int tier_bias = tier / kTrialLevelBiasDivisor;
    const int target = std::max(base_level, party_avg_level + tier_bias);
    return std::clamp(target, 1, kEnemyLevelCap);
}

struct DifficultyScalingState
{
    int mode = kDifficultyModeOff;
    int world_tier = kWorldTierNeutral;
    int director = kDirectorOff;
    int monster_level_scaling = kAreaScalingOff;
    int monster_level_offset = kAreaScalingOffsetDefault;
    int monster_level_target = 0;

    [[nodiscard]] constexpr bool IsActive() const noexcept { return mode != kDifficultyModeOff; }

    [[nodiscard]] constexpr bool IsDragonTrial() const noexcept
    {
        return mode == kDifficultyModeDragonTrial;
    }

    [[nodiscard]] constexpr bool IsEnemyLevel() const noexcept
    {
        return mode == kDifficultyModeEnemyLevel;
    }
};

[[nodiscard]] constexpr DifficultyScalingState
NormalizeDifficultyScalingState(DifficultyScalingState s) noexcept
{
    s.mode = std::clamp(s.mode, kDifficultyModeOff, kMaxDifficultyMode);
    s.world_tier = std::clamp(s.world_tier, kWorldTierMin, kWorldTierMax);
    s.director = std::clamp(s.director, kDirectorOff, kMaxDirectorMode);
    s.monster_level_scaling =
        std::clamp(s.monster_level_scaling, kAreaScalingOff, kAreaScalingCustom);
    s.monster_level_offset =
        std::clamp(s.monster_level_offset, kAreaScalingOffsetMin, kAreaScalingOffsetMax);
    s.monster_level_target =
        std::clamp(s.monster_level_target, kAreaScalingTargetMin, kAreaScalingTargetMax);

    if (s.mode == kDifficultyModeDragonTrial)
    {
        s.monster_level_scaling = kAreaScalingOff;
        return s;
    }
    if (s.mode == kDifficultyModeEnemyLevel)
    {
        s.world_tier = kWorldTierNeutral;
        s.director = kDirectorOff;
        return s;
    }
    if (s.world_tier != kWorldTierNeutral)
    {
        s.mode = kDifficultyModeDragonTrial;
        s.monster_level_scaling = kAreaScalingOff;
        return s;
    }
    if (s.monster_level_scaling > kAreaScalingOff)
    {
        s.mode = kDifficultyModeEnemyLevel;
        s.world_tier = kWorldTierNeutral;
        s.director = kDirectorOff;
        return s;
    }
    if (s.director != kDirectorOff)
    {
        s.mode = kDifficultyModeDragonTrial;
        s.monster_level_scaling = kAreaScalingOff;
        return s;
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState TransitionDifficultyMode(DifficultyScalingState s,
                                                                        int next_mode) noexcept
{
    s.mode = std::clamp(next_mode, kDifficultyModeOff, kMaxDifficultyMode);
    if (s.mode == kDifficultyModeOff)
    {
        s.world_tier = kWorldTierNeutral;
        s.director = kDirectorOff;
        s.monster_level_scaling = kAreaScalingOff;
        return s;
    }
    if (s.mode == kDifficultyModeDragonTrial)
    {
        s.monster_level_scaling = kAreaScalingOff;
        if (s.world_tier == kWorldTierNeutral)
        {
            s.world_tier = 1;
        }
        return s;
    }
    s.world_tier = kWorldTierNeutral;
    s.director = kDirectorOff;
    if (s.monster_level_scaling <= kAreaScalingOff)
    {
        s.monster_level_scaling = kAreaScalingClose;
        s.monster_level_offset = AreaPresetOffset(kAreaScalingClose);
        s.monster_level_target = 0;
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState TransitionDragonTrialTier(DifficultyScalingState s,
                                                                         int tier) noexcept
{
    s.world_tier = std::clamp(tier, kWorldTierMin, kWorldTierMax);
    if (s.world_tier != kWorldTierNeutral)
    {
        s.mode = kDifficultyModeDragonTrial;
        s.monster_level_scaling = kAreaScalingOff;
    }
    else if (s.director == kDirectorOff && s.mode == kDifficultyModeDragonTrial)
    {
        s.mode = kDifficultyModeOff;
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState
TransitionDragonTrialDirector(DifficultyScalingState s, int director) noexcept
{
    s.director = std::clamp(director, kDirectorOff, kMaxDirectorMode);
    if (s.director != kDirectorOff)
    {
        s.mode = kDifficultyModeDragonTrial;
        s.monster_level_scaling = kAreaScalingOff;
    }
    else if (s.world_tier == kWorldTierNeutral && s.mode == kDifficultyModeDragonTrial)
    {
        s.mode = kDifficultyModeOff;
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState TransitionEnemyLevelPreset(DifficultyScalingState s,
                                                                          int preset) noexcept
{
    s.monster_level_scaling = std::clamp(preset, kAreaScalingOff, kAreaScalingCustom);
    if (s.monster_level_scaling > kAreaScalingOff)
    {
        s.mode = kDifficultyModeEnemyLevel;
        s.world_tier = kWorldTierNeutral;
        s.director = kDirectorOff;
    }
    bool is_preset = false;
    const int offset = AreaPresetOffset(s.monster_level_scaling, is_preset);
    if (is_preset)
    {
        s.monster_level_offset = offset;
        s.monster_level_target = 0;
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState TransitionEnemyLevelOffset(DifficultyScalingState s,
                                                                          int offset) noexcept
{
    s.monster_level_offset = std::clamp(offset, kAreaScalingOffsetMin, kAreaScalingOffsetMax);
    if (s.monster_level_scaling != kAreaScalingOff)
    {
        bool is_preset = false;
        const int preset_offset = AreaPresetOffset(s.monster_level_scaling, is_preset);
        if (!is_preset || s.monster_level_target > 0 || s.monster_level_offset != preset_offset)
        {
            s.monster_level_scaling = kAreaScalingCustom;
        }
    }
    return s;
}

[[nodiscard]] constexpr DifficultyScalingState TransitionEnemyLevelTarget(DifficultyScalingState s,
                                                                          int target) noexcept
{
    s.monster_level_target = std::clamp(target, kAreaScalingTargetMin, kAreaScalingTargetMax);
    if (s.monster_level_target > 0 && s.monster_level_scaling != kAreaScalingOff)
    {
        s.monster_level_scaling = kAreaScalingCustom;
    }
    return s;
}

[[nodiscard]] constexpr int AreaScalingDelta(int scaling_mode, int level_offset, int level_target,
                                             int party_avg_level) noexcept
{
    if (scaling_mode <= kAreaScalingOff)
    {
        return 0;
    }
    if (scaling_mode == kAreaScalingCustom)
    {
        if (level_target > 0)
        {
            const std::int64_t diff = static_cast<std::int64_t>(level_target) -
                                      static_cast<std::int64_t>(party_avg_level);
            return static_cast<int>(
                std::clamp<std::int64_t>(diff, kAreaScalingOffsetMin, kAreaScalingOffsetMax));
        }
        return level_offset;
    }
    return AreaPresetOffset(scaling_mode);
}

inline constexpr std::size_t kEncounterSlotCount = 8U;

[[nodiscard]] constexpr std::array<std::uint8_t, kEncounterSlotCount>
ApplySpawnChanceDelta(int delta) noexcept
{
    constexpr int kShrinkStepSlot1 = 3;
    constexpr int kShrinkStepSlot2 = 5;
    constexpr int kShrinkStepRest = 4;
    constexpr int kMaxDeltaMag = 16;
    constexpr int kBoostSlotStart = 3;
    constexpr std::uint8_t kFullChance = 0x10U;
    std::array<std::uint8_t, kEncounterSlotCount> chances = kRetailEncounterSpawnChances;
    chances[0] = kFullChance;
    if (delta < 0)
    {
        // Shrink slots 1..7 smoothly while keeping slot 0 guaranteed (>= 1 enemy).
        const int mag = std::min(-delta, kMaxDeltaMag);
        for (std::size_t i = 1U; i < chances.size(); ++i)
        {
            const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
            int step = kShrinkStepRest;
            if (i == 1U)
            {
                step = kShrinkStepSlot1;
            }
            else if (i == 2U)
            {
                step = kShrinkStepSlot2;
            }
            chances[i] = static_cast<std::uint8_t>(std::clamp(base - (mag * step), 0, 0x10));
        }
        return chances;
    }
    // Positive delta: smoothly boost slots 3..7 up to 0x10 (100% spawn rate).
    const int boost = std::min<int>(delta, kMaxDeltaMag);
    for (std::size_t i = kBoostSlotStart; i < chances.size(); ++i)
    {
        const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
        chances[i] = static_cast<std::uint8_t>(std::clamp(base + (boost * 2), 0, 0x10));
    }
    return chances;
}

[[nodiscard]] constexpr std::array<std::uint8_t, kEncounterSlotCount>
ComputeEncounterSpawnChances(int /*scaling_mode*/, int /*level_offset*/, int /*level_target*/,
                             int /*party_avg_level*/, int world_tier = kWorldTierNeutral,
                             int enemy_pack_scaling = kEnemyPackOff) noexcept
{
    const int pack = std::clamp(enemy_pack_scaling, kEnemyPackOff, kMaxEnemyPackScaling);
    if (pack == kEnemyPackOff)
    {
        return kRetailEncounterSpawnChances;
    }
    const int delta =
        (pack == kEnemyPackAdaptive) ? std::clamp(world_tier, kWorldTierMin, kWorldTierMax) : pack;
    return delta == 0 ? kRetailEncounterSpawnChances : ApplySpawnChanceDelta(delta);
}

[[nodiscard]] constexpr int
ComputeScalingReinforcementCount(int /*scaling_mode*/, int /*level_offset*/, int /*level_target*/,
                                 int /*party_avg_level*/, int world_tier = kWorldTierNeutral,
                                 int enemy_pack_scaling = kEnemyPackOff) noexcept
{
    constexpr int kMaxReinforcementCount = 7;
    const int pack = std::clamp(enemy_pack_scaling, kEnemyPackOff, kMaxEnemyPackScaling);
    if (pack == kEnemyPackOff)
    {
        return 0;
    }
    if (pack == kEnemyPackAdaptive)
    {
        const int wt = std::clamp(world_tier, kWorldTierMin, kWorldTierMax);
        return wt > 0 ? std::min(kEnemyPackSwarm, wt / kWorldTierPosPackDivisor) : 0;
    }
    return std::min(pack, kMaxReinforcementCount);
}

[[nodiscard]] constexpr int FieldRegenPresetPercent(int mode, bool& matched) noexcept
{
    for (const ModeValue& entry : kFieldStepRegenPresets)
    {
        if (entry.mode == mode)
        {
            matched = true;
            return entry.value;
        }
    }
    matched = false;
    return 0;
}

[[nodiscard]] constexpr int FieldRegenModeForPercent(int percent) noexcept
{
    for (const ModeValue& entry : kFieldStepRegenPresets)
    {
        if (entry.value == percent)
        {
            return entry.mode;
        }
    }
    return kFieldStepRegenCustom;
}

[[nodiscard]] constexpr int EffectiveFieldRegenPercent(int mode, int custom_percent) noexcept
{
    if (mode == kFieldStepRegenOff)
    {
        return 0;
    }
    if (mode == kFieldStepRegenCustom)
    {
        return custom_percent;
    }
    bool matched = false;
    const int preset_percent = FieldRegenPresetPercent(mode, matched);
    if (!matched)
    {
        return 0;
    }
    return custom_percent != 0 ? custom_percent : preset_percent;
}

// Overflow-safe pure scaling primitives.
[[nodiscard]] constexpr std::int64_t SoftCap(std::int64_t raw, std::int64_t soft_cap,
                                             std::int32_t post_cap_efficiency_pct = 50,
                                             std::int32_t full = kPercent) noexcept
{
    if (raw <= 0)
    {
        return 0;
    }
    if (full <= 0 || soft_cap <= 0 || raw <= soft_cap || post_cap_efficiency_pct >= full)
    {
        return raw;
    }
    if (post_cap_efficiency_pct <= 0)
    {
        return soft_cap;
    }
    const std::int64_t excess = raw - soft_cap;
    return soft_cap + ((excess * static_cast<std::int64_t>(post_cap_efficiency_pct)) / full);
}

[[nodiscard]] constexpr std::int64_t MultiplyCapped(std::int64_t value, std::int64_t multiplier,
                                                    std::int64_t ceiling) noexcept
{
    if (value <= 0)
    {
        return value;
    }
    if (multiplier <= 0)
    {
        return 0;
    }
    if (multiplier == 1)
    {
        return ceiling > 0 ? std::min(value, ceiling) : value;
    }
    if (ceiling > 0 && value > ceiling / multiplier)
    {
        return ceiling;
    }
    if (value > std::numeric_limits<std::int64_t>::max() / multiplier)
    {
        return ceiling > 0 ? ceiling : std::numeric_limits<std::int64_t>::max();
    }
    const std::int64_t product = value * multiplier;
    return ceiling > 0 ? std::min(product, ceiling) : product;
}

[[nodiscard]] constexpr std::int64_t ScalePercentRound(std::int64_t value, std::int64_t percent,
                                                       std::int64_t ceiling) noexcept
{
    if (value <= 0)
    {
        return value;
    }
    if (percent <= 0)
    {
        return 0;
    }
    if (percent == kPercent)
    {
        return std::min(value, ceiling);
    }
    constexpr std::int64_t kHalf = kPercent / 2;
    if (value > (std::numeric_limits<std::int64_t>::max() - kHalf) / percent)
    {
        return ceiling;
    }
    const std::int64_t scaled = (value * percent + kHalf) / kPercent;
    return scaled > ceiling ? ceiling : scaled;
}

[[nodiscard]] constexpr std::int64_t
ScalePercentRoundPositive(std::int64_t value, std::int64_t percent, std::int64_t ceiling) noexcept
{
    if (value <= 0)
    {
        return value;
    }
    if (percent <= 0)
    {
        return 1;
    }
    const std::int64_t scaled = ScalePercentRound(value, percent, ceiling);
    return scaled < 1 ? 1 : scaled;
}

[[nodiscard]] constexpr std::int32_t PartyEdgePercent(std::int32_t setting_pct) noexcept
{
    if (setting_pct <= 0)
    {
        return 0;
    }
    const std::int64_t mag = static_cast<std::int64_t>(setting_pct);
    constexpr std::int64_t kHalf = kPercent / 2;
    if (mag > (std::numeric_limits<std::int64_t>::max() - kHalf) / kPartyEdgeMaxPct)
    {
        return kPartyEdgeMaxPct;
    }
    const std::int64_t edge = (mag * kPartyEdgeMaxPct + kHalf) / kPercent;
    return static_cast<std::int32_t>(std::min<std::int64_t>(edge, kPartyEdgeMaxPct));
}

[[nodiscard]] constexpr std::int64_t ApplyPartyFactor(std::int64_t sym_val,
                                                      std::int64_t factor) noexcept
{
    if (sym_val <= 0 || factor == kPercent)
    {
        return sym_val;
    }
    if (factor <= 0)
    {
        return 0;
    }
    constexpr std::int64_t kHalf = kPercent / 2;
    if (sym_val > (std::numeric_limits<std::int64_t>::max() - kHalf) / factor)
    {
        return std::numeric_limits<std::int64_t>::max();
    }
    return (sym_val * factor + kHalf) / kPercent;
}

[[nodiscard]] constexpr std::int64_t ApplyPartyEdge(std::int64_t sym_pct, bool is_party,
                                                    std::int32_t setting_pct) noexcept
{
    if (!is_party || sym_pct <= 0)
    {
        return sym_pct;
    }
    const std::int32_t edge = PartyEdgePercent(setting_pct);
    if (edge <= 0)
    {
        return sym_pct;
    }
    return ApplyPartyFactor(sym_pct, kPercent + edge);
}

[[nodiscard]] constexpr std::int64_t ApplyPartyDrainEdge(std::int64_t sym_val, bool is_party,
                                                         std::int32_t setting_pct) noexcept
{
    if (!is_party || sym_val <= 0)
    {
        return sym_val;
    }
    const std::int32_t edge = PartyEdgePercent(setting_pct);
    if (edge <= 0)
    {
        return sym_val;
    }
    return ApplyPartyFactor(sym_val, kPercent - edge);
}

[[nodiscard]] constexpr std::int64_t CombatScalePercent(std::int64_t eff_stat, std::int64_t divisor,
                                                        std::int32_t setting_pct, bool is_party,
                                                        std::int64_t min_sym_pct = 1) noexcept
{
    if (setting_pct == 0 || divisor <= 0)
    {
        return kPercent;
    }
    const std::int64_t wide = static_cast<std::int64_t>(setting_pct);
    const std::int64_t mag = wide < 0 ? -wide : wide;
    const std::int64_t half_div = divisor / 2;
    std::int64_t delta = 0;
    if (eff_stat > 0)
    {
        if (eff_stat > (std::numeric_limits<std::int64_t>::max() - half_div) / mag)
        {
            delta = std::numeric_limits<std::int64_t>::max() / 4;
        }
        else
        {
            delta = (eff_stat * mag + half_div) / divisor;
        }
    }
    const std::int64_t sym_pct = setting_pct > 0
                                     ? (kPercent + delta)
                                     : std::max<std::int64_t>(kPercent - delta, min_sym_pct);
    return ApplyPartyEdge(sym_pct, is_party, setting_pct);
}

// C1-continuous 3-stage progression curve:
//   [0, knee_early]: 1:1 early ramp
//   (knee_early, knee_late]: accelerating quadratic/power-law mid-to-late surge
//   (knee_late, inf): sub-quadratic soft-landing keeping unlocked endgame inside engine caps
[[nodiscard]] double EvalStageCurve(double x, const StageCurveSpec& spec) noexcept;

[[nodiscard]] constexpr StageCurveSpec StatCurveSpec(double soft_cap, ScaleCurve curve) noexcept
{
    constexpr double kStatKneeLateRatio = 1.25;
    constexpr double kDynStatKneeEarlyRatio = 0.35;
    constexpr double kBalStatKneeEarlyRatio = 0.40;
    constexpr double kOverdriveStatMidBoost = 0.28;
    constexpr double kDynStatMidBoost = 0.16;
    constexpr double kBalStatMidBoost = 0.08;
    constexpr double kDynStatMidExp = 1.45;
    constexpr double kBalStatMidExp = 1.35;
    constexpr double kDynStatLateExp = 0.60;
    constexpr double kBalStatLateExp = 0.58;
    const double base = soft_cap > 0.0 ? soft_cap : 200.0;
    if (curve == ScaleCurve::Dynamic || curve == ScaleCurve::Overdrive)
    {
        return StageCurveSpec{
            .knee_early = base * kDynStatKneeEarlyRatio,
            .knee_late = base * kStatKneeLateRatio,
            .mid_boost = curve == ScaleCurve::Overdrive ? kOverdriveStatMidBoost : kDynStatMidBoost,
            .mid_exp = kDynStatMidExp,
            .late_exp = kDynStatLateExp,
        };
    }
    return StageCurveSpec{
        .knee_early = base * kBalStatKneeEarlyRatio,
        .knee_late = base * kStatKneeLateRatio,
        .mid_boost = kBalStatMidBoost,
        .mid_exp = kBalStatMidExp,
        .late_exp = kBalStatLateExp,
    };
}

[[nodiscard]] constexpr StageCurveSpec LevelCurveSpec(ScaleCurve curve) noexcept
{
    constexpr double kDynLvlKneeEarly = 22.0;
    constexpr double kDynLvlKneeLate = 70.0;
    constexpr double kBalLvlKneeEarly = 25.0;
    constexpr double kBalLvlKneeLate = 75.0;
    constexpr double kOverdriveLvlMidBoost = 0.09;
    constexpr double kDynLvlMidBoost = 0.06;
    constexpr double kDynLvlMidExp = 1.35;
    constexpr double kDynLvlLateExp = 0.68;
    if (curve == ScaleCurve::Dynamic || curve == ScaleCurve::Overdrive)
    {
        return StageCurveSpec{
            .knee_early = kDynLvlKneeEarly,
            .knee_late = kDynLvlKneeLate,
            .mid_boost = curve == ScaleCurve::Overdrive ? kOverdriveLvlMidBoost : kDynLvlMidBoost,
            .mid_exp = kDynLvlMidExp,
            .late_exp = kDynLvlLateExp,
        };
    }
    return StageCurveSpec{
        .knee_early = kBalLvlKneeEarly,
        .knee_late = kBalLvlKneeLate,
        .mid_boost = 0.0,
        .mid_exp = 1.0,
        .late_exp = 1.0,
    };
}

[[nodiscard]] std::int64_t EvalEffectiveStat(std::int64_t raw, std::int64_t soft_cap,
                                             ScaleCurve curve) noexcept;

[[nodiscard]] constexpr std::int64_t ApplyPlayerEdge(std::int64_t sym_pct, bool is_party,
                                                     std::int32_t setting_pct,
                                                     std::int32_t extra_edge_pct = 0) noexcept
{
    if (!is_party || sym_pct <= 0)
    {
        return sym_pct;
    }
    const std::int32_t edge =
        PartyEdgePercent(setting_pct) + std::max<std::int32_t>(0, extra_edge_pct);
    if (edge <= 0)
    {
        return sym_pct;
    }
    return ApplyPartyFactor(sym_pct, kPercent + edge);
}

[[nodiscard]] std::int32_t EvalComebackBonusPct(std::int64_t hp, std::int64_t max_hp, bool is_party,
                                                ScaleCurve curve,
                                                bool overdrive_scaling = false) noexcept;

// Fire Emblem style 2RN "True Hit" S-curve: suppresses outlier misses at high % and noise at low %.
[[nodiscard]] constexpr std::int64_t EvalTrueHit2RN(std::int64_t pct) noexcept
{
    const std::int64_t p = std::clamp<std::int64_t>(pct, 0, kPercent);
    if (p <= 50)
    {
        return ((p * p) + 25) / 50;
    }
    const std::int64_t inv = kPercent - p;
    return kPercent - (((inv * inv) + 25) / 50);
}

[[nodiscard]] constexpr std::int64_t EvalTrueHitAboveHalf(std::int64_t pct) noexcept
{
    constexpr std::int64_t kHalfPercent = kPercent / 2;
    const std::int64_t p = std::clamp<std::int64_t>(pct, 0, kPercent);
    return p > kHalfPercent ? EvalTrueHit2RN(p) : p;
}

inline constexpr double kHitAgiScale = 16.0;
inline constexpr double kEvadeAgiScale = 22.0;
inline constexpr double kHitEvadeAgiAnchor = 30.0;
inline constexpr std::int64_t kHitLevelStepDivisor = 4;
inline constexpr std::int64_t kHitLevelDeltaLimit = 5;
inline constexpr std::int64_t kHitEvasionPenaltyCap = 18;
inline constexpr std::int64_t kHitMinPct = 25;
inline constexpr std::int64_t kEvadeMaxPct = 65;
inline constexpr std::int64_t kHitSmoothBonusPct = 0;
inline constexpr std::int64_t kHitLuckyBonusPct = 4;
inline constexpr std::int64_t kEvadeSmoothBonusPct = 0;
inline constexpr std::int64_t kEvadeLuckyBonusPct = 4;
inline constexpr std::int64_t kEvadeOverdriveBonusPct = 3;
inline constexpr std::int64_t kEnemyPhysicalOpposedMaxPct = 100;
inline constexpr std::int64_t kEnemyMagicOpposedMaxPct = 112;
inline constexpr std::int64_t kReviveClassicHitPct = 75;
inline constexpr std::int64_t kStatusIntAnchor = 60;
inline constexpr std::int64_t kStatusIntDeltaScale = 28;
inline constexpr std::int64_t kStatusMinPct = 35;
inline constexpr std::int64_t kStatusMaxPct = 95;
inline constexpr std::int64_t kStatusSmoothBonusPct = 1;
inline constexpr std::int64_t kStatusLuckyBonusPct = 7;
inline constexpr std::int64_t kBuffStepCapPct = 50;
inline constexpr double kBuffOverdriveBonusPct = 10.0;
inline constexpr double kBuffScaleIntHalfK = 180.0;
inline constexpr std::int64_t kDebuffCapNormal = -30;
inline constexpr std::int64_t kDebuffCapBoss = -22;
inline constexpr double kBossDebuffBaseFactor = 0.70;
inline constexpr double kDebuffIntAnchor = 60.0;

enum class HitChanceMode : std::uint8_t
{
    PhysicalOnEnemy = 0,
    EvadeOnParty = 1,
    Revive = 2,
    StatusOrAbility = 3,
    StatChangeDelta = 4,
};

struct HitChanceRequest
{
    std::int64_t raw_accuracy = kPercent;
    std::int64_t atk_agi = 0;
    std::int64_t def_agi = 0;
    std::int64_t def_evasion = 0;
    std::int32_t atk_level = 0;
    std::int32_t def_level = 0;
    bool is_party_attacker = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    ScaleCurve curve = ScaleCurve::Balanced;
};

[[nodiscard]] std::int64_t EvalPhysicalHitChancePct(const HitChanceRequest& req) noexcept;

struct EvadeChanceRequest
{
    std::int64_t raw_evasion = 0;
    std::int64_t atk_agi = 0;
    std::int64_t def_agi = 0;
    std::int64_t atk_accuracy = kPercent;
    bool is_party_defender = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    bool overdrive_scaling = false;
    ScaleCurve curve = ScaleCurve::Balanced;
};

[[nodiscard]] std::int64_t EvalPhysicalEvadeChancePct(const EvadeChanceRequest& req) noexcept;

struct ReviveHitRequest
{
    std::int64_t raw_hit_pct = kReviveClassicHitPct;
    bool is_party_target = true;
    bool modern_rng = false;
    bool lucky_rng = false;
    bool scaling_active = false;
    ScaleCurve curve = ScaleCurve::Balanced;
};

[[nodiscard]] constexpr std::int64_t EvalReviveHitChancePct(const ReviveHitRequest& req) noexcept
{
    if (req.is_party_target && (req.modern_rng || req.lucky_rng || req.scaling_active))
    {
        return kPercent;
    }
    return std::clamp<std::int64_t>(req.raw_hit_pct, 0, kPercent);
}

struct StatusHitRequest
{
    std::int64_t base_hit_pct = kPercent;
    std::int64_t atk_int = 0;
    std::int64_t def_int = 0;
    std::int64_t resistance_pct = kPercent;
    bool same_side_helpful = false;
    bool is_party_caster = false;
    bool modern_rng = false;
    bool lucky_rng = false;
    ScaleCurve curve = ScaleCurve::Balanced;
};

[[nodiscard]] std::int64_t EvalStatusAbilityHitChancePct(const StatusHitRequest& req) noexcept;

struct StatChangeScaleRequest
{
    std::int64_t delta = 0;
    std::int64_t atk_int = 0;
    std::int64_t def_int = 0;
    bool is_party_caster = false;
    bool is_boss_target = false;
    bool overdrive_scaling = false;
    bool scaling_active = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    ScaleCurve curve = ScaleCurve::Balanced;
    int world_tier = kWorldTierNeutral;
};

[[nodiscard]] std::int64_t EvalStatChangeDelta(const StatChangeScaleRequest& req) noexcept;

[[nodiscard]] constexpr double EvalRationalMitigation(double stat, double k_scale) noexcept
{
    if (stat <= 0.0 || k_scale <= 0.0)
    {
        return 0.0;
    }
    return stat / (stat + k_scale);
}

[[nodiscard]] constexpr bool ShouldRouteToHealScaling(OutcomeKind outcome) noexcept
{
    return ScalingSystem::ShouldRouteToHeal(outcome);
}

[[nodiscard]] constexpr std::int32_t ResolvePartyEdgePct(ScaleCurve curve, std::int32_t setting_pct,
                                                         bool overdrive_scaling = false,
                                                         std::int32_t extra_edge_pct = 0,
                                                         std::int32_t comeback_pct = 0) noexcept
{
    if (setting_pct <= 0)
    {
        return 0;
    }
    const std::int32_t total = EffectivePartyEdgeForCurve(curve, setting_pct, overdrive_scaling) +
                               std::max<std::int32_t>(0, extra_edge_pct) +
                               std::max<std::int32_t>(0, comeback_pct);
    return std::min(total, kPartyEdgeHardCapPct);
}

[[nodiscard]] constexpr std::int32_t ResolvePartyEdgePct(const ScalingContext& ctx,
                                                         std::int32_t setting_pct) noexcept
{
    return ResolvePartyEdgePct(ctx.curve, setting_pct, ctx.overdrive_scaling, ctx.extra_edge_pct,
                               ctx.comeback_pct);
}

[[nodiscard]] std::int64_t EvalBoundedStatBonusDelta(std::int64_t raw_stat, std::int64_t soft_cap,
                                                     double max_bonus_pct, double half_k,
                                                     std::int32_t setting_pct, ScaleCurve curve,
                                                     bool overdrive_scaling = false) noexcept;

[[nodiscard]] std::int64_t
EvalBoundedStatBonusPct(std::int64_t raw_stat, std::int64_t soft_cap, double max_bonus_pct,
                        double half_k, std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                        std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                        bool overdrive_scaling = false) noexcept;

[[nodiscard]] std::int64_t
ScaleCombatPercentWithCurve(std::int64_t raw_stat, std::int64_t soft_cap, std::int64_t divisor,
                            std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                            std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                            std::int64_t min_sym_pct = 1, bool overdrive_scaling = false) noexcept;

[[nodiscard]] std::int64_t ScalePowerLaw(std::int64_t value, std::int64_t target_level,
                                         std::int64_t base_level, double exponent,
                                         std::int64_t floor_val, std::int64_t ceiling) noexcept;

[[nodiscard]] std::int64_t ScaleRelativeLevel(std::int64_t value, std::int64_t target_level,
                                              std::int64_t base_level, double exponent,
                                              ScaleCurve /*curve*/, std::int64_t floor_val,
                                              std::int64_t ceiling) noexcept;

// Forward declarations for rate and fixed-point primitives defined below.
[[nodiscard]] constexpr std::int64_t ApplyLearnRatePercent(std::int64_t denom,
                                                           std::int32_t pct) noexcept;
[[nodiscard]] constexpr std::int64_t ApplyEscapeRatePercent(std::int64_t value,
                                                            std::int32_t pct) noexcept;
[[nodiscard]] constexpr std::int64_t ApplyStealRatePercent(std::int64_t value,
                                                           std::int32_t pct) noexcept;
[[nodiscard]] constexpr std::uint64_t StepFixedPointPool(std::uint64_t& acc, std::uint64_t step_fp,
                                                         std::uint64_t scale, std::uint64_t current,
                                                         std::uint64_t max_val, bool healing,
                                                         std::uint64_t drain_floor) noexcept;

// Small composable primitives shared by all 9 typed domain scaling entrypoints.
[[nodiscard]] constexpr std::int64_t AbsDamageClamped(std::int64_t value,
                                                      std::int64_t ceiling) noexcept
{
    return ScalingSystem::AbsClamped(value, ceiling);
}

[[nodiscard]] constexpr std::int64_t ClampScaledResult(std::int64_t value, std::int64_t floor_val,
                                                       std::int64_t ceiling) noexcept
{
    return ScalingSystem::ClampResult(value, floor_val, ceiling);
}

[[nodiscard]] constexpr double EnemyStatExponentForTier(EnemyStatKind kind,
                                                        EnemyEncounterTier tier) noexcept
{
    const EnemyTierExponents e = GetEnemyTierExponents(tier);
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
    default:
        return e.intelligence;
    }
}

[[nodiscard]] constexpr double
BossDragonTrialMult(int tier, bool is_boss, int boss_scaling_mode = kBossScalingTiered) noexcept
{
    return (is_boss && boss_scaling_mode == kBossScalingTiered && tier > kWorldTierNeutral)
               ? (1.0 + (kBossDragonTrialHpBonusPerTier *
                         static_cast<double>(std::min(tier, kWorldTierMax))))
               : 1.0;
}

[[nodiscard]] constexpr double
BossDragonTrialStatMult(int tier, bool is_boss, EnemyStatKind kind,
                        int boss_scaling_mode = kBossScalingTiered) noexcept
{
    if (!is_boss || boss_scaling_mode != kBossScalingTiered || tier <= kWorldTierNeutral)
    {
        return 1.0;
    }
    const auto t = static_cast<double>(std::min(tier, kWorldTierMax));
    if (kind == EnemyStatKind::Hp)
    {
        return 1.0 + (kBossDragonTrialHpBonusPerTier * t);
    }
    if (kind == EnemyStatKind::Power || kind == EnemyStatKind::Intelligence)
    {
        return 1.0 + (kBossDragonTrialOffBonusPerTier * t);
    }
    return 1.0;
}

[[nodiscard]] constexpr double
BossDragonTrialAbilityMult(int tier, bool is_boss,
                           int boss_scaling_mode = kBossScalingTiered) noexcept
{
    return (is_boss && boss_scaling_mode == kBossScalingTiered && tier > kWorldTierNeutral)
               ? (1.0 + (kBossDragonTrialOffBonusPerTier *
                         static_cast<double>(std::min(tier, kWorldTierMax))))
               : 1.0;
}

[[nodiscard]] constexpr std::int64_t EnemyStatCap(EnemyStatKind kind) noexcept
{
    if (kind == EnemyStatKind::Hp)
    {
        return kEnemyHpCap;
    }
    if (kind == EnemyStatKind::Ap)
    {
        return kEnemyApCap;
    }
    return kBattleStatCap;
}

[[nodiscard]] std::int64_t
ScaleEnemyAbilityPower(std::int64_t value, int base_level, int effective_level, int curve, int cap,
                       bool is_boss = false, EnemyEncounterTier tier = EnemyEncounterTier::Normal,
                       int boss_scaling_mode = kBossScalingTiered) noexcept;

[[nodiscard]] constexpr std::int64_t EvalAbilityStatAxis(const CombatStatBlock& stats,
                                                         AbilityStatAxis axis) noexcept
{
    switch (axis)
    {
    case AbilityStatAxis::MaxHp:
        return stats.max_hp / kCoreStatHpDivisor;
    case AbilityStatAxis::MaxAp:
        return stats.max_ap;
    case AbilityStatAxis::Power:
        return stats.power;
    case AbilityStatAxis::Defense:
        return stats.defense;
    case AbilityStatAxis::Agility:
        return stats.agility;
    case AbilityStatAxis::Intelligence:
        return stats.intelligence;
    case AbilityStatAxis::Level:
        return stats.level;
    case AbilityStatAxis::None:
    default:
        return 0;
    }
}

[[nodiscard]] constexpr std::int64_t EvalCompositeStat(const CombatStatBlock& stats,
                                                       AbilityStatAxis primary,
                                                       AbilityStatAxis secondary) noexcept
{
    if (primary == AbilityStatAxis::None && secondary == AbilityStatAxis::None)
    {
        return stats.power + (stats.agility / kSkillAgiHalfDivisor);
    }
    const std::int64_t first = EvalAbilityStatAxis(stats, primary);
    if (secondary == AbilityStatAxis::None || secondary == primary)
    {
        return first;
    }
    return first + (EvalAbilityStatAxis(stats, secondary) / kSkillAgiHalfDivisor);
}

[[nodiscard]] std::int64_t
ApplyPlayerEdgeAndComeback(std::int64_t value, std::int64_t raw_stat, std::int64_t soft_cap,
                           std::int64_t divisor, std::int32_t setting_pct, bool is_party,
                           ScaleCurve curve, std::int32_t extra_edge_pct = 0,
                           std::int32_t comeback_pct = 0, std::int64_t ceiling = kDamageCapUncapped,
                           bool overdrive_scaling = false) noexcept;

[[nodiscard]] std::int64_t EvalCurveFactor(std::int64_t amount, double factor,
                                           std::int64_t ceiling) noexcept;

[[nodiscard]] std::int64_t EvalOpposedFactorPct(std::int64_t atk_stat, std::int64_t def_stat,
                                                std::int32_t scaling_pct,
                                                ScaleCurve curve) noexcept;

[[nodiscard]] std::int64_t EvalTriageUrgencyPct(std::int64_t hp, std::int64_t max_hp) noexcept;

[[nodiscard]] constexpr std::int64_t EvalEncounterDifficultyPct(int /*level_delta*/,
                                                                int extra_pack_count) noexcept
{
    if (extra_pack_count <= 0)
    {
        return kPercent;
    }
    const std::int64_t pack_bonus = std::min<std::int64_t>(
        kDifficultyMaxPct - kPercent,
        static_cast<std::int64_t>(extra_pack_count) * kDifficultyPackStepPct);
    return kPercent + pack_bonus;
}

[[nodiscard]] std::int64_t ApplyOpposedModifier(std::int64_t value, std::int64_t atk_stat,
                                                std::int64_t def_stat, std::int32_t scaling_pct,
                                                ScaleCurve curve, std::int64_t cap) noexcept;

[[nodiscard]] std::int64_t
ScaleBreathValue(std::int64_t value, std::int64_t max_hp, std::int32_t skill_pwr_scaling,
                 std::int32_t magic_int_scaling, bool is_party, ScaleCurve curve,
                 std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                 std::int64_t cap = kDamageCapUncapped, bool overdrive_scaling = false) noexcept;

[[nodiscard]] std::int64_t ScaleConsumablePool(std::int64_t amount, std::int64_t user_int,
                                               std::int64_t target_max_pool,
                                               std::int64_t retail_ref_max,
                                               std::int32_t healing_int_scaling, int curve,
                                               std::int64_t cap = kDamageCapUncapped) noexcept;

[[nodiscard]] std::int64_t ScaleEquipRegen(std::int64_t value, std::int64_t max_hp,
                                           std::int32_t field_regen_pct,
                                           ScaleCurve curve = ScaleCurve::Balanced,
                                           int world_tier = kWorldTierNeutral) noexcept;

[[nodiscard]] std::int64_t ScaleFloorDamage(std::int64_t value, std::int64_t max_hp,
                                            bool enemy_scaling_active) noexcept;

// 1. Enemy stats (HP/AP/Power/Defense/Agility/Intelligence).
struct EnemyStatScaleRequest
{
    std::int64_t value = 0;
    EnemyStatKind kind = EnemyStatKind::Hp;
    int base_level = 0;
    int effective_level = 0;
    int world_tier = kWorldTierNeutral;
    ScaleCurve curve = ScaleCurve::Classic;
    bool at_sentinel = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    bool overdrive_scaling = false;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
};

[[nodiscard]] double WorldTierStatMult(const WorldTierProfile& p, EnemyStatKind kind) noexcept;

[[nodiscard]] constexpr int ResolvePartyAvgLevelForWorldTier(int party_avg_level,
                                                             int effective_level) noexcept
{
    if (party_avg_level > 0)
    {
        return party_avg_level;
    }
    return effective_level > 0 ? effective_level : 1;
}

[[nodiscard]] std::int64_t ScaleEnemyStat(const EnemyStatScaleRequest& req) noexcept;

// 2. Ability damage & drains across all 15 semantic categories.
enum class AbilityScaleCategory : std::uint8_t
{
    PhysicalAttack,
    HybridPhysical,
    MagicAttack,
    Dragon,
    Breath,
    DrainHp,
    DrainAp,
    Heal,
    Revive,
    PercentHp,
    InstantDeath,
    Status,
    StatChange,
    Cleanse,
    Utility,
};

struct AbilityScaleRequest
{
    std::int64_t value = 0;
    AbilityScaleCategory category = AbilityScaleCategory::Utility;
    CombatStatBlock attacker{};
    CombatStatBlock defender{};
    AbilityStatAxis primary_axis = AbilityStatAxis::None;
    AbilityStatAxis secondary_axis = AbilityStatAxis::None;
    std::int32_t magic_int_scaling = 0;
    std::int32_t skill_pwr_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    bool overdrive_scaling = false;
    ScaleCurve curve = ScaleCurve::Classic;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
};

[[nodiscard]] std::int64_t EvalPhysicalDefenderStat(const CombatStatBlock& def) noexcept;

[[nodiscard]] std::int64_t EvalBreathDefenderStat(const CombatStatBlock& def) noexcept;

[[nodiscard]] double
EvalEnemyDomainWorldTierMult(EnemyScalingDomain domain, int world_tier, int party_avg_level,
                             int enemy_effective_level, int max_level, bool is_boss,
                             int boss_scaling_mode,
                             EnemyStatKind stat_kind = EnemyStatKind::Power) noexcept;

[[nodiscard]] std::int64_t ScaleEnemyBaseAbility(const AbilityScaleRequest& req) noexcept;

[[nodiscard]] std::int64_t ScalePartyAbilityByStat(const AbilityScaleRequest& req,
                                                   std::int64_t atk_stat, std::int64_t def_stat,
                                                   std::int64_t soft_cap, double cap_pct,
                                                   double half_k, std::int32_t pct) noexcept;

[[nodiscard]] std::int64_t ApplyEnemyOpposedModifier(std::int64_t value, std::int64_t atk_stat,
                                                     std::int64_t def_stat,
                                                     std::int32_t scaling_pct, ScaleCurve curve,
                                                     std::int64_t cap,
                                                     std::int64_t max_upward_pct) noexcept;

[[nodiscard]] std::int64_t ScaleAbilityDamage(const AbilityScaleRequest& req) noexcept;

// 3. Healing & revive amounts (sign-preserving for Heal vs undead and negative pool deltas).
struct HealScaleRequest
{
    std::int64_t value = 0;
    std::int64_t caster_int = 0;
    std::int64_t target_hp = 0;
    std::int64_t target_max_hp = 0;
    std::int32_t healing_int_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    bool overdrive_scaling = false;
    ScaleCurve curve = ScaleCurve::Classic;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
    bool allow_triage = true;
};

[[nodiscard]] std::int64_t ScaleHealAmount(const HealScaleRequest& req) noexcept;

// 4. Combat items (offensive attack items, HP healing items, AP restore items).
enum class ItemEffectKind : std::uint8_t
{
    Damage,
    HealHp,
    RestoreAp,
};

enum class ItemUseSource : std::uint8_t
{
    Consumable = 0,
    WeaponEffect = 1,
    ArmorEffect = 2,
    AccessoryEffect = 3,
};

struct ItemScaleRequest
{
    std::int64_t value = 0;
    ItemEffectKind kind = ItemEffectKind::Damage;
    ItemUseSource source = ItemUseSource::Consumable;
    std::int64_t user_int = 0;
    std::int64_t user_pwr = 0;
    std::int64_t defender_int = 0;
    std::int64_t target_hp = 0;
    std::int64_t target_max_pool = 0;
    std::int32_t magic_int_scaling = 0;
    std::int32_t healing_int_scaling = 0;
    int enemy_base_level = 0;
    int enemy_effective_level = 0;
    int world_tier = kWorldTierNeutral;
    bool is_party = false;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    bool overdrive_scaling = false;
    ScaleCurve curve = ScaleCurve::Classic;
    std::int32_t extra_edge_pct = 0;
    std::int32_t comeback_pct = 0;
    std::int64_t cap = kDamageCapUncapped;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
};

[[nodiscard]] std::int64_t ScaleItemEffect(const ItemScaleRequest& req) noexcept;

struct SpellCritRequest
{
    std::int32_t base_pct = 0;
    std::int64_t caster_int = 0;
    std::int64_t target_int = 0;
    std::int32_t caster_phys_crit = 0;
    bool is_party = false;
    ScaleCurve curve = ScaleCurve::Classic;
    std::int32_t rng_bonus_pct = 0;
    bool overdrive_scaling = false;
};

[[nodiscard]] std::int32_t EvalSpellCritChancePct(const SpellCritRequest& req) noexcept;

[[nodiscard]] constexpr std::int64_t
ApplySpellCritDamage(std::int64_t damage, std::int64_t cap = kDamageCapUncapped,
                     std::int64_t crit_dmg_pct = kSpellCritDamagePercent) noexcept
{
    if (damage <= 0)
    {
        return damage;
    }
    const std::int64_t ceiling = cap > 0 ? cap : kDamageCapUncapped;
    const std::int64_t pct = crit_dmg_pct > kPercent ? crit_dmg_pct : kSpellCritDamagePercent;
    return ScalePercentRoundPositive(damage, pct, ceiling);
}

// 5. Regeneration & attrition (turn regen, field step regen, equipment regen).
enum class RegenKind : std::uint8_t
{
    Equipment,
    PoolStep,
};

struct RegenScaleRequest
{
    RegenKind kind = RegenKind::Equipment;
    std::int64_t value = 0;
    std::int64_t max_pool = 0;
    std::int32_t percent = 0;
    std::uint64_t current = 0U;
    std::uint64_t step_fp = 0U;
    std::uint64_t fp_scale = kFixedPointScale;
    bool healing = true;
    std::uint64_t drain_floor = 0U;
    std::uint64_t* accumulator = nullptr;
    ScaleCurve curve = ScaleCurve::Balanced;
    int world_tier = kWorldTierNeutral;
};

[[nodiscard]] constexpr std::int64_t ScaleRegenStep(const RegenScaleRequest& req) noexcept
{
    if (req.kind == RegenKind::Equipment)
    {
        return std::is_constant_evaluated() ? req.value
                                            : ScaleEquipRegen(req.value, req.max_pool, req.percent,
                                                              req.curve, req.world_tier);
    }
    if (req.accumulator == nullptr || req.max_pool <= 0)
    {
        return 0;
    }
    return static_cast<std::int64_t>(
        StepFixedPointPool(*req.accumulator, req.step_fp, req.fp_scale, req.current,
                           static_cast<std::uint64_t>(req.max_pool), req.healing, req.drain_floor));
}

// 6. Field hazards (floor/trap damage, softened slightly for party).
struct HazardScaleRequest
{
    std::int64_t value = 0;
    std::int64_t max_hp = 0;
    bool enemy_scaling_active = false;
    bool is_party = true;
    std::int32_t edge_setting_pct = 0;
};

[[nodiscard]] std::int64_t ScaleHazardDamage(const HazardScaleRequest& req) noexcept;

// 7. Rewards (enemy EXP/Zenny, party EXP share, Zenny payout, item count).
enum class RewardKind : std::uint8_t
{
    EnemyExp,
    EnemyZenny,
    ExpShare,
    ZennyPayout,
    ItemCount,
};

struct RewardScaleRequest
{
    RewardKind kind = RewardKind::ExpShare;
    std::int64_t value = 0;
    std::int32_t factor = kPercent;
    int base_level = 0;
    int effective_level = 0;
    int world_tier = kWorldTierNeutral;
    ScaleCurve curve = ScaleCurve::Classic;
    std::int32_t extra_edge_pct = 0;
    std::int64_t ceiling = kSafeRewardCeiling;
    bool is_boss = false;
    EnemyEncounterTier tier = EnemyEncounterTier::Normal;
    int boss_scaling_mode = kBossScalingTiered;
    int party_avg_level = 0;
    int max_level = kMaxLevelRetail;
};

[[nodiscard]] std::int64_t ScaleReward(const RewardScaleRequest& req) noexcept;

// 8. Economy prices (shop buy/sell, inn cost, AP cost, dragon AP cost).
enum class EconomyKind : std::uint8_t
{
    ShopBuy,
    ShopSell,
    InnCost,
    ApCost,
    DragonApCost,
};

struct EconomyScaleRequest
{
    EconomyKind kind = EconomyKind::ShopBuy;
    std::int64_t value = 0;
    std::int32_t percent = kPercent;
    std::int64_t ceiling = kSafeRewardCeiling;
    double curve_mult = 1.0;
};

[[nodiscard]] std::int64_t ScaleEconomyPrice(const EconomyScaleRequest& req) noexcept;

// Pure double factor helpers shared by ScalingSystem::Build*Plan for true single-pass rounding.
[[nodiscard]] double EvalLevelRatioMult(int target_level, int base_level, double exponent) noexcept;

[[nodiscard]] double EvalEnemyAbilityLevelMult(int base_level, int effective_level, bool is_boss,
                                               EnemyEncounterTier tier,
                                               int boss_scaling_mode) noexcept;

[[nodiscard]] double EvalEnemyBaseAbilityMult(const AbilityScaleRequest& req) noexcept;

[[nodiscard]] double EvalAbilityOpposedMult(std::int64_t atk_stat, std::int64_t def_stat,
                                            std::int32_t scaling_pct, ScaleCurve curve,
                                            std::int64_t max_upward_pct = 0) noexcept;

[[nodiscard]] double EvalPercentMult(std::int64_t pct) noexcept;

[[nodiscard]] double EvalPartyAbilityStatMult(const AbilityScaleRequest& req, std::int64_t atk_stat,
                                              std::int64_t soft_cap, double cap_pct, double half_k,
                                              std::int32_t pct) noexcept;

struct AbilityPlanRatios
{
    double stat_mult = 1.0;
    double opposed_mult = 1.0;
};

[[nodiscard]] AbilityPlanRatios EvalPartyPhysRatios(const AbilityScaleRequest& req,
                                                    const ScaleCurveProfile& profile) noexcept;

[[nodiscard]] AbilityPlanRatios EvalPartyBreathRatios(const AbilityScaleRequest& req,
                                                      const ScaleCurveProfile& profile) noexcept;

[[nodiscard]] AbilityPlanRatios EvalPartyDrainHpRatios(const AbilityScaleRequest& req,
                                                       const ScaleCurveProfile& profile) noexcept;

[[nodiscard]] double EvalPartyPercentHpMult(const AbilityScaleRequest& req,
                                            const ScaleCurveProfile& profile) noexcept;

[[nodiscard]] ScalingPlan BuildPartyAbilityPlan(const AbilityScaleRequest& req,
                                                ScalingPlan plan) noexcept;

[[nodiscard]] ScalingPlan BuildEnemyAbilityPlan(const AbilityScaleRequest& req,
                                                ScalingPlan plan) noexcept;

[[nodiscard]] double EvalConsumablePoolMult(const ItemScaleRequest& req,
                                            const ScaleCurveProfile& profile) noexcept;

[[nodiscard]] ScalingPlan BuildConsumableItemPlan(const ItemScaleRequest& req,
                                                  ScalingPlan plan) noexcept;

// 9. Adventure & minigame rates (casino payout, fairy build power, fishing bite chance, etc.).
enum class AdventureKind : std::uint8_t
{
    CasinoPayout,
    FairyBuildPower,
    FishingBiteChance,
    DropChance,
    StealChance,
    LearnChance,
    EscapeChance,
};

struct AdventureScaleRequest
{
    AdventureKind kind = AdventureKind::CasinoPayout;
    std::int64_t value = 0;
    std::int32_t factor = 1;
    std::int64_t ceiling = kSafeRewardCeiling;
};

[[nodiscard]] constexpr std::int64_t ScaleAdventureRate(const AdventureScaleRequest& req) noexcept
{
    switch (req.kind)
    {
    case AdventureKind::CasinoPayout:
        return (req.value <= 0 || req.factor == 1)
                   ? req.value
                   : MultiplyCapped(req.value, req.factor, req.ceiling);
    case AdventureKind::FairyBuildPower:
        return (req.value <= 0 || req.factor <= 1)
                   ? req.value
                   : MultiplyCapped(req.value, req.factor, req.ceiling);
    case AdventureKind::FishingBiteChance:
        if (req.value <= 0 || req.factor == 1)
        {
            return req.value;
        }
        return req.factor <= 0
                   ? 0
                   : ClampScaledResult(MultiplyCapped(req.value, req.factor, kFishingBiteChanceMax),
                                       0, kFishingBiteChanceMax);
    case AdventureKind::DropChance:
        return MultiplyCapped(req.value, req.factor, kChanceCeiling);
    case AdventureKind::StealChance:
        return ApplyStealRatePercent(req.value, req.factor);
    case AdventureKind::LearnChance:
        return ApplyLearnRatePercent(req.value, req.factor);
    case AdventureKind::EscapeChance:
    default:
        return ApplyEscapeRatePercent(req.value, req.factor);
    }
}

[[nodiscard]] std::uint32_t EvalPostTableExp(int row_index, int vanilla_rows, std::uint64_t base,
                                             std::uint64_t step, std::uint64_t ceiling,
                                             ScaleCurve curve) noexcept;

// Composable probability and bad-luck protection (PRD / BLP) primitives.
[[nodiscard]] constexpr std::int32_t EvalPityThreshold(std::int32_t base_chance,
                                                       std::int32_t ceiling, std::int32_t misses,
                                                       std::int32_t step,
                                                       std::int32_t max_misses) noexcept
{
    if (ceiling <= 0)
    {
        return 0;
    }
    const std::int32_t base = std::clamp(base_chance, 0, ceiling);
    if (max_misses <= 0 || misses <= 0)
    {
        return base;
    }
    if (misses >= max_misses)
    {
        return ceiling;
    }
    if (step <= 0)
    {
        return base;
    }
    const std::int64_t adjusted =
        static_cast<std::int64_t>(base) + (static_cast<std::int64_t>(misses) * step);
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(adjusted, 0, ceiling));
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomSchedule(std::int64_t denom, int attempts,
                                                            int guarantee_attempts,
                                                            std::int64_t start,
                                                            int max_shift) noexcept
{
    if (denom <= 1)
    {
        return denom;
    }
    if (attempts >= guarantee_attempts)
    {
        return 1;
    }
    const std::int64_t shifted = start >> std::clamp(attempts, 0, max_shift);
    return std::max<std::int64_t>(1, shifted);
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomSmooth(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(denom, std::max<std::int64_t>(1, ((denom * 2) + 2) / 3));
    return EvalLearnDenomSchedule(denom, attempts, 4, start, 7);
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomPity(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 1) / 2), 8);
    return EvalLearnDenomSchedule(denom, attempts, 3, start, 3);
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomFast(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 3) / 4), 4);
    return EvalLearnDenomSchedule(denom, attempts, 2, start, 2);
}

// Clamped to 1..255 so HOOK_LEARN_ROLL_CHECK's ((RANDOM_MOD(d) & 0xFFU) == 0) never wraps/stalls.
[[nodiscard]] constexpr std::int64_t ApplyLearnRatePercent(std::int64_t denom,
                                                           std::int32_t pct) noexcept
{
    if (pct <= 0)
    {
        return 0;
    }
    if (pct == kPercent)
    {
        return denom <= 0 ? 0 : std::clamp<std::int64_t>(denom, 1, 255);
    }
    const std::int64_t wide = static_cast<std::int64_t>(pct);
    if (denom <= 0)
    {
        return 0;
    }
    const std::int64_t half = wide / 2;
    const std::int64_t num = denom > (std::numeric_limits<std::int64_t>::max() - half) / kPercent
                                 ? std::numeric_limits<std::int64_t>::max()
                                 : ((denom * kPercent) + half);
    return std::clamp<std::int64_t>(num / wide, 1, 255);
}

[[nodiscard]] constexpr std::int64_t ApplyEscapeRatePercent(std::int64_t value,
                                                            std::int32_t pct) noexcept
{
    if (pct <= 0)
    {
        return -1;
    }
    if (pct == kPercent)
    {
        return value;
    }
    return ScalePercentRound(value, pct, kEscapeCeiling);
}

[[nodiscard]] constexpr std::int64_t ApplyStealRatePercent(std::int64_t value,
                                                           std::int32_t pct) noexcept
{
    if (pct <= 0)
    {
        return 0;
    }
    if (pct == kPercent)
    {
        return value;
    }
    return ScalePercentRound(value, pct, kStealCeiling);
}

[[nodiscard]] constexpr std::uint64_t StepFixedPointPool(std::uint64_t& acc, std::uint64_t step_fp,
                                                         std::uint64_t scale, std::uint64_t current,
                                                         std::uint64_t max_val, bool healing,
                                                         std::uint64_t drain_floor) noexcept
{
    if (scale == 0U || max_val == 0U || (healing && current >= max_val) ||
        (!healing && current <= drain_floor))
    {
        acc = 0U;
        return 0U;
    }
    std::uint64_t delta = (acc / scale) + (step_fp / scale);
    std::uint64_t rem = (acc % scale) + (step_fp % scale);
    if (rem >= scale)
    {
        ++delta;
        rem -= scale;
    }
    acc = rem;
    const std::uint64_t room = healing ? (max_val - current) : (current - drain_floor);
    return std::min(delta, room);
}

// Exact x2 fixed-point octave-bracket harmonic Bresenham cadence across g_RouteSpeedScale[1..5].
[[nodiscard]] constexpr int SelectHarmonicSpeedIndex(int base_idx, int speed_pct, int& accum,
                                                     int min_idx = 1, int max_idx = 5) noexcept
{
    if (speed_pct == kPercent)
    {
        return base_idx;
    }
    const auto idx_pct_x2 = [base_idx](int idx) constexpr noexcept -> std::int64_t
    {
        const int shift = idx - base_idx;
        constexpr std::int64_t kBaseX2 = kPercent * 2;
        return shift >= 0 ? (kBaseX2 << shift) : (kBaseX2 >> (-shift));
    };
    const std::int64_t s = static_cast<std::int64_t>(speed_pct) * 2;
    const std::int64_t min_pct_x2 = idx_pct_x2(min_idx);
    const std::int64_t max_pct_x2 = idx_pct_x2(max_idx);
    if (s <= min_pct_x2)
    {
        return min_idx;
    }
    if (s >= max_pct_x2)
    {
        return max_idx;
    }
    int lo_idx = min_idx;
    std::int64_t lo_x2 = min_pct_x2;
    while (lo_idx + 1 < max_idx && lo_x2 * 2 <= s)
    {
        ++lo_idx;
        lo_x2 *= 2;
    }
    const int hi_idx = lo_idx + 1;
    if (s == lo_x2)
    {
        return lo_idx;
    }
    const std::int64_t next_acc = static_cast<std::int64_t>(accum) + (2 * (s - lo_x2));
    if (next_acc >= s)
    {
        accum = static_cast<int>(next_acc - s);
        return hi_idx;
    }
    accum = static_cast<int>(next_acc);
    return lo_idx;
}

// Exact retail 8-step damage variance table (g_BattleDamageVariance in battle_damage_rules.c).
inline constexpr std::array<std::int16_t, 8> kRetailDamageVariance = {
    0x55, 0x5A, 0x5F, 0x64, 0x69, 0x6E, 0x73, 0x78,
};
inline constexpr std::size_t kRetailDamageVarianceMask = 7U;
inline constexpr std::uint32_t kRetailNeutralVarianceIndex = 3U;
inline constexpr std::int64_t kRetailDamageScaleShift = 8;
inline constexpr std::int64_t kRetailMagicDefDivisor = 5;
inline constexpr std::int64_t kRetailMagicDefFloorPct = 50;
inline constexpr std::int64_t kRetailMagicScaleDenom = 10000;

[[nodiscard]] constexpr std::int64_t
ComposeScaleMultipliers(std::int64_t base, std::int64_t mult_pct_a, std::int64_t mult_pct_b,
                        std::int64_t cap = kDamageCapUncapped) noexcept
{
    if (base <= 0)
    {
        return base;
    }
    const std::int64_t step_a = ScalePercentRoundPositive(base, mult_pct_a, cap);
    return ScalePercentRoundPositive(step_a, mult_pct_b, cap);
}

[[nodiscard]] constexpr std::int64_t EvalRetailDamageVariance(std::int64_t damage,
                                                              std::uint32_t roll_index) noexcept
{
    const std::int64_t factor =
        kRetailDamageVariance[static_cast<std::size_t>(roll_index) & kRetailDamageVarianceMask];
    return (damage * factor) / kPercent;
}

[[nodiscard]] constexpr std::int64_t
EvalRetailPhysicalDamage(std::int64_t attacker_pwr, std::int64_t defender_def,
                         std::uint32_t roll_index = kRetailNeutralVarianceIndex,
                         int element_mod_pct = kPercent, bool low_bit_bonus = false) noexcept
{
    constexpr std::int64_t kScaleBase = 0x100;
    constexpr std::int64_t kScaleStepDiv = 0x3E800;
    constexpr std::int64_t kScaleStepShift = 17;
    constexpr std::int64_t kScaleMin = 0xCD;
    constexpr std::int64_t kHalfByte = 0x80;
    constexpr std::int64_t kByteMask = 0xFF;
    constexpr std::array<std::int64_t, 8> kPhysMul = {218, 230, 243, 256, 269, 282, 294, 307};

    std::int64_t dmg = std::max<std::int64_t>(0, attacker_pwr - defender_def);
    if (low_bit_bonus)
    {
        dmg += 1;
    }
    std::int64_t fixed = dmg << kRetailDamageScaleShift;
    std::int64_t value =
        (kScaleBase - ((fixed / kScaleStepDiv) << kScaleStepShift)) >> kRetailDamageScaleShift;
    value = std::max(value, kScaleMin);
    const std::int64_t mul =
        kPhysMul[static_cast<std::size_t>(roll_index) & kRetailDamageVarianceMask];
    fixed = (((fixed * value) >> kRetailDamageScaleShift) * mul) >> kRetailDamageScaleShift;
    if (element_mod_pct != kPercent)
    {
        fixed = (fixed * element_mod_pct) / kPercent;
    }
    if ((fixed & kByteMask) >= kHalfByte)
    {
        fixed += kScaleBase;
    }
    return fixed >> kRetailDamageScaleShift;
}

[[nodiscard]] constexpr std::int64_t
EvalRetailMagicDamage(std::int64_t base_value, std::int64_t attacker_int, std::int64_t defender_int,
                      std::uint32_t roll_index = kRetailNeutralVarianceIndex,
                      int element_mod_pct = kPercent) noexcept
{
    if (base_value <= 0)
    {
        return 0;
    }
    const std::int64_t scale = (std::max<std::int64_t>(0, attacker_int) + kPercent) * kPercent;
    std::int64_t damage = (base_value * scale) / kPercent;
    const std::int64_t def_mult = std::max<std::int64_t>(
        kRetailMagicDefFloorPct,
        kPercent - (std::max<std::int64_t>(0, defender_int) / kRetailMagicDefDivisor));
    damage = (damage * def_mult) / kPercent;
    damage = (damage * element_mod_pct) / kPercent;
    const std::int64_t var =
        kRetailDamageVariance[static_cast<std::size_t>(roll_index) & kRetailDamageVarianceMask];
    return (damage * var) / kRetailMagicScaleDenom;
}

enum class FormationBonusKind : std::uint8_t
{
    Offense = 0,
    Defense = 1,
    Magic = 2,
    Heal = 3,
    Regen = 4,
};

enum class BattleFormationId : std::uint8_t
{
    Normal = 0,
    Attack = 1,
    Defense = 2,
    Chain = 3,
    Magic = 4,
    Refuge = 5,
};

[[nodiscard]] constexpr std::int32_t
EvalFormationBonusDelta(int formation, int slot, FormationBonusKind kind, std::int32_t syn) noexcept
{
    struct FormationBonusRule
    {
        BattleFormationId formation;
        int required_slot;
        FormationBonusKind kind;
        bool use_half;
        bool negative;
    };

    constexpr int kAnySlot = -1;
    constexpr int kRefugeRegenSlot = 2;
    constexpr int kPercentHalf = 50;
    constexpr std::array<FormationBonusRule, 6> kRules = {{
        {BattleFormationId::Attack, 0, FormationBonusKind::Offense, false, false},
        {BattleFormationId::Defense, kAnySlot, FormationBonusKind::Defense, true, true},
        {BattleFormationId::Chain, kAnySlot, FormationBonusKind::Offense, true, false},
        {BattleFormationId::Magic, kAnySlot, FormationBonusKind::Magic, false, false},
        {BattleFormationId::Refuge, kRefugeRegenSlot, FormationBonusKind::Heal, false, false},
        {BattleFormationId::Refuge, kRefugeRegenSlot, FormationBonusKind::Regen, false, false},
    }};
    const std::int32_t half = std::max<std::int32_t>(1, syn / 2);
    for (const FormationBonusRule& rule : kRules)
    {
        if (static_cast<int>(rule.formation) != formation || rule.kind != kind)
        {
            continue;
        }
        if (rule.required_slot != kAnySlot && rule.required_slot != slot)
        {
            continue;
        }
        const std::int32_t mag = rule.use_half ? half : syn;
        return rule.negative ? -std::min<std::int32_t>(mag, kPercentHalf) : mag;
    }
    return 0;
}

[[nodiscard]] constexpr std::int64_t EvalFormationCurveBonusPct(int formation, int slot,
                                                                bool is_party,
                                                                FormationBonusKind kind,
                                                                ScaleCurve curve) noexcept
{
    if (!is_party || curve == ScaleCurve::Classic || formation <= 0)
    {
        return kPercent;
    }
    const std::int32_t syn = GetScaleCurveProfile(curve).formation_synergy_pct;
    return (syn > 0) ? (kPercent + EvalFormationBonusDelta(formation, slot, kind, syn)) : kPercent;
}

[[nodiscard]] constexpr std::int64_t
ScaleElementResistanceRate(std::int64_t rate, std::uint16_t element_mask, bool is_party_target,
                           bool is_boss_target, ScaleCurve curve) noexcept
{
    constexpr std::uint16_t kElemDeathBit = 1U << 8U;
    if (curve == ScaleCurve::Classic || rate <= 0 || rate >= kPercent ||
        (is_boss_target && (element_mask & kElemDeathBit) != 0U))
    {
        return rate;
    }
    const std::int32_t shift = GetScaleCurveProfile(curve).status_resist_shift_pct;
    if (shift == 0)
    {
        return rate;
    }
    const std::int64_t delta = is_party_target ? -shift : shift;
    return std::clamp<std::int64_t>(rate + delta, 1, kPercent);
}

[[nodiscard]] std::int64_t EvalElementalPropertyScalePct(std::int64_t element_dmg_mod,
                                                         bool is_party_attacker,
                                                         bool is_undead_target,
                                                         bool is_dragon_action,
                                                         ScaleCurve curve) noexcept;

inline constexpr int kDirectorCooldownBattles = 2;
inline constexpr int kDirectorStompTurnsMax = 3;
inline constexpr int kDirectorStompHpMinPct = 75;
inline constexpr int kDirectorGruelingTurnsMin = 10;
inline constexpr int kDirectorGruelingHpMaxPct = 25;
inline constexpr int kDirectorGruelingKoMin = 2;
inline constexpr int kDirectorGruelingStreakThreshold = 2;
inline constexpr int kDirectorStompStreakGentle = 4;
inline constexpr int kDirectorStompStreakStandard = 3;
inline constexpr int kDirectorStompStreakAggressive = 2;

enum class DragonApTurnPhase : std::uint8_t
{
    Idle = 0,
    Handled = 1,
    Reverted = 2,
};

struct DragonApResolution
{
    std::int64_t upkeep_cost = 0;
    bool clear_regen_acc = false;
};

struct DragonApRegenConsumeResult
{
    bool handled = false;
    bool clear_regen_acc = false;
    std::int64_t value = 0;
};

struct DragonApTurnState
{
    DragonApTurnPhase phase = DragonApTurnPhase::Idle;
    std::int32_t round = -1;
    std::int64_t deferred_regen = 0;

    constexpr void Reset() noexcept
    {
        phase = DragonApTurnPhase::Idle;
        round = -1;
        deferred_regen = 0;
    }

    constexpr void OnReverted(std::int32_t current_round) noexcept
    {
        phase = DragonApTurnPhase::Reverted;
        round = current_round;
        deferred_regen = 0;
    }

    constexpr DragonApResolution ResolveUpkeep(std::int32_t current_round, std::int64_t cur_ap,
                                               std::int64_t base_upkeep,
                                               std::int64_t ap_delta) noexcept
    {
        phase = DragonApTurnPhase::Handled;
        round = current_round;
        deferred_regen = 0;
        if (ap_delta > 0)
        {
            const std::int64_t effective = base_upkeep + ap_delta;
            if (cur_ap < effective)
            {
                phase = DragonApTurnPhase::Reverted;
                return {.upkeep_cost = effective, .clear_regen_acc = true};
            }
            return {.upkeep_cost = effective, .clear_regen_acc = false};
        }
        if (ap_delta < 0)
        {
            if (cur_ap < base_upkeep)
            {
                phase = DragonApTurnPhase::Reverted;
                return {.upkeep_cost = base_upkeep, .clear_regen_acc = true};
            }
            const std::int64_t net = base_upkeep + ap_delta;
            if (net > 0)
            {
                return {.upkeep_cost = net, .clear_regen_acc = false};
            }
            deferred_regen = net;
            return {.upkeep_cost = 0, .clear_regen_acc = false};
        }
        return {.upkeep_cost = base_upkeep, .clear_regen_acc = false};
    }

    constexpr DragonApRegenConsumeResult
    ConsumeRegenHook(std::int32_t current_round, bool mid_revert, std::int64_t base_value) noexcept
    {
        if (mid_revert || (phase == DragonApTurnPhase::Reverted && round == current_round))
        {
            return {.handled = true, .clear_regen_acc = true, .value = base_value};
        }
        if (phase == DragonApTurnPhase::Handled && round == current_round)
        {
            const std::int64_t deferred = deferred_regen;
            deferred_regen = 0;
            return {.handled = true, .clear_regen_acc = false, .value = base_value + deferred};
        }
        return {.handled = false, .clear_regen_acc = false, .value = base_value};
    }
};

enum class DirectorPhase : std::uint8_t
{
    Disabled = 0,
    Calibrating = 1,
    Steady = 2,
    Escalating = 3,
    Relief = 4,
    Cooldown = 5,
};

struct DirectorBattleSample
{
    int turns = 0;
    int avg_party_hp_pct = kPercent;
    int ko_count = 0;
    bool party_wiped = false;
    bool escaped_struggle = false;
    bool is_boss = false;
    bool is_scripted = false;
};

struct DragonTrialDirectorState
{
    DirectorPhase phase = DirectorPhase::Disabled;
    int baseline_tier = kWorldTierNeutral;
    int active_tier = kWorldTierNeutral;
    int stomp_streak = 0;
    int struggle_streak = 0;
    int cooldown_battles = 0;
    int tension = 0;
};

[[nodiscard]] constexpr int DirectorMaxDrift(int mode) noexcept
{
    switch (mode)
    {
    case kDirectorGentle:
        return 2;
    case kDirectorStandard:
        return 3;
    case kDirectorAggressive:
        return 4;
    default:
        return 0;
    }
}

[[nodiscard]] constexpr int DirectorEscalateThreshold(int mode) noexcept
{
    constexpr int kGentleTension = 120;
    constexpr int kStandardTension = 90;
    constexpr int kAggressiveTension = 60;
    switch (mode)
    {
    case kDirectorGentle:
        return kGentleTension;
    case kDirectorStandard:
        return kStandardTension;
    case kDirectorAggressive:
        return kAggressiveTension;
    default:
        return kGentleTension;
    }
}

[[nodiscard]] constexpr int DirectorStompThreshold(int mode) noexcept
{
    switch (mode)
    {
    case kDirectorGentle:
        return kDirectorStompStreakGentle;
    case kDirectorStandard:
        return kDirectorStompStreakStandard;
    case kDirectorAggressive:
        return kDirectorStompStreakAggressive;
    default:
        return kDirectorStompStreakGentle;
    }
}

constexpr void ResetDirectorDisabled(DragonTrialDirectorState& state) noexcept
{
    state.active_tier = std::clamp(state.baseline_tier, kWorldTierMin, kWorldTierMax);
    state.phase = DirectorPhase::Disabled;
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.cooldown_battles = 0;
    state.tension = 0;
}

constexpr void EnterDirectorShift(DragonTrialDirectorState& state, int mode, int delta,
                                  DirectorPhase shift_phase) noexcept
{
    const int drift = DirectorMaxDrift(mode);
    const int min_tier =
        drift > 0 ? std::max(kWorldTierMin, state.baseline_tier - drift) : kWorldTierMin;
    const int max_tier =
        drift > 0 ? std::min(kWorldTierMax, state.baseline_tier + drift) : kWorldTierMax;
    state.active_tier = std::clamp(state.active_tier + delta, min_tier, max_tier);
    state.phase = shift_phase;
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.tension = 0;
    state.cooldown_battles = kDirectorCooldownBattles;
}

constexpr void EnterDirectorShift(DragonTrialDirectorState& state, int delta,
                                  DirectorPhase shift_phase) noexcept
{
    EnterDirectorShift(state, kDirectorOff, delta, shift_phase);
}

[[nodiscard]] constexpr bool IsCleanStompSample(const DirectorBattleSample& sample) noexcept
{
    return sample.turns <= kDirectorStompTurnsMax &&
           sample.avg_party_hp_pct >= kDirectorStompHpMinPct && sample.ko_count == 0 &&
           !sample.party_wiped;
}

[[nodiscard]] constexpr bool IsGruelingWinSample(const DirectorBattleSample& sample) noexcept
{
    constexpr int kDirectorBossGruelingTurnsMin = 16;
    const int turns_limit =
        sample.is_boss ? kDirectorBossGruelingTurnsMin : kDirectorGruelingTurnsMin;
    return sample.ko_count >= kDirectorGruelingKoMin ||
           sample.avg_party_hp_pct < kDirectorGruelingHpMaxPct || sample.turns >= turns_limit;
}

[[nodiscard]] constexpr int EvalDirectorBattleDelta(const DirectorBattleSample& sample) noexcept
{
    constexpr int kStrongStompDelta = 30;
    constexpr int kCleanWinDelta = 20;
    constexpr int kGruelingDelta = -30;
    constexpr int kStrainDelta = -15;
    constexpr int kCleanWinTurnsMax = 5;
    constexpr int kCleanWinHpMinPct = 80;
    constexpr int kStrainHpMaxPct = 45;
    if (IsCleanStompSample(sample))
    {
        return kStrongStompDelta;
    }
    if (sample.turns <= kCleanWinTurnsMax && sample.avg_party_hp_pct >= kCleanWinHpMinPct &&
        sample.ko_count == 0 && !sample.party_wiped)
    {
        return kCleanWinDelta;
    }
    if (IsGruelingWinSample(sample))
    {
        return kGruelingDelta;
    }
    if (sample.ko_count == 1 || sample.avg_party_hp_pct < kStrainHpMaxPct)
    {
        return kStrainDelta;
    }
    return 0;
}

constexpr void ApplyDirectorBattleOutcome(DragonTrialDirectorState& state, int mode,
                                          const DirectorBattleSample& sample) noexcept
{
    constexpr int kDirectorReliefThreshold = -60;
    if (sample.party_wiped || sample.escaped_struggle)
    {
        EnterDirectorShift(state, mode, -1, DirectorPhase::Relief);
        return;
    }
    const int delta = EvalDirectorBattleDelta(sample);
    if (delta > 0)
    {
        state.struggle_streak = 0;
        if (IsCleanStompSample(sample))
        {
            ++state.stomp_streak;
        }
        state.tension = std::max(0, state.tension) + delta;
        if (state.tension >= DirectorEscalateThreshold(mode) ||
            state.stomp_streak >= DirectorStompThreshold(mode))
        {
            EnterDirectorShift(state, mode, 1, DirectorPhase::Escalating);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    if (delta < 0)
    {
        state.stomp_streak = 0;
        if (IsGruelingWinSample(sample))
        {
            ++state.struggle_streak;
        }
        state.tension = std::min(0, state.tension) + delta;
        if (state.tension <= kDirectorReliefThreshold ||
            state.struggle_streak >= kDirectorGruelingStreakThreshold)
        {
            EnterDirectorShift(state, mode, -1, DirectorPhase::Relief);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.tension /= 2;
    state.phase = DirectorPhase::Steady;
}

constexpr void StepDragonTrialDirector(DragonTrialDirectorState& state, int mode,
                                       const DirectorBattleSample& sample) noexcept
{
    if (mode <= kDirectorOff || mode > kMaxDirectorMode)
    {
        ResetDirectorDisabled(state);
        return;
    }
    if (sample.is_scripted)
    {
        return;
    }
    if (state.phase == DirectorPhase::Disabled)
    {
        state.active_tier = std::clamp(state.baseline_tier, kWorldTierMin, kWorldTierMax);
        state.phase = DirectorPhase::Calibrating;
    }
    if (state.cooldown_battles > 0)
    {
        --state.cooldown_battles;
        state.phase =
            (state.cooldown_battles == 0) ? DirectorPhase::Steady : DirectorPhase::Cooldown;
        return;
    }
    ApplyDirectorBattleOutcome(state, mode, sample);
}

} // namespace runtime::detail
