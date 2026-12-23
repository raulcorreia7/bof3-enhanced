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

inline constexpr int kEnemyPackOff = 0;
inline constexpr int kEnemyPackSubtle = 1;
inline constexpr int kEnemyPackBalanced = 2;
inline constexpr int kEnemyPackSwarm = 3;
inline constexpr int kEnemyPackAdaptive = 4;
inline constexpr int kEnemyPackDefault = kEnemyPackOff;
inline constexpr int kMaxEnemyPackScaling = 4;

inline constexpr int kDifficultyModeOff = 0;
inline constexpr int kDifficultyModeDragonTrial = 1;
inline constexpr int kDifficultyModeEnemyLevel = 2;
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

inline constexpr std::array<EnemyEncounterTier, 56> kEncounterTierTable = {{
    EnemyEncounterTier::Normal, // 0: RANDOM
    EnemyEncounterTier::ScriptedEvent, // 1: GARY_MOGU
    EnemyEncounterTier::ScriptedEvent, // 2: NUE_MOUNT_GLAUS
    EnemyEncounterTier::MajorBoss, // 3: NUE_CAVE
    EnemyEncounterTier::Normal, // 4: MINER_ENGINEER
    EnemyEncounterTier::Normal, // 5: ENGINEER_FOREMAN
    EnemyEncounterTier::Normal, // 6: MINER_FOREMAN
    EnemyEncounterTier::MiniBoss, // 7: WORKER_OPERATOR
    EnemyEncounterTier::MiniBoss, // 8: TORAST
    EnemyEncounterTier::MiniBoss, // 9: KASSEN
    EnemyEncounterTier::MiniBoss, // 10: GALTEL
    EnemyEncounterTier::MiniBoss, // 11: DOKSEN
    EnemyEncounterTier::MajorBoss, // 12: AMALGAM
    EnemyEncounterTier::ScriptedEvent, // 13: BALIO_SUNDER_CAPTURE
    EnemyEncounterTier::MiniBoss, // 14: ROCKY
    EnemyEncounterTier::MiniBoss, // 15: POOCH
    EnemyEncounterTier::MajorBoss, // 16: BALIO_SUNDER_RESCUE
    EnemyEncounterTier::MajorBoss, // 17: MUTANT
    EnemyEncounterTier::MiniBoss, // 18: CONTEST_CLAW
    EnemyEncounterTier::MiniBoss, // 19: CONTEST_CAWER
    EnemyEncounterTier::MiniBoss, // 20: CONTEST_PATRIO
    EnemyEncounterTier::MajorBoss, // 21: CONTEST_EMITAI
    EnemyEncounterTier::MajorBoss, // 22: CONTEST_GARR
    EnemyEncounterTier::MiniBoss, // 23: BULLY
    EnemyEncounterTier::MajorBoss, // 24: STALLION
    EnemyEncounterTier::ScriptedEvent, // 25: BEYD_TRAINING_1
    EnemyEncounterTier::ScriptedEvent, // 26: BEYD_TRAINING_2
    EnemyEncounterTier::MiniBoss, // 27: BEYD_ZIG_DUEL
    EnemyEncounterTier::MajorBoss, // 28: GAZER
    EnemyEncounterTier::MajorBoss, // 29: DOLPHIN
    EnemyEncounterTier::MajorBoss, // 30: GISSHAN
    EnemyEncounterTier::MajorBoss, // 31: GARR_ANGEL_TOWER
    EnemyEncounterTier::MajorBoss, // 32: DRAGON_ZOMBIE
    EnemyEncounterTier::MajorBoss, // 33: WERETIGER
    EnemyEncounterTier::MajorBoss, // 34: MIKBA
    EnemyEncounterTier::MajorBoss, // 35: GAIST
    EnemyEncounterTier::MajorBoss, // 36: ANGLER
    EnemyEncounterTier::MajorBoss, // 37: ELDER
    EnemyEncounterTier::MajorBoss, // 38: AMMONITE
    EnemyEncounterTier::MiniBoss, // 39: SAMPLE_1
    EnemyEncounterTier::MiniBoss, // 40: SAMPLE_2
    EnemyEncounterTier::MiniBoss, // 41: SAMPLE_3
    EnemyEncounterTier::MiniBoss, // 42: SAMPLE_4
    EnemyEncounterTier::MiniBoss, // 43: SAMPLE_5
    EnemyEncounterTier::MiniBoss, // 44: SAMPLE_6
    EnemyEncounterTier::MiniBoss, // 45: SAMPLE_7
    EnemyEncounterTier::MiniBoss, // 46: SAMPLE_8
    EnemyEncounterTier::MiniBoss, // 47: SAMPLE_9
    EnemyEncounterTier::MiniBoss, // 48: SAMPLE_10
    EnemyEncounterTier::MajorBoss, // 49: MANMO
    EnemyEncounterTier::MajorBoss, // 50: CHIMERA
    EnemyEncounterTier::MajorBoss, // 51: ARWAN
    EnemyEncounterTier::SuperBoss, // 52: DRAGON_LORD
    EnemyEncounterTier::MiniBoss, // 53: HUGE_SLUG
    EnemyEncounterTier::MiniBoss, // 54: SHROOM
    EnemyEncounterTier::SuperBoss, // 55: MYRIA
}};

inline constexpr std::uint8_t kEnemyTypeMageGoo = 0x18U;
inline constexpr std::uint8_t kEnemyTypeSampleFirst = 0x97U;
inline constexpr std::uint8_t kEnemyTypeSampleLast = 0xA2U;
inline constexpr std::array<std::uint8_t, 8> kScriptedEnemyTypes = {
    0x0DU, 0x1DU, 0x1EU, 0x40U, 0x4EU, 0x4FU, 0x58U, 0x59U,
};
inline constexpr std::array<std::uint8_t, 6> kSuperBossEnemyTypes = {
    0x2EU, 0x7CU, 0xA9U, 0xB3U, 0xB4U, 0xB5U,
};
inline constexpr std::array<std::uint8_t, 24> kMajorBossEnemyTypes = {
    0x0EU, 0x29U, 0x2AU, 0x2BU, 0x41U, 0x47U, 0x4BU, 0x54U, 0x5BU, 0x61U, 0x64U, 0x65U,
    0x66U, 0x69U, 0x6AU, 0x6EU, 0x75U, 0x77U, 0x94U, 0x95U, 0x96U, 0xA6U, 0xA7U, 0xA8U,
};
inline constexpr std::array<std::uint8_t, 33> kMiniBossEnemyTypes = {
    0x1CU, 0x25U, 0x26U, 0x27U, 0x28U, 0x31U, 0x32U, 0x3DU, 0x3EU, 0x48U, 0x49U,
    0x4AU, 0x4CU, 0x4DU, 0x55U, 0x56U, 0x57U, 0x5AU, 0x62U, 0x63U, 0x67U, 0x7BU,
    0x7DU, 0x7EU, 0x83U, 0x85U, 0x88U, 0x89U, 0x8BU, 0x91U, 0x92U, 0x93U, 0xB0U,
};
inline constexpr std::uint8_t kEnemyTypeMiniBossExtra = 0xB1U;

template <std::size_t N>
[[nodiscard]] constexpr bool ContainsEnemyType(const std::array<std::uint8_t, N>& table,
                                               std::uint8_t enemy_type) noexcept
{
    return std::ranges::any_of(table, [enemy_type](std::uint8_t id) { return id == enemy_type; });
}

[[nodiscard]] constexpr EnemyEncounterTier ResolveEnemyEncounterTier(int encounter_id) noexcept
{
    if (encounter_id <= 0)
    {
        return EnemyEncounterTier::Normal;
    }
    const auto idx = static_cast<std::size_t>(encounter_id);
    if (idx < kEncounterTierTable.size())
    {
        return kEncounterTierTable[idx];
    }
    return EnemyEncounterTier::MajorBoss;
}

[[nodiscard]] constexpr EnemyEncounterTier ClassifyEnemyTypeOverride(std::uint8_t enemy_type,
                                                                     bool& matched) noexcept
{
    matched = true;
    if (ContainsEnemyType(kScriptedEnemyTypes, enemy_type))
    {
        return EnemyEncounterTier::ScriptedEvent;
    }
    if (ContainsEnemyType(kSuperBossEnemyTypes, enemy_type))
    {
        return EnemyEncounterTier::SuperBoss;
    }
    if (ContainsEnemyType(kMajorBossEnemyTypes, enemy_type))
    {
        return EnemyEncounterTier::MajorBoss;
    }
    if (enemy_type == kEnemyTypeMageGoo)
    {
        return EnemyEncounterTier::Normal;
    }
    if (enemy_type == kEnemyTypeMiniBossExtra ||
        ContainsEnemyType(kMiniBossEnemyTypes, enemy_type) ||
        (enemy_type >= kEnemyTypeSampleFirst && enemy_type <= kEnemyTypeSampleLast))
    {
        return EnemyEncounterTier::MiniBoss;
    }
    matched = false;
    return EnemyEncounterTier::Normal;
}

[[nodiscard]] constexpr EnemyEncounterTier
ClassifyEnemyEncounterTier(int encounter_id, std::uint8_t enemy_type, bool has_boss_hook) noexcept
{
    // Explicit ScriptedEvent encounters take precedence over enemy_type overrides.
    if (encounter_id != 0 &&
        ResolveEnemyEncounterTier(encounter_id) == EnemyEncounterTier::ScriptedEvent)
    {
        return EnemyEncounterTier::ScriptedEvent;
    }
    bool type_matched = false;
    const EnemyEncounterTier type_tier = ClassifyEnemyTypeOverride(enemy_type, type_matched);
    if (type_matched && type_tier != EnemyEncounterTier::Normal)
    {
        return type_tier;
    }
    if (encounter_id != 0)
    {
        return ResolveEnemyEncounterTier(encounter_id);
    }
    if (type_matched)
    {
        return type_tier;
    }
    return has_boss_hook ? EnemyEncounterTier::MajorBoss : EnemyEncounterTier::Normal;
}

// True ABI, integer-width, and engine-safety ceilings.
inline constexpr int64_t kSafeRewardCeiling = 2'000'000'000; // s32 compare in Char_ApplyLevelUps
inline constexpr int kEnemyHpCap = 32767; // s16 cap (65535 is infinite HP sentinel)
inline constexpr int kEnemyHpSentinel = 65535;
inline constexpr int kEnemyApCap = 32767; // s16 cap (65535 is infinite AP sentinel)
inline constexpr int kEnemyApSentinel = 65535;
inline constexpr int kEnemyExpCap = 65535; // EnemyBattler.exp is u16
inline constexpr int kEnemyZennyCap = 65535; // EnemyBattler.zenny is u16
inline constexpr int kEnemyLevelCap = 255; // Matches kMaxLevelUnlocked (practical RPG cap)
inline constexpr int kApCostCeiling = 255; // Ability.cost is u8
inline constexpr int kChanceCeiling = 255; // drop roll is u8
inline constexpr int kStealCeiling = 256;
inline constexpr int kEscapeCeiling = 64;
inline constexpr int kItemStackCeiling = 99; // inventory count ceiling

// Area enemy scaling modes and presets.
inline constexpr int kAreaScalingUnder = 1;
inline constexpr int kAreaScalingClose = 2;
inline constexpr int kAreaScalingEqual = 3;
inline constexpr int kAreaScalingOver = 4;
inline constexpr int kAreaScalingHard = 5;
inline constexpr int kAreaScalingCustom = 6;
inline constexpr int kAreaScalingDefault = kAreaScalingOff;
inline constexpr int kAreaScalingOffsetMin = -50;
inline constexpr int kAreaScalingOffsetMax = 50;
inline constexpr int kAreaScalingOffsetDefault = 0;
inline constexpr int kAreaScalingTargetMin = 0;
inline constexpr int kAreaScalingTargetMax = kEnemyLevelCap;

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

[[nodiscard]] inline double EvalDragonTrialProgression(int tier, int party_avg_level,
                                                       int max_level) noexcept
{
    if (tier <= kWorldTierNeutral || party_avg_level <= kMaxLevelRetail ||
        max_level <= kMaxLevelRetail)
    {
        return 1.0;
    }
    const double t_frac =
        static_cast<double>(std::min(tier, kWorldTierMax)) / static_cast<double>(kWorldTierMax);
    const auto over = static_cast<double>(party_avg_level - kMaxLevelRetail);
    return 1.0 + (kPostGameLogCoeff * std::log(1.0 + (over / kPostGameLogKnee)) * t_frac);
}

[[nodiscard]] inline WorldTierProfile EvalWorldTierProfile(int raw_tier, int party_avg_level = 1,
                                                           int max_level = kMaxLevelRetail) noexcept
{
    const int t = std::clamp(raw_tier, kWorldTierMin, kWorldTierMax);
    if (t == kWorldTierNeutral)
    {
        return WorldTierProfile{};
    }
    if (t > 0)
    {
        const auto e = static_cast<double>(t);
        const double pressure = EvalDragonTrialProgression(t, party_avg_level, max_level);
        const double sqrt_pressure = std::sqrt(pressure);
        return WorldTierProfile{
            .tier = t,
            .hp_mult = std::pow(kWorldTierPosHpBase, e) * pressure,
            .ap_mult = std::pow(kWorldTierPosApBase, e) * sqrt_pressure,
            .core_mult = std::pow(kWorldTierPosCoreBase, e) * sqrt_pressure,
            .def_mult = std::pow(kWorldTierPosDefBase, e),
            .agi_mult = std::pow(kWorldTierPosAgiBase, e),
            .ability_mult = std::pow(kWorldTierPosAbilityBase, e) * sqrt_pressure,
            .exp_mult = std::pow(kWorldTierPosExpBase, e),
            .zenny_mult = std::pow(kWorldTierPosZennyBase, e),
            .pack_delta = t / kWorldTierPosPackDivisor,
            .rate_bonus_pct = t * kWorldTierPosRateBonusPerTier,
        };
    }
    const auto u = static_cast<double>(-t);
    const double core = std::pow(kWorldTierNegCoreBase, u);
    const double rew = std::max(kWorldTierNegRewardFloor, std::pow(kWorldTierNegRewardBase, u));
    return WorldTierProfile{
        .tier = t,
        .hp_mult = std::pow(kWorldTierNegHpBase, u),
        .ap_mult = core,
        .core_mult = core,
        .def_mult = core,
        .agi_mult = std::pow(kWorldTierNegAgiBase, u),
        .ability_mult = core,
        .exp_mult = rew,
        .zenny_mult = rew,
        .pack_delta = -std::max(1, (-t + 1) / 2),
        .rate_bonus_pct = 0,
    };
}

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
inline constexpr int kFieldStepRegenOff = 0;
inline constexpr int kFieldStepRegenLight = 1;
inline constexpr int kFieldStepRegenMedium = 2;
inline constexpr int kFieldStepRegenStrong = 3;
inline constexpr int kFieldStepRegenCustom = 4;
inline constexpr int kFieldStepRegenPercentMin = -200;
inline constexpr int kFieldStepRegenPercentMax = 300;
inline constexpr int kFieldStepRegenPercentUiMin = -100;
inline constexpr int kFieldStepRegenPercentUiMax = 200;

inline constexpr std::array<ModeValue, 4> kFieldStepRegenPresets = {{
    {kFieldStepRegenOff, 0},
    {kFieldStepRegenLight, 50},
    {kFieldStepRegenMedium, 100},
    {kFieldStepRegenStrong, 200},
}};

inline constexpr int kFieldStepRegenDefault = kFieldStepRegenLight;
inline constexpr int kFieldStepRegenDefaultPercent = 50;

// Lifted user-configurable setting bounds (hard bounds vs ergonomic UI slider hints).
inline constexpr int kCombatScalingMinPercent = -200;
inline constexpr int kCombatScalingMaxPercent = 300;
inline constexpr int kCombatScalingUiMinPercent = -100;
inline constexpr int kCombatScalingUiMaxPercent = 200;
inline constexpr int kCombatScalingStepPercent = 5;

inline constexpr int kFastRunSpeedMinPercent = 50;
inline constexpr int kFastRunSpeedMaxPercent = 300;
inline constexpr int kFastRunSpeedUiMinPercent = 50;
inline constexpr int kFastRunSpeedUiMaxPercent = 250;
inline constexpr int kFastRunSpeedDefaultPercent = 150;

inline constexpr int kLevelingSpeedMinPercent = 0;
inline constexpr int kLevelingSpeedMaxPercent = 500;
inline constexpr int kLevelingSpeedUiMinPercent = 0;
inline constexpr int kLevelingSpeedUiMaxPercent = 400;
inline constexpr int kLevelingSpeedStepPercent = 25;
inline constexpr int kLevelingSpeedNeutralPercent = 100;
inline constexpr int kLevelingSpeedDefaultPercent = 150;

inline constexpr int kMinCheatMultiplier = 0;
inline constexpr int kMaxCheatMultiplier = 10;
inline constexpr int kCheatMultiplierUiMin = 0;
inline constexpr int kCheatMultiplierUiMax = 10;
inline constexpr int kMaxFishMultiplier = 10;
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

inline constexpr int kApCostPercentMin = 0;
inline constexpr int kApCostPercentMax = 300;
inline constexpr int kApCostPercentUiMin = 0;
inline constexpr int kApCostPercentUiMax = 200;
inline constexpr int kApCostPercentDefault = 100;
inline constexpr int kApCostPercentStep = 25;

inline constexpr int kShopPricePercentMin = 10;
inline constexpr int kShopPricePercentMax = 300;
inline constexpr int kShopPricePercentUiMin = 25;
inline constexpr int kShopPricePercentUiMax = 200;
inline constexpr int kShopPricePercentStep = 5;

inline constexpr int kFairySpeedMin = 1;
inline constexpr int kFairySpeedMax = 10;
inline constexpr int kFairySpeedUiMax = 10;

inline constexpr int kRatePercentMin = 0;
inline constexpr int kRatePercentDefault = 100;
inline constexpr int kRatePercentStep = 25;
inline constexpr int kLearnRatePercentMax = 500;
inline constexpr int kLearnRatePercentUiMax = 400;
inline constexpr int kStealRatePercentMax = 500;
inline constexpr int kStealRatePercentUiMax = 400;
inline constexpr int kEscapeRatePercentMax = 500;
inline constexpr int kEscapeRatePercentUiMax = 400;

inline constexpr int kMaxRngMode = 3;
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
inline constexpr double kCritAgiMaxBonusPct = 15.0;
inline constexpr double kCritAgiHalfK = 220.0;
inline constexpr double kTurnSpeedMaxBonusPct = 20.0;
inline constexpr double kTurnSpeedHalfK = 240.0;
inline constexpr double kOverdriveCapBonusPct = 20.0;
inline constexpr std::int32_t kOverdriveSpellCritBonusPct = 4;
inline constexpr std::int32_t kOverdriveComebackBonusPct = 6;
inline constexpr std::int32_t kOverdrivePartyEdgeBonusPct = 4;
inline constexpr double kOverdriveBossPressureMult = 1.03;

// Spell critting constants shared between settings, combat hooks, and tests.
inline constexpr int kSpellCritPercentMin = 0;
inline constexpr int kSpellCritPercentMax = 100;
inline constexpr int kSpellCritUiMax = 50;
inline constexpr int kSpellCritStep = 5;
inline constexpr int kSpellCritDefaultModern = 10;
inline constexpr std::int64_t kSpellCritIntDivisor = 20;
inline constexpr std::int32_t kSpellCritPhysicalShareDivisor = 4;
inline constexpr std::int32_t kSpellCritMaxNonGuaranteedPct = 75;
inline constexpr std::int32_t kSpellCritModernBonus = 2;
inline constexpr std::int32_t kSpellCritLuckyBonus = 4;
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

inline constexpr std::int32_t kDefaultSpellCritBonusPct = 3;
inline constexpr std::int32_t kDefaultComebackPeakPct = 10;
inline constexpr std::int32_t kDefaultPartyEdgePct = 10;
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

inline constexpr std::array<ScaleCurveProfile, 9> kScaleCurveProfiles = {{
    // 0: Classic - gentle retail-faithful anchored power-law (all extended levers neutral)
    {
        .skill_cap_pct = 28.0,
        .magic_cap_pct = 32.0,
        .heal_cap_pct = 30.0,
        .breath_cap_pct = 28.0,
        .crit_cap_pct = 12.0,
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
    // 1: Balanced (default Modern) - ~10% slight player/build-expression edge, flat HTK Lv 5..255
    {
        .skill_cap_pct = 32.0,
        .magic_cap_pct = 36.0,
        .heal_cap_pct = 38.0,
        .breath_cap_pct = 32.0,
        .crit_cap_pct = 16.0,
        .spell_crit_bonus_pct = 3,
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
    },
    // 2: Dynamic - mild mid-game progression curve + crisp ~10% opposed payoff
    {
        .skill_cap_pct = 38.0,
        .magic_cap_pct = 44.0,
        .heal_cap_pct = 44.0,
        .breath_cap_pct = 38.0,
        .crit_cap_pct = 18.0,
        .spell_crit_bonus_pct = 4,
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
    },
    // 3: Tactical - tighter base edge, ~10% payoff on weakness/formation/debuff mastery
    {
        .skill_cap_pct = 36.0,
        .magic_cap_pct = 42.0,
        .heal_cap_pct = 42.0,
        .breath_cap_pct = 36.0,
        .crit_cap_pct = 14.0,
        .spell_crit_bonus_pct = 2,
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
    },
    // 4: Overdrive - heroic high-power curve with escalated boss counter-pressure
    {
        .skill_cap_pct = 65.0,
        .magic_cap_pct = 75.0,
        .heal_cap_pct = 70.0,
        .breath_cap_pct = 58.0,
        .crit_cap_pct = 22.0,
        .spell_crit_bonus_pct = 8,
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
    },
    // 5: GlassCannon - fast lethal offense, brittle defense, crisp high-stakes pacing
    {
        .skill_cap_pct = 56.0,
        .magic_cap_pct = 60.0,
        .heal_cap_pct = 32.0,
        .breath_cap_pct = 55.0,
        .crit_cap_pct = 24.0,
        .spell_crit_bonus_pct = 10,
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
    },
    // 6: ArcaneSurge - spellcaster fantasy with elemental mastery and AP efficiency
    {
        .skill_cap_pct = 32.0,
        .magic_cap_pct = 60.0,
        .heal_cap_pct = 54.0,
        .breath_cap_pct = 50.0,
        .crit_cap_pct = 14.0,
        .spell_crit_bonus_pct = 12,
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
    },
    // 7: IronVanguard - durable tactical endurance with strong formations and regen
    {
        .skill_cap_pct = 40.0,
        .magic_cap_pct = 42.0,
        .heal_cap_pct = 58.0,
        .breath_cap_pct = 44.0,
        .crit_cap_pct = 14.0,
        .spell_crit_bonus_pct = 2,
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
    },
    // 8: ChaosTrial - swingy high-variance mastery curve with huge weakness & crit payoff
    {
        .skill_cap_pct = 58.0,
        .magic_cap_pct = 64.0,
        .heal_cap_pct = 52.0,
        .breath_cap_pct = 52.0,
        .crit_cap_pct = 26.0,
        .spell_crit_bonus_pct = 11,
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
    },
}};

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

[[nodiscard]] inline DynamicDifficultyCoupling
EvalDynamicDifficultyCoupling(int world_tier, [[maybe_unused]] int party_avg_level = 1,
                              ScaleCurve curve = ScaleCurve::Balanced) noexcept
{
    if (world_tier <= kWorldTierNeutral)
    {
        return DynamicDifficultyCoupling{};
    }
    const int pos_dt = std::min(world_tier, kWorldTierMax);
    constexpr int kGrowthTierDivisor = 4;
    constexpr int kGrowthBonusCapPct = 4;
    constexpr double kHealItemPerTier = 0.015;
    constexpr double kHealItemMaxBonus = 0.24;
    constexpr double kBuffPerTierPct = 0.75;
    constexpr double kBuffMaxDtBonusPct = 12.0;
    constexpr double kRegenPerTier = 0.02;
    constexpr double kRegenMaxBonus = 0.20;
    const double curve_adj = curve == ScaleCurve::Classic ? 0.85 : 1.0;
    return DynamicDifficultyCoupling{
        .growth_bonus_pct = std::min(kGrowthBonusCapPct, pos_dt / kGrowthTierDivisor),
        .heal_item_mult =
            1.0 + (std::min(kHealItemMaxBonus, kHealItemPerTier * pos_dt) * curve_adj),
        .buff_dt_bonus_pct = std::min(kBuffMaxDtBonusPct, kBuffPerTierPct * pos_dt) * curve_adj,
        .regen_dt_mult = 1.0 + std::min(kRegenMaxBonus, kRegenPerTier * pos_dt),
    };
}

[[nodiscard]] constexpr bool HeroicBoostActive(ScaleCurve curve, bool overdrive_scaling) noexcept
{
    return overdrive_scaling && curve != ScaleCurve::Overdrive;
}

[[nodiscard]] inline std::int64_t
ScalePlayerLevelUpGain(std::int64_t gain, ScaleCurve curve, bool overdrive_scaling = false,
                       int world_tier = kWorldTierNeutral) noexcept
{
    if (gain <= 0)
    {
        return gain;
    }
    const bool heroic = HeroicBoostActive(curve, overdrive_scaling);
    const std::int32_t dt_bonus =
        EvalDynamicDifficultyCoupling(world_tier, 1, curve).growth_bonus_pct;
    if (curve == ScaleCurve::Classic && !heroic && dt_bonus == 0)
    {
        return gain;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const std::int32_t pct =
        profile.player_growth_pct + (heroic ? kOverdriveGrowthBonusPct : 0) + dt_bonus;
    if (pct <= kPercent)
    {
        return gain;
    }
    const std::int64_t scaled = std::llround(
        static_cast<double>(gain) * (static_cast<double>(pct) / static_cast<double>(kPercent)));
    return std::max<std::int64_t>(gain, scaled);
}

[[nodiscard]] constexpr double EffectiveBossPressureMult(ScaleCurve curve,
                                                         bool overdrive_scaling) noexcept
{
    const double base = GetScaleCurveProfile(curve).boss_pressure_mult;
    return HeroicBoostActive(curve, overdrive_scaling) ? (base * kOverdriveBossPressureMult) : base;
}

[[nodiscard]] constexpr int EffectivePartyEdgeForCurve(ScaleCurve curve, std::int32_t setting_pct,
                                                       bool overdrive_scaling) noexcept
{
    if (setting_pct == 0)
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
    const std::int64_t wide = static_cast<std::int64_t>(setting_pct);
    const std::int64_t mag = wide < 0 ? -wide : wide;
    if (mag == 0)
    {
        return 0;
    }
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
[[nodiscard]] inline double EvalStageCurve(double x, const StageCurveSpec& spec) noexcept
{
    if (x <= 0.0 || !std::isfinite(x))
    {
        return 0.0;
    }
    const double k1 = spec.knee_early;
    const double k2 = spec.knee_late;
    if (k1 <= 0.0 || k2 <= k1 || x <= k1)
    {
        return x;
    }
    const double span = k2 - k1;
    if (x <= k2)
    {
        const double u = (x - k1) / span;
        return k1 + (span * (u + (spec.mid_boost * std::pow(u, spec.mid_exp))));
    }
    const double f2 = k1 + (span * (1.0 + spec.mid_boost));
    const double s2 = 1.0 + (spec.mid_boost * spec.mid_exp);
    const double v = (x - k2) / k2;
    const double late_exp = spec.late_exp > 0.0 ? spec.late_exp : 1.0;
    return f2 + ((s2 * k2 / late_exp) * (std::pow(1.0 + v, late_exp) - 1.0));
}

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

[[nodiscard]] inline std::int64_t EvalEffectiveStat(std::int64_t raw, std::int64_t soft_cap,
                                                    ScaleCurve curve) noexcept
{
    if (raw <= 0)
    {
        return 0;
    }
    if (curve == ScaleCurve::Classic)
    {
        return SoftCap(raw, soft_cap);
    }
    const double curved = EvalStageCurve(static_cast<double>(raw),
                                         StatCurveSpec(static_cast<double>(soft_cap), curve));
    if (!std::isfinite(curved) || curved <= 0.0)
    {
        return 0;
    }
    const double cap = static_cast<double>(std::numeric_limits<std::int64_t>::max() / 4);
    if (curved >= cap)
    {
        return std::numeric_limits<std::int64_t>::max() / 4;
    }
    return std::llround(curved);
}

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

[[nodiscard]] inline std::int32_t EvalComebackBonusPct(std::int64_t hp, std::int64_t max_hp,
                                                       bool is_party, ScaleCurve curve,
                                                       bool overdrive_scaling = false) noexcept
{
    if (!is_party || max_hp <= 0 || hp <= 0 || hp * kComebackHpThresholdDivisor > max_hp)
    {
        return 0;
    }
    const std::int32_t base_peak = GetScaleCurveProfile(curve).comeback_peak_pct;
    const std::int32_t peak =
        base_peak + (HeroicBoostActive(curve, overdrive_scaling) ? kOverdriveComebackBonusPct : 0);
    if (peak <= 0)
    {
        return 0;
    }
    const double deficit = 1.0 - ((4.0 * static_cast<double>(hp)) / static_cast<double>(max_hp));
    return static_cast<std::int32_t>(std::llround(static_cast<double>(peak) * deficit * deficit));
}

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
inline constexpr std::int64_t kHitModernBonusPct = 2;
inline constexpr std::int64_t kHitLuckyBonusPct = 4;
inline constexpr std::int64_t kEvadeModernBonusPct = 2;
inline constexpr std::int64_t kEvadeLuckyBonusPct = 4;
inline constexpr std::int64_t kEvadeOverdriveBonusPct = 3;
inline constexpr std::int64_t kEnemyPhysicalOpposedMaxPct = 100;
inline constexpr std::int64_t kEnemyMagicOpposedMaxPct = 112;
inline constexpr std::int64_t kReviveClassicHitPct = 75;
inline constexpr std::int64_t kStatusIntAnchor = 60;
inline constexpr std::int64_t kStatusIntDeltaScale = 28;
inline constexpr std::int64_t kStatusMinPct = 35;
inline constexpr std::int64_t kStatusMaxPct = 95;
inline constexpr std::int64_t kStatusModernBonusPct = 4;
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

[[nodiscard]] inline std::int64_t EvalPhysicalHitChancePct(const HitChanceRequest& req) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t base = std::clamp<std::int64_t>(req.raw_accuracy, 1, kPercent);
    const double agi_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_agi)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_agi)) +
                           kHitEvadeAgiAnchor;
    const std::int64_t agi_delta =
        std::llround(kHitAgiScale * profile.stat_leverage_mult *
                     static_cast<double>(req.atk_agi - req.def_agi) / agi_sum);
    const std::int64_t lvl_delta =
        (req.atk_level > 0 && req.def_level > 0)
            ? std::clamp<std::int64_t>((req.atk_level - req.def_level) / kHitLevelStepDivisor,
                                       -kHitLevelDeltaLimit, kHitLevelDeltaLimit)
            : 0;
    const std::int64_t def_eva_pen = std::min<std::int64_t>(
        kHitEvasionPenaltyCap, std::max<std::int64_t>(0, req.def_evasion) / 2);
    std::int64_t rng_bonus = 0;
    std::int64_t curve_bias = 0;
    if (req.is_party_attacker)
    {
        curve_bias = profile.hit_evade_bias_pct;
        if (req.lucky_rng)
        {
            rng_bonus = kHitLuckyBonusPct;
        }
        else if (req.modern_rng)
        {
            rng_bonus = kHitModernBonusPct;
        }
    }
    const std::int64_t raw = std::clamp<std::int64_t>(
        base + agi_delta + lvl_delta - def_eva_pen + rng_bonus + curve_bias, kHitMinPct, kPercent);
    return (req.is_party_attacker && (req.modern_rng || req.lucky_rng)) ? EvalTrueHitAboveHalf(raw)
                                                                        : raw;
}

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

[[nodiscard]] inline std::int64_t EvalPhysicalEvadeChancePct(const EvadeChanceRequest& req) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t base = std::clamp<std::int64_t>(req.raw_evasion, 0, kPercent);
    const double agi_sum = static_cast<double>(std::max<std::int64_t>(0, req.def_agi)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.atk_agi)) +
                           kHitEvadeAgiAnchor;
    const std::int64_t agi_delta =
        std::llround(kEvadeAgiScale * profile.stat_leverage_mult *
                     static_cast<double>(req.def_agi - req.atk_agi) / agi_sum);
    const std::int64_t acc_gap = (req.atk_accuracy > 0 && req.atk_accuracy < kPercent)
                                     ? ((kPercent - req.atk_accuracy) / 2)
                                     : 0;
    std::int64_t rng_bonus = 0;
    std::int64_t curve_bias = 0;
    if (req.is_party_defender)
    {
        curve_bias = profile.hit_evade_bias_pct;
        if (req.lucky_rng)
        {
            rng_bonus = kEvadeLuckyBonusPct;
        }
        else if (req.modern_rng)
        {
            rng_bonus = kEvadeModernBonusPct;
        }
    }
    const std::int64_t od_bonus =
        (req.is_party_defender && HeroicBoostActive(req.curve, req.overdrive_scaling))
            ? kEvadeOverdriveBonusPct
            : 0;
    const std::int64_t floor_eva = base > 0 ? std::max<std::int64_t>(1, base / 2) : 0;
    return std::clamp<std::int64_t>(base + agi_delta + acc_gap + rng_bonus + od_bonus + curve_bias,
                                    floor_eva, kEvadeMaxPct);
}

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

[[nodiscard]] inline std::int64_t
EvalStatusAbilityHitChancePct(const StatusHitRequest& req) noexcept
{
    if (req.same_side_helpful)
    {
        return kPercent;
    }
    if (req.resistance_pct <= 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double res_factor =
        static_cast<double>(std::clamp<std::int64_t>(req.resistance_pct, 0, kPercent)) /
        static_cast<double>(kPercent);
    const double base =
        static_cast<double>(std::clamp<std::int64_t>(req.base_hit_pct, 0, kPercent)) * res_factor;
    const double int_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_int)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_int)) +
                           static_cast<double>(kStatusIntAnchor);
    const double int_delta = static_cast<double>(kStatusIntDeltaScale) *
                             profile.stat_leverage_mult *
                             static_cast<double>(req.atk_int - req.def_int) / int_sum;
    double rng_bonus = 0.0;
    double curve_bias = 0.0;
    if (req.is_party_caster)
    {
        curve_bias = static_cast<double>(profile.status_hit_bias_pct);
        if (req.lucky_rng)
        {
            rng_bonus = static_cast<double>(kStatusLuckyBonusPct);
        }
        else if (req.modern_rng)
        {
            rng_bonus = static_cast<double>(kStatusModernBonusPct);
        }
    }
    std::int64_t pct = std::llround(base + int_delta + rng_bonus + curve_bias);
    pct = std::clamp<std::int64_t>(pct, kStatusMinPct, kStatusMaxPct);
    if (req.is_party_caster && (req.modern_rng || req.lucky_rng))
    {
        pct = std::clamp<std::int64_t>(EvalTrueHitAboveHalf(pct), kStatusMinPct, kStatusMaxPct);
    }
    return pct;
}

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

[[nodiscard]] inline std::int64_t EvalStatChangeDelta(const StatChangeScaleRequest& req) noexcept
{
    if (req.delta == 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double dt_buff_bonus =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).buff_dt_bonus_pct;
    if (req.delta > 0)
    {
        if (!req.scaling_active ||
            (!req.is_party_caster && req.tier == EnemyEncounterTier::ScriptedEvent))
        {
            return std::min<std::int64_t>(req.delta, kBuffStepCapPct);
        }
        const double max_bonus =
            profile.buff_max_bonus_pct + dt_buff_bonus +
            (HeroicBoostActive(req.curve, req.overdrive_scaling) ? kBuffOverdriveBonusPct : 0.0);
        const double bonus_pct =
            EvalHyperbolicCap(static_cast<double>(std::max<std::int64_t>(0, req.atk_int)),
                              max_bonus, kBuffScaleIntHalfK);
        const std::int64_t max_step = std::min<std::int64_t>(kBuffStepCapPct, (req.delta * 3) / 2);
        const std::int64_t scaled =
            std::llround(static_cast<double>(req.delta) * (1.0 + (bonus_pct / 100.0)));
        return std::clamp<std::int64_t>(scaled, req.delta,
                                        std::max<std::int64_t>(req.delta, max_step));
    }
    const std::int64_t cap_neg = req.is_boss_target ? kDebuffCapBoss : kDebuffCapNormal;
    if (!req.scaling_active)
    {
        return std::max<std::int64_t>(req.delta, cap_neg);
    }
    const double int_sum = static_cast<double>(std::max<std::int64_t>(0, req.atk_int)) +
                           static_cast<double>(std::max<std::int64_t>(0, req.def_int)) +
                           kDebuffIntAnchor;
    const double ratio = static_cast<double>(req.atk_int - req.def_int) / int_sum;
    const double factor = std::max(0.5, 1.0 + (profile.debuff_ratio_scale * ratio));
    const double boss_base = req.is_boss_target ? kBossDebuffBaseFactor : 1.0;
    const std::int64_t mag = std::max<std::int64_t>(
        1, std::llround(static_cast<double>(-req.delta) * boss_base * factor));
    return std::clamp<std::int64_t>(-mag, cap_neg, -1);
}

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
    return EffectivePartyEdgeForCurve(curve, setting_pct, overdrive_scaling) +
           std::max<std::int32_t>(0, extra_edge_pct) + std::max<std::int32_t>(0, comeback_pct);
}

[[nodiscard]] constexpr std::int32_t ResolvePartyEdgePct(const ScalingContext& ctx,
                                                         std::int32_t setting_pct) noexcept
{
    return ResolvePartyEdgePct(ctx.curve, setting_pct, ctx.overdrive_scaling, ctx.extra_edge_pct,
                               ctx.comeback_pct);
}

[[nodiscard]] inline std::int64_t
EvalBoundedStatBonusDelta(std::int64_t raw_stat, std::int64_t soft_cap, double max_bonus_pct,
                          double half_k, std::int32_t setting_pct, ScaleCurve curve,
                          bool overdrive_scaling = false) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return 0;
    }
    const auto eff = static_cast<double>(EvalEffectiveStat(raw_stat, soft_cap, curve));
    const double cap_pct =
        max_bonus_pct + (HeroicBoostActive(curve, overdrive_scaling) ? kOverdriveCapBonusPct : 0.0);
    const double mag_factor =
        std::min(std::abs(static_cast<double>(setting_pct)) / static_cast<double>(kPercent),
                 kMaxSettingFactorForHyperbolic);
    return std::llround(EvalHyperbolicCap(eff, cap_pct, half_k) * mag_factor);
}

[[nodiscard]] inline std::int64_t
EvalBoundedStatBonusPct(std::int64_t raw_stat, std::int64_t soft_cap, double max_bonus_pct,
                        double half_k, std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                        std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                        bool overdrive_scaling = false) noexcept
{
    if (setting_pct == 0 || max_bonus_pct <= 0.0 || half_k <= 0.0)
    {
        return kPercent;
    }
    const std::int64_t delta = EvalBoundedStatBonusDelta(raw_stat, soft_cap, max_bonus_pct, half_k,
                                                         setting_pct, curve, overdrive_scaling);
    const std::int64_t sym_pct =
        setting_pct > 0 ? (kPercent + delta) : std::max<std::int64_t>(kPercent - delta, 10);
    if (!is_party)
    {
        return sym_pct;
    }
    const std::int32_t edge =
        ResolvePartyEdgePct(curve, setting_pct, overdrive_scaling, extra_edge_pct, comeback_pct);
    return edge > 0 ? ApplyPartyFactor(sym_pct, kPercent + edge) : sym_pct;
}

[[nodiscard]] inline std::int64_t
ScaleCombatPercentWithCurve(std::int64_t raw_stat, std::int64_t soft_cap, std::int64_t divisor,
                            std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                            std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                            std::int64_t min_sym_pct = 1, bool overdrive_scaling = false) noexcept
{
    if (setting_pct == 0 || divisor <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const double cap_pct =
        divisor >= kSkillPwrDivisor ? profile.skill_cap_pct : profile.magic_cap_pct;
    const double half_k = divisor >= kSkillPwrDivisor ? kSkillPwrHalfK : kMagicIntHalfK;
    const std::int64_t bounded =
        EvalBoundedStatBonusPct(raw_stat, soft_cap, cap_pct, half_k, setting_pct, is_party, curve,
                                extra_edge_pct, comeback_pct, overdrive_scaling);
    return std::max<std::int64_t>(bounded, min_sym_pct);
}

[[nodiscard]] inline std::int64_t ScalePowerLaw(std::int64_t value, std::int64_t target_level,
                                                std::int64_t base_level, double exponent,
                                                std::int64_t floor_val,
                                                std::int64_t ceiling) noexcept
{
    if (value <= 0 || target_level <= 0 || base_level <= 0)
    {
        return value;
    }
    const double ratio = EvalEffectiveGrowthLevel(static_cast<double>(target_level)) /
                         EvalEffectiveGrowthLevel(static_cast<double>(base_level));
    const double raw = static_cast<double>(value) * std::pow(ratio, exponent);
    if (!std::isfinite(raw))
    {
        return raw > 0.0 ? ceiling : floor_val;
    }
    if (raw >= static_cast<double>(ceiling))
    {
        return ceiling;
    }
    if (raw <= static_cast<double>(floor_val))
    {
        return floor_val;
    }
    return std::clamp<std::int64_t>(static_cast<std::int64_t>(std::llround(raw)), floor_val,
                                    ceiling);
}

[[nodiscard]] inline std::int64_t ScaleRelativeLevel(std::int64_t value, std::int64_t target_level,
                                                     std::int64_t base_level, double exponent,
                                                     ScaleCurve /*curve*/, std::int64_t floor_val,
                                                     std::int64_t ceiling) noexcept
{
    return ScalePowerLaw(value, target_level, base_level, exponent, floor_val, ceiling);
}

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

[[nodiscard]] inline std::int64_t
ScaleEnemyAbilityPower(std::int64_t value, int base_level, int effective_level, int curve, int cap,
                       bool is_boss = false, EnemyEncounterTier tier = EnemyEncounterTier::Normal,
                       int boss_scaling_mode = kBossScalingTiered) noexcept
{
    if (value <= 0 || base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return value;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(tier, is_boss, boss_scaling_mode, skip_level);
    if (skip_level)
    {
        return value;
    }
    const auto scale_curve = static_cast<ScaleCurve>(std::clamp(curve, 0, kMaxScaleCurve));
    const std::int64_t ceiling = cap > 0 ? static_cast<std::int64_t>(cap) : kDamageCapUncapped;
    const double exp = GetEnemyTierExponents(eff_tier).ability;
    return ScaleRelativeLevel(value, effective_level, base_level, exp, scale_curve, 1, ceiling);
}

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

[[nodiscard]] inline std::int64_t
ApplyPlayerEdgeAndComeback(std::int64_t value, std::int64_t raw_stat, std::int64_t soft_cap,
                           std::int64_t divisor, std::int32_t setting_pct, bool is_party,
                           ScaleCurve curve, std::int32_t extra_edge_pct = 0,
                           std::int32_t comeback_pct = 0, std::int64_t ceiling = kDamageCapUncapped,
                           bool overdrive_scaling = false) noexcept
{
    if (value <= 0 || setting_pct == 0 || divisor <= 0)
    {
        return value;
    }
    const std::int64_t total_pct =
        ScaleCombatPercentWithCurve(raw_stat, soft_cap, divisor, setting_pct, is_party, curve,
                                    extra_edge_pct, comeback_pct, 1, overdrive_scaling);
    return ScalePercentRoundPositive(value, total_pct, ceiling);
}

[[nodiscard]] inline std::int64_t EvalCurveFactor(std::int64_t amount, double factor,
                                                  std::int64_t ceiling) noexcept
{
    if (amount <= 0 || !std::isfinite(factor) || factor <= 0.0)
    {
        return amount <= 0 ? amount : 0;
    }
    const double scaled = static_cast<double>(amount) * factor;
    if (!std::isfinite(scaled) || scaled >= static_cast<double>(ceiling))
    {
        return ceiling;
    }
    return ClampScaledResult(std::llround(scaled), 1, ceiling);
}

[[nodiscard]] inline std::int64_t EvalOpposedFactorPct(std::int64_t atk_stat, std::int64_t def_stat,
                                                       std::int32_t scaling_pct,
                                                       ScaleCurve curve) noexcept
{
    if (scaling_pct == 0 || atk_stat <= 0 || def_stat <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    const auto eff_atk = static_cast<double>(EvalEffectiveStat(atk_stat, kMagicIntSoftCap, curve));
    const auto eff_def = static_cast<double>(EvalEffectiveStat(def_stat, kMagicIntSoftCap, curve));
    const auto anchor = static_cast<double>(kOpposedAnchor);
    const double ratio = (eff_atk + anchor) / (eff_def + anchor);
    const double mag =
        std::min(1.0, std::abs(static_cast<double>(scaling_pct)) / kOpposedStrengthDivisor);
    const double sign = scaling_pct > 0 ? 1.0 : -1.0;
    const double weighted = std::pow(ratio, sign * mag);
    if (!std::isfinite(weighted) || weighted <= 0.0)
    {
        return kPercent;
    }
    return ClampScaledResult(std::llround(weighted * static_cast<double>(kPercent)),
                             profile.opposed_min_pct, profile.opposed_max_pct);
}

[[nodiscard]] inline std::int64_t EvalTriageUrgencyPct(std::int64_t hp,
                                                       std::int64_t max_hp) noexcept
{
    if (max_hp <= 0 || hp <= 0 || hp * 2 >= max_hp)
    {
        return kPercent;
    }
    const double deficit = 1.0 - ((2.0 * static_cast<double>(hp)) / static_cast<double>(max_hp));
    const std::int64_t bonus =
        std::llround(static_cast<double>(kTriageMaxBonusPct) * deficit * deficit);
    return kPercent + std::clamp<std::int64_t>(bonus, 0, kTriageMaxBonusPct);
}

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

[[nodiscard]] inline std::int64_t ApplyOpposedModifier(std::int64_t value, std::int64_t atk_stat,
                                                       std::int64_t def_stat,
                                                       std::int32_t scaling_pct, ScaleCurve curve,
                                                       std::int64_t cap) noexcept
{
    const std::int64_t factor_pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    if (factor_pct == kPercent)
    {
        return value;
    }
    return ScalePercentRoundPositive(value, factor_pct, cap);
}

[[nodiscard]] inline std::int64_t
ScaleBreathValue(std::int64_t value, std::int64_t max_hp, std::int32_t skill_pwr_scaling,
                 std::int32_t magic_int_scaling, bool is_party, ScaleCurve curve,
                 std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                 std::int64_t cap = kDamageCapUncapped, bool overdrive_scaling = false) noexcept
{
    if (value <= 0 || max_hp <= 0 || (skill_pwr_scaling == 0 && magic_int_scaling == 0))
    {
        return value;
    }
    const std::int32_t setting = skill_pwr_scaling != 0 ? skill_pwr_scaling : magic_int_scaling;
    const std::int64_t total_pct = EvalBoundedStatBonusPct(
        max_hp, kBreathHpSoftCap, GetScaleCurveProfile(curve).breath_cap_pct, kBreathHpHalfK,
        setting, is_party, curve, extra_edge_pct, comeback_pct, overdrive_scaling);
    return ScalePercentRoundPositive(value, total_pct, cap);
}

[[nodiscard]] inline std::int64_t
ScaleConsumablePool(std::int64_t amount, std::int64_t user_int, std::int64_t target_max_pool,
                    std::int64_t retail_ref_max, std::int32_t healing_int_scaling, int curve,
                    std::int64_t cap = kDamageCapUncapped) noexcept
{
    if (amount <= 0)
    {
        return amount;
    }
    const bool over_retail = retail_ref_max > 0 && target_max_pool > retail_ref_max;
    if (healing_int_scaling == 0 && !over_retail)
    {
        return amount;
    }
    const std::int64_t ceiling = cap > 0 ? cap : kDamageCapUncapped;
    std::int64_t scaled = amount;
    if (over_retail)
    {
        const double ratio =
            static_cast<double>(target_max_pool) / static_cast<double>(retail_ref_max);
        scaled = EvalCurveFactor(amount, std::sqrt(ratio), ceiling);
    }
    if (healing_int_scaling != 0)
    {
        const auto scale_curve = static_cast<ScaleCurve>(std::clamp(curve, 0, kMaxScaleCurve));
        const double heal_cap = GetScaleCurveProfile(scale_curve).heal_cap_pct;
        const std::int64_t bonus_pct = EvalBoundedStatBonusPct(
            user_int, kHealIntSoftCap, heal_cap, kHealIntHalfK * kConsumableIntScaleFactor,
            healing_int_scaling, false, scale_curve, 0, 0, false);
        scaled = ScalePercentRoundPositive(scaled, bonus_pct, ceiling);
    }
    return ClampScaledResult(scaled, 1, ceiling);
}

[[nodiscard]] inline std::int64_t ScaleEquipRegen(std::int64_t value, std::int64_t max_hp,
                                                  std::int32_t field_regen_pct,
                                                  ScaleCurve curve = ScaleCurve::Balanced,
                                                  int world_tier = kWorldTierNeutral) noexcept
{
    if (value <= 0 || (field_regen_pct <= 0 && max_hp <= kRetailPoolRefHp &&
                       curve == ScaleCurve::Classic && world_tier <= kWorldTierNeutral))
    {
        return value;
    }
    double factor = GetScaleCurveProfile(curve).regen_mult *
                    EvalDynamicDifficultyCoupling(world_tier, 1, curve).regen_dt_mult;
    if (max_hp > kEquipRegenRefHp)
    {
        factor *= std::sqrt(static_cast<double>(max_hp) / static_cast<double>(kEquipRegenRefHp));
    }
    if (field_regen_pct > 0)
    {
        factor *= 1.0 + (static_cast<double>(field_regen_pct) / static_cast<double>(kPercent));
    }
    return EvalCurveFactor(value, factor, kEquipRegenMax);
}

[[nodiscard]] inline std::int64_t ScaleFloorDamage(std::int64_t value, std::int64_t max_hp,
                                                   bool enemy_scaling_active) noexcept
{
    if (value <= 0 || !enemy_scaling_active || max_hp <= kFloorDamageRefHp)
    {
        return value;
    }
    const double factor =
        std::sqrt(static_cast<double>(max_hp) / static_cast<double>(kFloorDamageRefHp));
    return EvalCurveFactor(value, factor, kFloorDamageMax);
}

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

[[nodiscard]] inline double WorldTierStatMult(const WorldTierProfile& p,
                                              EnemyStatKind kind) noexcept
{
    switch (kind)
    {
    case EnemyStatKind::Hp:
        return p.hp_mult;
    case EnemyStatKind::Ap:
        return p.ap_mult;
    case EnemyStatKind::Defense:
        return p.def_mult;
    case EnemyStatKind::Agility:
        return p.agi_mult;
    case EnemyStatKind::Power:
    case EnemyStatKind::Intelligence:
    default:
        return p.core_mult;
    }
}

[[nodiscard]] constexpr int ResolvePartyAvgLevelForWorldTier(int party_avg_level,
                                                             int effective_level) noexcept
{
    if (party_avg_level > 0)
    {
        return party_avg_level;
    }
    return effective_level > 0 ? effective_level : 1;
}

[[nodiscard]] inline std::int64_t ScaleEnemyStat(const EnemyStatScaleRequest& req) noexcept
{
    if (req.at_sentinel || req.value <= 0 || req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return req.value;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_boss = IsBossEncounterTier(eff_tier) ||
                         (req.is_boss && req.tier != EnemyEncounterTier::ScriptedEvent);
    const bool level_changed = !skip_level && req.base_level > 0 && req.effective_level > 0 &&
                               req.effective_level != req.base_level;
    std::int64_t out = req.value;
    if (level_changed)
    {
        out = ScaleRelativeLevel(out, req.effective_level, req.base_level,
                                 EnemyStatExponentForTier(req.kind, eff_tier), req.curve, 1,
                                 EnemyStatCap(req.kind));
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        const int resolved_party_lvl =
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
        const double mult =
            WorldTierStatMult(
                EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level), req.kind) *
            BossDragonTrialStatMult(req.world_tier, is_boss, req.kind, req.boss_scaling_mode);
        out = EvalCurveFactor(out, mult, EnemyStatCap(req.kind));
    }
    if (level_changed || req.world_tier != kWorldTierNeutral)
    {
        const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
        double stat_mult = profile.enemy_stat_mult;
        if (req.kind == EnemyStatKind::Hp)
        {
            stat_mult *= profile.enemy_hp_mult;
        }
        else if (req.kind == EnemyStatKind::Defense)
        {
            stat_mult = (1.0 + (kDefenseMultDamp * (profile.enemy_stat_mult - 1.0))) *
                        profile.enemy_def_mult;
        }
        if (stat_mult != 1.0)
        {
            out = EvalCurveFactor(out, stat_mult, EnemyStatCap(req.kind));
        }
    }
    if (is_boss && (level_changed || req.world_tier > kWorldTierNeutral) &&
        (req.kind == EnemyStatKind::Hp || req.kind == EnemyStatKind::Power ||
         req.kind == EnemyStatKind::Intelligence))
    {
        const double pressure = EffectiveBossPressureMult(req.curve, req.overdrive_scaling);
        if (pressure > 1.0)
        {
            out = EvalCurveFactor(out, pressure, EnemyStatCap(req.kind));
        }
    }
    return out;
}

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

[[nodiscard]] inline std::int64_t EvalPhysicalDefenderStat(const CombatStatBlock& def) noexcept
{
    if (def.defense <= 0)
    {
        return 0;
    }
    return def.defense + (def.agility / kBreathDefAgiOrLvlWeight);
}

[[nodiscard]] inline std::int64_t EvalBreathDefenderStat(const CombatStatBlock& def) noexcept
{
    if (def.max_hp <= 0 && def.level <= 0)
    {
        return 0;
    }
    return (def.max_hp / 2) + (def.level * kBreathDefAgiOrLvlWeight);
}

[[nodiscard]] inline double
EvalEnemyDomainWorldTierMult(EnemyScalingDomain domain, int world_tier, int party_avg_level,
                             int enemy_effective_level, int max_level, bool is_boss,
                             int boss_scaling_mode,
                             EnemyStatKind stat_kind = EnemyStatKind::Power) noexcept
{
    if (world_tier == kWorldTierNeutral)
    {
        return 1.0;
    }
    const int resolved_party_lvl =
        ResolvePartyAvgLevelForWorldTier(party_avg_level, enemy_effective_level);
    const WorldTierProfile p = EvalWorldTierProfile(world_tier, resolved_party_lvl, max_level);
    switch (domain)
    {
    case EnemyScalingDomain::BaseStatHp:
        return p.hp_mult * BossDragonTrialMult(world_tier, is_boss, boss_scaling_mode);
    case EnemyScalingDomain::BaseStatCombat:
        return p.core_mult *
               BossDragonTrialStatMult(world_tier, is_boss, stat_kind, boss_scaling_mode);
    case EnemyScalingDomain::AbilityOutput:
    case EnemyScalingDomain::HealOutput:
        // Boss Dragon Trial stat bonus and curve boss pressure are already baked into enemy stats
        // via HOOK_ENEMY_STAT; do not re-multiply them on stat-derived ability/heal output.
        return p.ability_mult;
    case EnemyScalingDomain::Economy:
    case EnemyScalingDomain::Reward:
    default:
        return 1.0;
    }
}

[[nodiscard]] inline std::int64_t ScaleEnemyBaseAbility(const AbilityScaleRequest& req) noexcept
{
    std::int64_t out = ScaleEnemyAbilityPower(
        req.value, req.enemy_base_level, req.enemy_effective_level, static_cast<int>(req.curve),
        static_cast<int>(req.cap), req.is_boss, req.tier, req.boss_scaling_mode);
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double mult = EvalEnemyDomainWorldTierMult(
        EnemyScalingDomain::AbilityOutput, req.world_tier, req.party_avg_level,
        req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
    if (mult != 1.0)
    {
        out = EvalCurveFactor(out, mult, req.cap);
    }
    return out;
}

[[nodiscard]] inline std::int64_t ScalePartyAbilityByStat(const AbilityScaleRequest& req,
                                                          std::int64_t atk_stat,
                                                          std::int64_t def_stat,
                                                          std::int64_t soft_cap, double cap_pct,
                                                          double half_k, std::int32_t pct) noexcept
{
    const std::int64_t bonus_pct =
        EvalBoundedStatBonusPct(atk_stat, soft_cap, cap_pct, half_k, pct, true, req.curve,
                                req.extra_edge_pct, req.comeback_pct, req.overdrive_scaling);
    const std::int64_t base = ScalePercentRoundPositive(req.value, bonus_pct, req.cap);
    return ApplyOpposedModifier(base, atk_stat, def_stat, pct, req.curve, req.cap);
}

[[nodiscard]] inline std::int64_t
ApplyEnemyOpposedModifier(std::int64_t value, std::int64_t atk_stat, std::int64_t def_stat,
                          std::int32_t scaling_pct, ScaleCurve curve, std::int64_t cap,
                          std::int64_t max_upward_pct) noexcept
{
    const std::int64_t raw_pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    const std::int64_t clamped_pct = std::min(raw_pct, max_upward_pct);
    if (clamped_pct == kPercent)
    {
        return value;
    }
    return ScalePercentRoundPositive(value, clamped_pct, cap);
}

[[nodiscard]] inline std::int64_t ScaleAbilityDamage(const AbilityScaleRequest& req) noexcept
{
    if (req.value <= 0 || (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return req.value;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
        if (!req.is_party)
        {
            return ApplyEnemyOpposedModifier(ScaleEnemyBaseAbility(req), req.attacker.intelligence,
                                             req.defender.intelligence, req.magic_int_scaling,
                                             req.curve, req.cap, kEnemyMagicOpposedMaxPct);
        }
        return ScalePartyAbilityByStat(req, req.attacker.intelligence, req.defender.intelligence,
                                       kMagicIntSoftCap, profile.magic_cap_pct, kMagicIntHalfK,
                                       req.magic_int_scaling);
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
    {
        const std::int64_t atk =
            req.category == AbilityScaleCategory::PhysicalAttack
                ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
                : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
        const std::int64_t def = EvalPhysicalDefenderStat(req.defender);
        if (!req.is_party)
        {
            return ApplyEnemyOpposedModifier(req.value, atk, def, req.skill_pwr_scaling, req.curve,
                                             req.cap, kEnemyPhysicalOpposedMaxPct);
        }
        return ScalePartyAbilityByStat(req, atk, def, kSkillStatSoftCap, profile.skill_cap_pct,
                                       kSkillPwrHalfK, req.skill_pwr_scaling);
    }
    case AbilityScaleCategory::Breath:
    {
        const std::int32_t setting =
            req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
        const std::int64_t base =
            req.is_party
                ? ScaleBreathValue(req.value, req.attacker.max_hp, req.skill_pwr_scaling,
                                   req.magic_int_scaling, true, req.curve, req.extra_edge_pct,
                                   req.comeback_pct, req.cap, req.overdrive_scaling)
                : req.value;
        return req.is_party
                   ? ApplyOpposedModifier(base, req.attacker.max_hp,
                                          EvalBreathDefenderStat(req.defender), setting, req.curve,
                                          req.cap)
                   : ApplyEnemyOpposedModifier(base, req.attacker.max_hp,
                                               EvalBreathDefenderStat(req.defender), setting,
                                               req.curve, req.cap, kEnemyMagicOpposedMaxPct);
    }
    case AbilityScaleCategory::DrainHp:
    {
        if (!req.is_party)
        {
            return req.value;
        }
        const bool phys = req.primary_axis == AbilityStatAxis::Power;
        const std::int64_t atk = phys ? req.attacker.power : req.attacker.intelligence;
        const std::int64_t def =
            phys ? EvalPhysicalDefenderStat(req.defender) : req.defender.intelligence;
        const std::int32_t pct = phys ? req.skill_pwr_scaling : req.magic_int_scaling;
        return ScalePartyAbilityByStat(req, atk, def, phys ? kSkillStatSoftCap : kMagicIntSoftCap,
                                       phys ? profile.skill_cap_pct : profile.magic_cap_pct,
                                       phys ? kSkillPwrHalfK : kMagicIntHalfK, pct);
    }
    case AbilityScaleCategory::DrainAp:
        if (!req.is_party)
        {
            return ApplyEnemyOpposedModifier(ScaleEnemyBaseAbility(req), req.attacker.intelligence,
                                             req.defender.intelligence, req.magic_int_scaling,
                                             req.curve, req.cap, kEnemyMagicOpposedMaxPct);
        }
        return ScalePartyAbilityByStat(req, req.attacker.intelligence, req.defender.intelligence,
                                       kMagicIntSoftCap, profile.magic_cap_pct * kDrainApCapScale,
                                       kMagicIntHalfK, req.magic_int_scaling);
    case AbilityScaleCategory::PercentHp:
    {
        const bool heroic = HeroicBoostActive(req.curve, req.overdrive_scaling);
        if (req.is_party && req.curve != ScaleCurve::Classic &&
            (req.magic_int_scaling != 0 || req.skill_pwr_scaling != 0 || heroic))
        {
            const std::int32_t bonus =
                profile.percent_hp_bonus_pct + (heroic ? kOverdriveComebackBonusPct : 0);
            return ScalePercentRoundPositive(req.value, kPercent + bonus, req.cap);
        }
        return req.value;
    }
    default:
        return req.value;
    }
}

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

[[nodiscard]] inline std::int64_t ScaleHealAmount(const HealScaleRequest& req) noexcept
{
    if (req.value == 0 || (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return req.value;
    }
    const bool enemy_scaled = !req.is_party && req.enemy_base_level > 0 &&
                              req.enemy_effective_level > 0 &&
                              req.enemy_effective_level != req.enemy_base_level;
    const bool wt_enemy = !req.is_party && req.world_tier != kWorldTierNeutral;
    if (!enemy_scaled && !wt_enemy && req.healing_int_scaling == 0)
    {
        return req.value;
    }
    const bool negative = req.value < 0;
    std::int64_t amount = AbsDamageClamped(req.value, req.cap);
    if (!req.is_party)
    {
        amount = ScaleEnemyAbilityPower(amount, req.enemy_base_level, req.enemy_effective_level,
                                        static_cast<int>(req.curve), static_cast<int>(req.cap),
                                        req.is_boss, req.tier, req.boss_scaling_mode);
        if (wt_enemy)
        {
            const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
            const double mult = EvalEnemyDomainWorldTierMult(
                EnemyScalingDomain::HealOutput, req.world_tier, req.party_avg_level,
                req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
            if (mult != 1.0)
            {
                amount = EvalCurveFactor(amount, mult, req.cap);
            }
        }
    }
    else if (req.healing_int_scaling != 0)
    {
        const std::int64_t bonus_pct = EvalBoundedStatBonusPct(
            req.caster_int, kHealIntSoftCap, GetScaleCurveProfile(req.curve).heal_cap_pct,
            kHealIntHalfK, req.healing_int_scaling, true, req.curve, req.extra_edge_pct,
            req.comeback_pct, req.overdrive_scaling);
        amount = ScalePercentRoundPositive(amount, bonus_pct, req.cap);
        const double dt_mult =
            EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
        if (dt_mult != 1.0)
        {
            amount = EvalCurveFactor(amount, dt_mult, req.cap);
        }
    }
    if (req.value > 0 && req.is_party && req.healing_int_scaling != 0 && req.allow_triage)
    {
        const std::int64_t triage_pct = EvalTriageUrgencyPct(req.target_hp, req.target_max_hp);
        if (triage_pct != kPercent)
        {
            amount = ScalePercentRoundPositive(amount, triage_pct, req.cap);
        }
    }
    return negative ? -amount : amount;
}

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

[[nodiscard]] inline std::int64_t ScaleItemEffect(const ItemScaleRequest& req) noexcept
{
    if (req.value == 0)
    {
        return 0;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    if (req.kind == ItemEffectKind::Damage)
    {
        if (req.value < 0)
        {
            return req.value;
        }
        const std::int64_t atk_stat = req.source == ItemUseSource::WeaponEffect
                                          ? std::max(req.user_int, req.user_pwr / 2)
                                          : req.user_int;
        const std::int64_t base = ScaleEnemyAbilityPower(
            req.value, req.enemy_base_level, req.enemy_effective_level, static_cast<int>(req.curve),
            static_cast<int>(req.cap), req.is_boss, req.tier, req.boss_scaling_mode);
        std::int64_t scaled = ApplyPlayerEdgeAndComeback(
            base, atk_stat, kMagicIntSoftCap, kMagicIntDivisor, req.magic_int_scaling, req.is_party,
            req.curve, req.extra_edge_pct, req.comeback_pct, req.cap, req.overdrive_scaling);
        if (req.is_party && req.magic_int_scaling != 0)
        {
            const double od_mult = HeroicBoostActive(req.curve, req.overdrive_scaling)
                                       ? kOverdriveBossPressureMult
                                       : 1.0;
            scaled = EvalCurveFactor(scaled, src_mult * od_mult, req.cap);
        }
        return ApplyOpposedModifier(scaled, atk_stat, req.defender_int, req.magic_int_scaling,
                                    req.curve, req.cap);
    }
    const bool negative = req.value < 0;
    const std::int64_t ref_pool =
        req.kind == ItemEffectKind::RestoreAp ? kRetailPoolRefAp : kRetailPoolRefHp;
    std::int64_t amount = ScaleConsumablePool(
        AbsDamageClamped(req.value, req.cap), req.user_int, req.target_max_pool, ref_pool,
        req.healing_int_scaling, static_cast<int>(req.curve), req.cap);
    if (req.is_party && req.healing_int_scaling != 0)
    {
        const double dt_mult =
            EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
        const std::int32_t edge =
            ResolvePartyEdgePct(req.curve, req.healing_int_scaling, req.overdrive_scaling,
                                req.extra_edge_pct, req.comeback_pct);
        if (edge > 0)
        {
            amount = ClampScaledResult(ApplyPartyFactor(amount, kPercent + edge), 1, req.cap);
        }
        amount = EvalCurveFactor(amount, src_mult * dt_mult, req.cap);
    }
    if (req.is_party && req.healing_int_scaling != 0 && req.kind == ItemEffectKind::HealHp)
    {
        const std::int64_t triage_pct = EvalTriageUrgencyPct(req.target_hp, req.target_max_pool);
        if (triage_pct != kPercent)
        {
            amount = ScalePercentRoundPositive(amount, triage_pct, req.cap);
        }
    }
    return negative ? -amount : amount;
}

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

[[nodiscard]] inline std::int32_t EvalSpellCritChancePct(const SpellCritRequest& req) noexcept
{
    if (req.base_pct <= 0)
    {
        return 0;
    }
    if (req.base_pct >= kPercent)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const std::int64_t eff_int = EvalEffectiveStat(req.caster_int, kMagicIntSoftCap, req.curve);
    const std::int64_t phys_share =
        std::max<std::int32_t>(0, req.caster_phys_crit) / kSpellCritPhysicalShareDivisor;
    const std::int64_t raw =
        static_cast<std::int64_t>(req.base_pct) + (eff_int / kSpellCritIntDivisor) + phys_share;
    const std::int64_t opposed_pct =
        EvalOpposedFactorPct(req.caster_int, req.target_int, kPercent, req.curve);
    const std::int64_t opposed = ScalePercentRoundPositive(raw, opposed_pct, kPercent);
    std::int64_t chance = opposed;
    if (req.is_party)
    {
        const std::int32_t edge =
            EffectivePartyEdgeForCurve(req.curve, kPercent, req.overdrive_scaling);
        chance = ApplyPartyFactor(opposed, kPercent + edge);
        chance +=
            req.rng_bonus_pct + profile.spell_crit_bonus_pct +
            (HeroicBoostActive(req.curve, req.overdrive_scaling) ? kOverdriveSpellCritBonusPct : 0);
    }
    return static_cast<std::int32_t>(
        std::clamp<std::int64_t>(chance, 1, kSpellCritMaxNonGuaranteedPct));
}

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

[[nodiscard]] inline std::int64_t ScaleHazardDamage(const HazardScaleRequest& req) noexcept
{
    if (req.value <= 0 || !req.enemy_scaling_active || req.max_hp <= kFloorDamageRefHp)
    {
        return req.value;
    }
    std::int64_t scaled = ScaleFloorDamage(req.value, req.max_hp, req.enemy_scaling_active);
    if (req.is_party && req.edge_setting_pct != 0)
    {
        scaled = ClampScaledResult(ApplyPartyDrainEdge(scaled, true, req.edge_setting_pct), 1,
                                   kFloorDamageMax);
    }
    return scaled;
}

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

[[nodiscard]] inline std::int64_t ScaleReward(const RewardScaleRequest& req) noexcept
{
    if (req.value <= 0)
    {
        return req.value;
    }
    switch (req.kind)
    {
    case RewardKind::EnemyExp:
    case RewardKind::EnemyZenny:
    {
        if (req.tier == EnemyEncounterTier::ScriptedEvent)
        {
            return req.value;
        }
        bool skip_level = false;
        const EnemyEncounterTier eff_tier =
            EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
        const bool is_exp = req.kind == RewardKind::EnemyExp;
        const bool is_boss = IsBossEncounterTier(eff_tier) ||
                             (req.is_boss && req.tier != EnemyEncounterTier::ScriptedEvent);
        const bool level_changed = !skip_level && req.base_level > 0 && req.effective_level > 0 &&
                                   req.effective_level != req.base_level;
        const std::int64_t cap = is_exp ? kEnemyExpCap : kEnemyZennyCap;
        if (!level_changed && req.world_tier == kWorldTierNeutral)
        {
            return req.value;
        }
        std::int64_t out = req.value;
        if (level_changed)
        {
            const double exp = is_exp ? kEnemyExpExponent : kEnemyZennyExponent;
            out = ScaleRelativeLevel(out, req.effective_level, req.base_level, exp, req.curve, 1,
                                     cap);
            out = ClampScaledResult(
                ApplyPartyFactor(out, kPercent + kPartyEdgeMaxPct +
                                          std::max<std::int32_t>(0, req.extra_edge_pct)),
                1, cap);
        }
        if (req.world_tier != kWorldTierNeutral)
        {
            const int resolved_party_lvl =
                ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
            const WorldTierProfile p =
                EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level);
            out = EvalCurveFactor(out, is_exp ? p.exp_mult : p.zenny_mult, cap);
        }
        const double reward_mult = GetScaleCurveProfile(req.curve).enemy_reward_mult;
        if (reward_mult != 1.0)
        {
            out = EvalCurveFactor(out, reward_mult, cap);
        }
        if (is_boss && req.boss_scaling_mode == kBossScalingTiered &&
            (level_changed || req.world_tier > kWorldTierNeutral))
        {
            out = ScalePercentRoundPositive(out, kPercent + kBossRewardBonusPct, cap);
        }
        return out;
    }
    case RewardKind::ExpShare:
        return ScalePercentRound(req.value, req.factor, req.ceiling);
    case RewardKind::ZennyPayout:
    case RewardKind::ItemCount:
    default:
        return MultiplyCapped(req.value, req.factor, req.ceiling);
    }
}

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

[[nodiscard]] inline ScalingPlan
ScalingSystem::BuildEconomyPlan(const EconomyScaleRequest& req) noexcept
{
    const std::int64_t ceiling =
        (req.kind == EconomyKind::ApCost || req.kind == EconomyKind::DragonApCost) ? kApCostCeiling
                                                                                   : req.ceiling;
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Economy,
        .is_party = true,
        .min_floor = 0,
        .max_ceiling = ceiling,
    };
    if (req.value <= 0)
    {
        return plan;
    }
    if (req.percent <= 0 || !std::isfinite(req.curve_mult) || req.curve_mult <= 0.0)
    {
        return plan.WithClamp(0, 0).WithBaseTier(0.0);
    }
    if (req.percent != kPercent)
    {
        plan = plan.WithStatAxis(static_cast<double>(req.percent) / static_cast<double>(kPercent));
    }
    if (req.curve_mult != 1.0)
    {
        plan = plan.WithEconomyCurve(req.curve_mult);
    }
    return plan.WithClamp(1, ceiling);
}

[[nodiscard]] inline std::int64_t ScaleEconomyPrice(const EconomyScaleRequest& req) noexcept
{
    if (req.value <= 0 || (req.percent == kPercent && req.curve_mult == 1.0))
    {
        return req.value;
    }
    return ScalingSystem::ResolveOnce(ScalingSystem::BuildEconomyPlan(req));
}

// Pure double factor helpers shared by ScalingSystem::Build*Plan for true single-pass rounding.
[[nodiscard]] inline double EvalLevelRatioMult(int target_level, int base_level,
                                               double exponent) noexcept
{
    if (target_level <= 0 || base_level <= 0 || target_level == base_level)
    {
        return 1.0;
    }
    const double ratio = EvalEffectiveGrowthLevel(static_cast<double>(target_level)) /
                         EvalEffectiveGrowthLevel(static_cast<double>(base_level));
    const double factor = std::pow(ratio, exponent);
    return (std::isfinite(factor) && factor > 0.0) ? factor : 1.0;
}

[[nodiscard]] inline double EvalEnemyAbilityLevelMult(int base_level, int effective_level,
                                                      bool is_boss, EnemyEncounterTier tier,
                                                      int boss_scaling_mode) noexcept
{
    if (base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return 1.0;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(tier, is_boss, boss_scaling_mode, skip_level);
    if (skip_level)
    {
        return 1.0;
    }
    return EvalLevelRatioMult(effective_level, base_level, GetEnemyTierExponents(eff_tier).ability);
}

[[nodiscard]] inline double EvalEnemyBaseAbilityMult(const AbilityScaleRequest& req) noexcept
{
    const double lvl_mult =
        EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                  req.tier, req.boss_scaling_mode);
    const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
    const double wt_mult = EvalEnemyDomainWorldTierMult(
        EnemyScalingDomain::AbilityOutput, req.world_tier, req.party_avg_level,
        req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
    return lvl_mult * wt_mult;
}

[[nodiscard]] inline double EvalAbilityOpposedMult(std::int64_t atk_stat, std::int64_t def_stat,
                                                   std::int32_t scaling_pct, ScaleCurve curve,
                                                   std::int64_t max_upward_pct = 0) noexcept
{
    std::int64_t pct = EvalOpposedFactorPct(atk_stat, def_stat, scaling_pct, curve);
    if (max_upward_pct > 0)
    {
        pct = std::min(pct, max_upward_pct);
    }
    return static_cast<double>(pct) / static_cast<double>(kPercent);
}

[[nodiscard]] inline double EvalPercentMult(std::int64_t pct) noexcept
{
    return static_cast<double>(pct) / static_cast<double>(kPercent);
}

[[nodiscard]] inline double EvalPartyAbilityStatMult(const AbilityScaleRequest& req,
                                                     std::int64_t atk_stat, std::int64_t soft_cap,
                                                     double cap_pct, double half_k,
                                                     std::int32_t pct) noexcept
{
    return EvalPercentMult(EvalBoundedStatBonusPct(atk_stat, soft_cap, cap_pct, half_k, pct, true,
                                                   req.curve, req.extra_edge_pct, req.comeback_pct,
                                                   req.overdrive_scaling));
}

struct AbilityPlanRatios
{
    double stat_mult = 1.0;
    double opposed_mult = 1.0;
};

[[nodiscard]] inline AbilityPlanRatios
EvalPartyPhysRatios(const AbilityScaleRequest& req, const ScaleCurveProfile& profile) noexcept
{
    const std::int64_t atk =
        req.category == AbilityScaleCategory::PhysicalAttack
            ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
            : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
    return {
        .stat_mult = EvalPartyAbilityStatMult(req, atk, kSkillStatSoftCap, profile.skill_cap_pct,
                                              kSkillPwrHalfK, req.skill_pwr_scaling),
        .opposed_mult = EvalAbilityOpposedMult(atk, EvalPhysicalDefenderStat(req.defender),
                                               req.skill_pwr_scaling, req.curve),
    };
}

[[nodiscard]] inline AbilityPlanRatios
EvalPartyBreathRatios(const AbilityScaleRequest& req, const ScaleCurveProfile& profile) noexcept
{
    const std::int32_t setting =
        req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
    double stat_mult = 1.0;
    if (req.attacker.max_hp > 0 && setting != 0)
    {
        stat_mult = EvalPartyAbilityStatMult(req, req.attacker.max_hp, kBreathHpSoftCap,
                                             profile.breath_cap_pct, kBreathHpHalfK, setting);
    }
    return {
        .stat_mult = stat_mult,
        .opposed_mult = EvalAbilityOpposedMult(
            req.attacker.max_hp, EvalBreathDefenderStat(req.defender), setting, req.curve),
    };
}

[[nodiscard]] inline AbilityPlanRatios
EvalPartyDrainHpRatios(const AbilityScaleRequest& req, const ScaleCurveProfile& profile) noexcept
{
    const bool phys = req.primary_axis == AbilityStatAxis::Power;
    const std::int64_t atk = phys ? req.attacker.power : req.attacker.intelligence;
    const std::int64_t def =
        phys ? EvalPhysicalDefenderStat(req.defender) : req.defender.intelligence;
    const std::int32_t pct = phys ? req.skill_pwr_scaling : req.magic_int_scaling;
    return {
        .stat_mult = EvalPartyAbilityStatMult(req, atk, phys ? kSkillStatSoftCap : kMagicIntSoftCap,
                                              phys ? profile.skill_cap_pct : profile.magic_cap_pct,
                                              phys ? kSkillPwrHalfK : kMagicIntHalfK, pct),
        .opposed_mult = EvalAbilityOpposedMult(atk, def, pct, req.curve),
    };
}

[[nodiscard]] inline double EvalPartyPercentHpMult(const AbilityScaleRequest& req,
                                                   const ScaleCurveProfile& profile) noexcept
{
    const bool heroic = HeroicBoostActive(req.curve, req.overdrive_scaling);
    if (req.curve == ScaleCurve::Classic ||
        (req.magic_int_scaling == 0 && req.skill_pwr_scaling == 0 && !heroic))
    {
        return 1.0;
    }
    const std::int32_t bonus =
        profile.percent_hp_bonus_pct + (heroic ? kOverdriveComebackBonusPct : 0);
    return EvalPercentMult(kPercent + bonus);
}

[[nodiscard]] inline ScalingPlan BuildPartyAbilityPlan(const AbilityScaleRequest& req,
                                                       ScalingPlan plan) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    AbilityPlanRatios ratios{};
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
        ratios.stat_mult =
            EvalPartyAbilityStatMult(req, req.attacker.intelligence, kMagicIntSoftCap,
                                     profile.magic_cap_pct, kMagicIntHalfK, req.magic_int_scaling);
        ratios.opposed_mult = EvalAbilityOpposedMult(
            req.attacker.intelligence, req.defender.intelligence, req.magic_int_scaling, req.curve);
        break;
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
        ratios = EvalPartyPhysRatios(req, profile);
        break;
    case AbilityScaleCategory::Breath:
        ratios = EvalPartyBreathRatios(req, profile);
        break;
    case AbilityScaleCategory::DrainHp:
        ratios = EvalPartyDrainHpRatios(req, profile);
        break;
    case AbilityScaleCategory::DrainAp:
        ratios.stat_mult = EvalPartyAbilityStatMult(
            req, req.attacker.intelligence, kMagicIntSoftCap,
            profile.magic_cap_pct * kDrainApCapScale, kMagicIntHalfK, req.magic_int_scaling);
        ratios.opposed_mult = EvalAbilityOpposedMult(
            req.attacker.intelligence, req.defender.intelligence, req.magic_int_scaling, req.curve);
        break;
    case AbilityScaleCategory::PercentHp:
        ratios.stat_mult = EvalPartyPercentHpMult(req, profile);
        break;
    default:
        break;
    }
    if (ratios.stat_mult != 1.0)
    {
        plan = plan.WithStatAxis(ratios.stat_mult);
    }
    if (ratios.opposed_mult != 1.0)
    {
        plan = plan.WithCurveEdge(ratios.opposed_mult);
    }
    return plan;
}

[[nodiscard]] inline ScalingPlan BuildEnemyAbilityPlan(const AbilityScaleRequest& req,
                                                       ScalingPlan plan) noexcept
{
    double ratio = 1.0;
    switch (req.category)
    {
    case AbilityScaleCategory::MagicAttack:
    case AbilityScaleCategory::Dragon:
    case AbilityScaleCategory::DrainAp:
        ratio = EvalEnemyBaseAbilityMult(req) *
                EvalAbilityOpposedMult(req.attacker.intelligence, req.defender.intelligence,
                                       req.magic_int_scaling, req.curve, kEnemyMagicOpposedMaxPct);
        break;
    case AbilityScaleCategory::PhysicalAttack:
    case AbilityScaleCategory::HybridPhysical:
    {
        const std::int64_t atk =
            req.category == AbilityScaleCategory::PhysicalAttack
                ? (req.attacker.power + (req.attacker.agility / kSkillAgiHalfDivisor))
                : EvalCompositeStat(req.attacker, req.primary_axis, req.secondary_axis);
        ratio =
            EvalAbilityOpposedMult(atk, EvalPhysicalDefenderStat(req.defender),
                                   req.skill_pwr_scaling, req.curve, kEnemyPhysicalOpposedMaxPct);
        break;
    }
    case AbilityScaleCategory::Breath:
    {
        const std::int32_t setting =
            req.skill_pwr_scaling != 0 ? req.skill_pwr_scaling : req.magic_int_scaling;
        ratio = EvalAbilityOpposedMult(req.attacker.max_hp, EvalBreathDefenderStat(req.defender),
                                       setting, req.curve, kEnemyMagicOpposedMaxPct);
        break;
    }
    case AbilityScaleCategory::DrainHp:
    default:
        ratio = 1.0;
        break;
    }
    if (ratio != 1.0)
    {
        plan = plan.WithStatAxis(ratio);
    }
    return plan;
}

[[nodiscard]] inline ScalingPlan ScalingSystem::BuildAbilityPlan(const AbilityScaleRequest& req,
                                                                 bool absorbed_element) noexcept
{
    const bool enemy_stats_baked = !req.is_party;
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = absorbed_element ? OutcomeKind::AbsorbedElement : OutcomeKind::Damage,
        .is_party = req.is_party,
        .enemy_stats_scaled = enemy_stats_baked,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (absorbed_element || req.value <= 0 ||
        (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return plan;
    }
    return req.is_party ? BuildPartyAbilityPlan(req, plan) : BuildEnemyAbilityPlan(req, plan);
}

[[nodiscard]] inline ScalingPlan ScalingSystem::BuildHealPlan(const HealScaleRequest& req,
                                                              bool restore_ap) noexcept
{
    const OutcomeKind kind = restore_ap ? OutcomeKind::RestoreAp : OutcomeKind::Heal;
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = kind,
        .is_party = req.is_party,
        .enemy_stats_scaled = !req.is_party,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (req.value == 0 || (!req.is_party && req.tier == EnemyEncounterTier::ScriptedEvent))
    {
        return plan;
    }
    if (!req.is_party)
    {
        const double lvl_mult =
            EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level, req.is_boss,
                                      req.tier, req.boss_scaling_mode);
        const bool is_boss = req.is_boss || IsBossEncounterTier(req.tier);
        const double wt_mult = EvalEnemyDomainWorldTierMult(
            EnemyScalingDomain::HealOutput, req.world_tier, req.party_avg_level,
            req.enemy_effective_level, req.max_level, is_boss, req.boss_scaling_mode);
        const double ratio = lvl_mult * wt_mult;
        return ratio != 1.0 ? plan.WithStatAxis(ratio) : plan;
    }
    if (req.healing_int_scaling == 0)
    {
        return plan;
    }
    const double bonus_mult = EvalPercentMult(EvalBoundedStatBonusPct(
        req.caster_int, kHealIntSoftCap, GetScaleCurveProfile(req.curve).heal_cap_pct,
        kHealIntHalfK, req.healing_int_scaling, true, req.curve, req.extra_edge_pct,
        req.comeback_pct, req.overdrive_scaling));
    const double dt_mult =
        EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
    if (bonus_mult != 1.0)
    {
        plan = plan.WithStatAxis(bonus_mult);
    }
    if (dt_mult != 1.0)
    {
        plan = plan.WithCurveEdge(dt_mult);
    }
    if (req.value > 0 && req.is_party && !restore_ap && req.allow_triage)
    {
        const double triage_mult =
            EvalPercentMult(EvalTriageUrgencyPct(req.target_hp, req.target_max_hp));
        if (triage_mult != 1.0)
        {
            plan = plan.WithTriage(triage_mult);
        }
    }
    return plan;
}

[[nodiscard]] inline double EvalConsumablePoolMult(const ItemScaleRequest& req,
                                                   const ScaleCurveProfile& profile) noexcept
{
    const std::int64_t ref_pool =
        req.kind == ItemEffectKind::RestoreAp ? kRetailPoolRefAp : kRetailPoolRefHp;
    double mult = 1.0;
    if (ref_pool > 0 && req.target_max_pool > ref_pool)
    {
        mult *= std::sqrt(static_cast<double>(req.target_max_pool) / static_cast<double>(ref_pool));
    }
    if (req.healing_int_scaling != 0)
    {
        mult *= EvalPercentMult(
            EvalBoundedStatBonusPct(req.user_int, kHealIntSoftCap, profile.heal_cap_pct,
                                    kHealIntHalfK * kConsumableIntScaleFactor,
                                    req.healing_int_scaling, false, req.curve, 0, 0, false));
    }
    return mult;
}

[[nodiscard]] inline ScalingPlan BuildConsumableItemPlan(const ItemScaleRequest& req,
                                                         ScalingPlan plan) noexcept
{
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    double stat_mult = EvalConsumablePoolMult(req, profile);
    if (!req.is_party || req.healing_int_scaling == 0)
    {
        return stat_mult != 1.0 ? plan.WithStatAxis(stat_mult) : plan;
    }
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    const std::int32_t edge =
        ResolvePartyEdgePct(req.curve, req.healing_int_scaling, req.overdrive_scaling,
                            req.extra_edge_pct, req.comeback_pct);
    if (edge > 0)
    {
        stat_mult *= EvalPercentMult(kPercent + edge);
    }
    const double curve_mult =
        src_mult * EvalDynamicDifficultyCoupling(req.world_tier, 1, req.curve).heal_item_mult;
    if (curve_mult != 1.0)
    {
        plan = plan.WithCurveEdge(curve_mult);
    }
    if (req.kind == ItemEffectKind::HealHp)
    {
        const double triage_mult =
            EvalPercentMult(EvalTriageUrgencyPct(req.target_hp, req.target_max_pool));
        if (triage_mult != 1.0)
        {
            plan = plan.WithTriage(triage_mult);
        }
    }
    return stat_mult != 1.0 ? plan.WithStatAxis(stat_mult) : plan;
}

[[nodiscard]] inline ScalingPlan ScalingSystem::BuildItemPlan(const ItemScaleRequest& req,
                                                              bool absorbed_element) noexcept
{
    OutcomeKind kind = OutcomeKind::Damage;
    if (absorbed_element)
    {
        kind = OutcomeKind::AbsorbedElement;
    }
    else if (req.kind == ItemEffectKind::HealHp)
    {
        kind = OutcomeKind::Heal;
    }
    else if (req.kind == ItemEffectKind::RestoreAp)
    {
        kind = OutcomeKind::RestoreAp;
    }
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = kind,
        .is_party = req.is_party,
        .enemy_stats_scaled = !req.is_party,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = req.cap > 0 ? req.cap : kDamageCapUncapped,
    };
    if (absorbed_element || req.value == 0)
    {
        return plan;
    }
    if (req.kind != ItemEffectKind::Damage)
    {
        return BuildConsumableItemPlan(req, plan);
    }
    if (req.value < 0)
    {
        return plan;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    const double src_mult = req.source == ItemUseSource::WeaponEffect ? profile.weapon_effect_mult
                                                                      : profile.item_effect_mult;
    const std::int64_t atk_stat = req.source == ItemUseSource::WeaponEffect
                                      ? std::max(req.user_int, req.user_pwr / 2)
                                      : req.user_int;
    double stat_mult = EvalEnemyAbilityLevelMult(req.enemy_base_level, req.enemy_effective_level,
                                                 req.is_boss, req.tier, req.boss_scaling_mode);
    if (req.magic_int_scaling != 0)
    {
        stat_mult *= EvalPercentMult(ScaleCombatPercentWithCurve(
            atk_stat, kMagicIntSoftCap, kMagicIntDivisor, req.magic_int_scaling, req.is_party,
            req.curve, req.extra_edge_pct, req.comeback_pct, 1, req.overdrive_scaling));
    }
    if (req.is_party && req.magic_int_scaling != 0)
    {
        const double od_mult =
            HeroicBoostActive(req.curve, req.overdrive_scaling) ? kOverdriveBossPressureMult : 1.0;
        stat_mult *= src_mult * od_mult;
    }
    const double opposed_mult =
        EvalAbilityOpposedMult(atk_stat, req.defender_int, req.magic_int_scaling, req.curve);
    if (stat_mult != 1.0)
    {
        plan = plan.WithStatAxis(stat_mult);
    }
    if (opposed_mult != 1.0)
    {
        plan = plan.WithCurveEdge(opposed_mult);
    }
    return plan;
}

[[nodiscard]] inline ScalingPlan
ScalingSystem::BuildRewardPlan(const RewardScaleRequest& req) noexcept
{
    std::int64_t ceiling = req.ceiling;
    if (req.kind == RewardKind::EnemyExp)
    {
        ceiling = kEnemyExpCap;
    }
    else if (req.kind == RewardKind::EnemyZenny)
    {
        ceiling = kEnemyZennyCap;
    }
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Reward,
        .is_party = true,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = ceiling,
    };
    if (req.value <= 0)
    {
        return plan;
    }
    if (req.kind != RewardKind::EnemyExp && req.kind != RewardKind::EnemyZenny)
    {
        const double factor_mult = req.kind == RewardKind::ExpShare
                                       ? EvalPercentMult(req.factor)
                                       : static_cast<double>(req.factor);
        return factor_mult != 1.0 ? plan.WithBaseTier(factor_mult) : plan;
    }
    if (req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return plan;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_exp = req.kind == RewardKind::EnemyExp;
    const bool is_boss = IsBossEncounterTier(eff_tier) ||
                         (req.is_boss && req.tier != EnemyEncounterTier::ScriptedEvent);
    const bool level_changed = !skip_level && req.base_level > 0 && req.effective_level > 0 &&
                               req.effective_level != req.base_level;
    if (!level_changed && req.world_tier == kWorldTierNeutral)
    {
        return plan;
    }
    double base_mult = 1.0;
    if (level_changed)
    {
        const double exp = is_exp ? kEnemyExpExponent : kEnemyZennyExponent;
        base_mult *= EvalLevelRatioMult(req.effective_level, req.base_level, exp) *
                     EvalPercentMult(kPercent + kPartyEdgeMaxPct +
                                     std::max<std::int32_t>(0, req.extra_edge_pct));
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        const int resolved_party_lvl =
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
        const WorldTierProfile p =
            EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level);
        base_mult *= is_exp ? p.exp_mult : p.zenny_mult;
    }
    base_mult *= GetScaleCurveProfile(req.curve).enemy_reward_mult;
    if (base_mult != 1.0)
    {
        plan = plan.WithBaseTier(base_mult);
    }
    if (is_boss && req.boss_scaling_mode == kBossScalingTiered &&
        (level_changed || req.world_tier > kWorldTierNeutral))
    {
        plan = plan.WithDifficultyBonus(EvalPercentMult(kPercent + kBossRewardBonusPct));
    }
    return plan;
}

[[nodiscard]] inline ScalingPlan
ScalingSystem::BuildEnemyStatPlan(const EnemyStatScaleRequest& req) noexcept
{
    const std::int64_t cap = req.at_sentinel
                                 ? std::max<std::int64_t>(EnemyStatCap(req.kind), req.value)
                                 : EnemyStatCap(req.kind);
    ScalingPlan plan{
        .base_value = req.value,
        .outcome = OutcomeKind::Stat,
        .is_party = false,
        .enemy_stats_scaled = false,
        .min_floor = req.value == 0 ? 0 : 1,
        .max_ceiling = cap,
    };
    if (req.at_sentinel || req.value <= 0 || req.tier == EnemyEncounterTier::ScriptedEvent)
    {
        return plan;
    }
    bool skip_level = false;
    const EnemyEncounterTier eff_tier =
        EffectiveEnemyTierForScaling(req.tier, req.is_boss, req.boss_scaling_mode, skip_level);
    const bool is_boss = IsBossEncounterTier(eff_tier) ||
                         (req.is_boss && req.tier != EnemyEncounterTier::ScriptedEvent);
    const bool level_changed = !skip_level && req.base_level > 0 && req.effective_level > 0 &&
                               req.effective_level != req.base_level;
    if (!level_changed && req.world_tier == kWorldTierNeutral)
    {
        return plan;
    }
    double base_mult = 1.0;
    if (level_changed)
    {
        base_mult *= EvalLevelRatioMult(req.effective_level, req.base_level,
                                        EnemyStatExponentForTier(req.kind, eff_tier));
    }
    if (req.world_tier != kWorldTierNeutral)
    {
        const int resolved_party_lvl =
            ResolvePartyAvgLevelForWorldTier(req.party_avg_level, req.effective_level);
        base_mult *=
            WorldTierStatMult(
                EvalWorldTierProfile(req.world_tier, resolved_party_lvl, req.max_level), req.kind) *
            BossDragonTrialStatMult(req.world_tier, is_boss, req.kind, req.boss_scaling_mode);
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(req.curve);
    double stat_mult = profile.enemy_stat_mult;
    if (req.kind == EnemyStatKind::Hp)
    {
        stat_mult *= profile.enemy_hp_mult;
    }
    else if (req.kind == EnemyStatKind::Defense)
    {
        stat_mult =
            (1.0 + (kDefenseMultDamp * (profile.enemy_stat_mult - 1.0))) * profile.enemy_def_mult;
    }
    base_mult *= stat_mult;
    if (base_mult != 1.0)
    {
        plan = plan.WithBaseTier(base_mult);
    }
    if (is_boss && (level_changed || req.world_tier > kWorldTierNeutral) &&
        (req.kind == EnemyStatKind::Hp || req.kind == EnemyStatKind::Power ||
         req.kind == EnemyStatKind::Intelligence))
    {
        const double pressure = EffectiveBossPressureMult(req.curve, req.overdrive_scaling);
        if (pressure > 1.0)
        {
            plan = plan.WithBossPressure(pressure);
        }
    }
    return plan;
}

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

[[nodiscard]] inline std::uint32_t EvalPostTableExp(int row_index, int vanilla_rows,
                                                    std::uint64_t base, std::uint64_t step,
                                                    std::uint64_t ceiling,
                                                    ScaleCurve curve) noexcept
{
    const auto k = static_cast<std::uint64_t>(std::max(0, row_index - (vanilla_rows - 1)));
    if (curve == ScaleCurve::Classic)
    {
        if (step > 0U && k > (ceiling > base ? (ceiling - base) / step : 0U))
        {
            return static_cast<std::uint32_t>(std::min<std::uint64_t>(ceiling, UINT32_MAX));
        }
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(
            base + (step * k), std::min<std::uint64_t>(ceiling, UINT32_MAX)));
    }
    const double exp = GetScaleCurveProfile(curve).post_table_exp;
    const double extra = static_cast<double>(step) * std::pow(static_cast<double>(k), exp);
    const double total = static_cast<double>(base) + extra;
    const double limit = static_cast<double>(std::min<std::uint64_t>(ceiling, UINT32_MAX));
    if (!std::isfinite(total) || total >= limit)
    {
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(ceiling, UINT32_MAX));
    }
    return static_cast<std::uint32_t>(std::max(0.0, std::round(total)));
}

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

[[nodiscard]] constexpr std::int64_t EvalLearnDenomFair(std::int64_t denom, int attempts) noexcept
{
    if (denom <= 1)
    {
        return denom;
    }
    if (attempts >= 4)
    {
        return 1;
    }
    const std::int64_t start =
        std::min<std::int64_t>(denom, std::max<std::int64_t>(1, ((denom * 2) + 2) / 3));
    const std::int64_t shifted = start >> std::clamp(attempts, 0, 7);
    return std::max<std::int64_t>(1, shifted);
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomSmooth(std::int64_t denom, int attempts) noexcept
{
    if (denom <= 1)
    {
        return denom;
    }
    if (attempts >= 3)
    {
        return 1;
    }
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 1) / 2), 8);
    const std::int64_t shifted = start >> std::clamp(attempts, 0, 3);
    return std::max<std::int64_t>(1, shifted);
}

[[nodiscard]] constexpr std::int64_t EvalLearnDenomFast(std::int64_t denom, int attempts) noexcept
{
    if (denom <= 1)
    {
        return denom;
    }
    if (attempts >= 2)
    {
        return 1;
    }
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 3) / 4), 4);
    const std::int64_t shifted = start >> std::clamp(attempts, 0, 2);
    return std::max<std::int64_t>(1, shifted);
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

[[nodiscard]] constexpr std::int32_t
EvalFormationBonusDelta(int formation, int slot, FormationBonusKind kind, std::int32_t syn) noexcept
{
    struct FormationBonusRule
    {
        int formation;
        int required_slot;
        FormationBonusKind kind;
        bool use_half;
        bool negative;
    };

    constexpr int kAnySlot = -1;
    constexpr int kFormationAttack = 1;
    constexpr int kFormationDefense = 2;
    constexpr int kFormationChain = 3;
    constexpr int kFormationMagic = 4;
    constexpr int kFormationRefuge = 5;
    constexpr int kRefugeRegenSlot = 2;
    constexpr int kPercentHalf = 50;
    constexpr std::array<FormationBonusRule, 6> kRules = {{
        {kFormationAttack, 0, FormationBonusKind::Offense, false, false},
        {kFormationDefense, kAnySlot, FormationBonusKind::Defense, true, true},
        {kFormationChain, kAnySlot, FormationBonusKind::Offense, true, false},
        {kFormationMagic, kAnySlot, FormationBonusKind::Magic, false, false},
        {kFormationRefuge, kRefugeRegenSlot, FormationBonusKind::Heal, false, false},
        {kFormationRefuge, kRefugeRegenSlot, FormationBonusKind::Regen, false, false},
    }};
    const std::int32_t half = std::max<std::int32_t>(1, syn / 2);
    for (const FormationBonusRule& rule : kRules)
    {
        if (rule.formation != formation || rule.kind != kind)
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

[[nodiscard]] inline std::int64_t EvalElementalPropertyScalePct(std::int64_t element_dmg_mod,
                                                                bool is_party_attacker,
                                                                bool is_undead_target,
                                                                bool is_dragon_action,
                                                                ScaleCurve curve) noexcept
{
    constexpr std::int64_t kWeakBonusCapPct = 160;
    constexpr std::int64_t kUndeadHolyBonusPct = 8;
    constexpr std::int64_t kDragonSynergyPct = 6;
    if (!is_party_attacker || curve == ScaleCurve::Classic || element_dmg_mod <= 0)
    {
        return kPercent;
    }
    const ScaleCurveProfile profile = GetScaleCurveProfile(curve);
    std::int64_t mult_pct = kPercent;
    if (element_dmg_mod > kPercent && profile.weakness_mult > 1.0)
    {
        mult_pct = std::clamp<std::int64_t>(
            std::llround(static_cast<double>(kPercent) * profile.weakness_mult), kPercent,
            kWeakBonusCapPct);
    }
    else if (element_dmg_mod < kPercent && profile.resistance_pen_pct > 0)
    {
        mult_pct += profile.resistance_pen_pct;
    }
    if (is_undead_target && profile.weakness_mult > 1.0)
    {
        mult_pct += kUndeadHolyBonusPct;
    }
    if (is_dragon_action && profile.formation_synergy_pct > 0)
    {
        mult_pct += kDragonSynergyPct;
    }
    return mult_pct;
}

inline constexpr int kDirectorOff = 0;
inline constexpr int kDirectorGentle = 1;
inline constexpr int kDirectorStandard = 2;
inline constexpr int kDirectorAggressive = 3;
inline constexpr int kMaxDirectorMode = 3;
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
};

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
}

constexpr void EnterDirectorShift(DragonTrialDirectorState& state, int delta,
                                  DirectorPhase shift_phase) noexcept
{
    state.active_tier = std::clamp(state.active_tier + delta, kWorldTierMin, kWorldTierMax);
    state.phase = shift_phase;
    state.stomp_streak = 0;
    state.struggle_streak = 0;
    state.cooldown_battles = kDirectorCooldownBattles;
}

[[nodiscard]] constexpr bool IsCleanStompSample(const DirectorBattleSample& sample) noexcept
{
    return sample.turns <= kDirectorStompTurnsMax &&
           sample.avg_party_hp_pct >= kDirectorStompHpMinPct && sample.ko_count == 0 &&
           !sample.party_wiped;
}

[[nodiscard]] constexpr bool IsGruelingWinSample(const DirectorBattleSample& sample) noexcept
{
    return sample.ko_count >= kDirectorGruelingKoMin ||
           sample.avg_party_hp_pct < kDirectorGruelingHpMaxPct ||
           sample.turns >= kDirectorGruelingTurnsMin;
}

constexpr void ApplyDirectorBattleOutcome(DragonTrialDirectorState& state, int mode,
                                          const DirectorBattleSample& sample) noexcept
{
    if (sample.party_wiped || sample.escaped_struggle)
    {
        EnterDirectorShift(state, -1, DirectorPhase::Relief);
        return;
    }
    if (IsCleanStompSample(sample))
    {
        state.struggle_streak = 0;
        ++state.stomp_streak;
        if (state.stomp_streak >= DirectorStompThreshold(mode))
        {
            EnterDirectorShift(state, 1, DirectorPhase::Escalating);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    if (IsGruelingWinSample(sample))
    {
        state.stomp_streak = 0;
        ++state.struggle_streak;
        if (state.struggle_streak >= kDirectorGruelingStreakThreshold)
        {
            EnterDirectorShift(state, -1, DirectorPhase::Relief);
            return;
        }
        state.phase = DirectorPhase::Steady;
        return;
    }
    state.stomp_streak = 0;
    state.struggle_streak = 0;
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
