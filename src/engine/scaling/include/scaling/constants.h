#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace scaling
{
// Core units and fixed-point scales.
inline constexpr int kPercent = 100;
inline constexpr int kPartyEdgeMaxPct = 10;
inline constexpr std::uint64_t kFixedPointScale = 10000U;
inline constexpr double kEnemyLevelAnchor = 2.0;
inline constexpr double kMaxSettingFactorForHyperbolic = 1.5;

// Core ABI and neutral sentinel constants shared by the scaling subsystem.
inline constexpr int kBattleStatCap = 32767; // Battle_ScaleStat / s16
inline constexpr int kDamageCapUncapped = 32767; // BattleTurn.hp_change / s16
inline constexpr int kBossScalingNative = 0;
inline constexpr int kBossScalingMatched = 1;
inline constexpr int kBossScalingTiered = 2;
inline constexpr int kMaxBossScalingMode = 2;
inline constexpr int kEnemyPackDefault = 0;
inline constexpr int kEnemyPackOff = kEnemyPackDefault;
inline constexpr int kEnemyPackSubtle = 1;
inline constexpr int kEnemyPackBalanced = 2;
inline constexpr int kEnemyPackSwarm = 3;
inline constexpr int kEnemyPackAdaptive = 4;
inline constexpr int kMaxEnemyPackScaling = 4;
inline constexpr int kMaxLevelRetail = 99;
inline constexpr int kMaxLevelUnlocked = 255;
inline constexpr int kWorldTierNeutral = 0;
inline constexpr int kEnemyLevelCap = 255;
inline constexpr int kMaxScaleCurve = 4;

// Encounter tiers and enemy families.
enum class EnemyEncounterTier : std::uint8_t
{
    Normal = 0,
    ScriptedEvent = 1,
    MiniBoss = 2,
    MajorBoss = 3,
    SuperBoss = 4,
};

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
inline constexpr std::int64_t kSafeRewardCeiling =
    2'000'000'000; // s32 compare in Char_ApplyLevelUps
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
inline constexpr int kApCostCeiling = 255;

// Area scaling, field regen, difficulty, and setting bounds.
inline constexpr int kAreaScalingOff = 0;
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
inline constexpr int kAreaScalingOffsetUIMin = -25;
inline constexpr int kAreaScalingOffsetUIMax = 25;
inline constexpr int kAreaScalingTargetUIMin = 0;
inline constexpr int kAreaScalingTargetUIMax = kEnemyLevelCap;

inline constexpr int kFieldStepRegenOff = 0;
inline constexpr int kFieldStepRegenLight = 1;
inline constexpr int kFieldStepRegenMedium = 2;
inline constexpr int kFieldStepRegenStrong = 3;
inline constexpr int kFieldStepRegenCustom = 4;
inline constexpr int kFieldStepRegenPercentMin = -200;
inline constexpr int kFieldStepRegenPercentMax = 300;
inline constexpr int kFieldStepRegenPercentUIMin = -100;
inline constexpr int kFieldStepRegenPercentUIMax = 200;
inline constexpr int kFieldStepRegenDefault = kFieldStepRegenLight;
inline constexpr int kFieldStepRegenDefaultPercent = 50;

inline constexpr int kCombatScalingMinPercent = -200;
inline constexpr int kCombatScalingMaxPercent = 300;
inline constexpr int kCombatScalingUIMinPercent = -100;
inline constexpr int kCombatScalingUIMaxPercent = 200;
inline constexpr int kCombatScalingStepPercent = 5;

inline constexpr int kFastRunSpeedMinPercent = 50;
inline constexpr int kFastRunSpeedMaxPercent = 300;
inline constexpr int kFastRunSpeedDefaultPercent = 150;
inline constexpr int kFastRunSpeedUIMinPercent = 50;
inline constexpr int kFastRunSpeedUIMaxPercent = 250;

inline constexpr int kDifficultyModeOff = 0;
inline constexpr int kDifficultyModeDragonTrial = 1;
inline constexpr int kDifficultyModeEnemyLevel = 2;
inline constexpr int kMaxDifficultyMode = 2;

inline constexpr int kDirectorOff = 0;
inline constexpr int kDirectorGentle = 1;
inline constexpr int kDirectorStandard = 2;
inline constexpr int kDirectorAggressive = 3;
inline constexpr int kMaxDirectorMode = 3;

inline constexpr int kLevelingSpeedMinPercent = 0;
inline constexpr int kLevelingSpeedMaxPercent = 500;
inline constexpr int kLevelingSpeedStepPercent = 25;
inline constexpr int kLevelingSpeedNeutralPercent = 100;
inline constexpr int kLevelingSpeedDefaultPercent = 150;
inline constexpr int kLevelingSpeedUIMinPercent = 0;
inline constexpr int kLevelingSpeedUIMaxPercent = 400;

inline constexpr int kMinCheatMultiplier = 0;
inline constexpr int kMaxCheatMultiplier = 10;
inline constexpr int kMaxFishMultiplier = 10;
inline constexpr int kCheatMultiplierUIMin = 0;
inline constexpr int kCheatMultiplierUIMax = 10;
inline constexpr int kFishMultiplierUIMin = 0;
inline constexpr int kFishMultiplierUIMax = 10;

inline constexpr int kApCostPercentMin = 0;
inline constexpr int kApCostPercentMax = 300;
inline constexpr int kApCostPercentDefault = 100;
inline constexpr int kApCostPercentStep = 25;
inline constexpr int kApCostPercentUIMin = 0;
inline constexpr int kApCostPercentUIMax = 200;

inline constexpr int kEncounterRateMinPercent = 0;
inline constexpr int kEncounterRateMaxPercent = 400;
inline constexpr int kEncounterRateUIMinPercent = 0;
inline constexpr int kEncounterRateUIMaxPercent = 300;
inline constexpr int kEncounterRateStepPercent = 10;

inline constexpr int kBenchExpMinPercent = 0;
inline constexpr int kBenchExpMaxPercent = 200;
inline constexpr int kBenchExpUIMinPercent = 0;
inline constexpr int kBenchExpUIMaxPercent = 150;
inline constexpr int kBenchExpStepPercent = 25;

inline constexpr int kShopPricePercentMin = 10;
inline constexpr int kShopPricePercentMax = 300;
inline constexpr int kShopPricePercentUIMin = 25;
inline constexpr int kShopPricePercentUIMax = 200;
inline constexpr int kShopPricePercentStep = 5;

inline constexpr int kFairySpeedMin = 1;
inline constexpr int kFairySpeedMax = 10;
inline constexpr int kFairySpeedUIMax = 10;

inline constexpr int kRatePercentDefault = 100;
inline constexpr int kRatePercentMin = 0;
inline constexpr int kRatePercentStep = 25;
inline constexpr int kLearnRatePercentMax = 500;
inline constexpr int kLearnRatePercentUIMax = 400;
inline constexpr int kStealRatePercentMax = 500;
inline constexpr int kStealRatePercentUIMax = 400;
inline constexpr int kEscapeRatePercentMax = 500;
inline constexpr int kEscapeRatePercentUIMax = 400;
inline constexpr int kMaxRngMode = 3;

// Diablo-style Dragon Tier bounds (0 Off/Standard .. 20 Dragon Tier XX).
inline constexpr int kWorldTierMin = 0;
inline constexpr int kWorldTierMax = 20;
inline constexpr double kWorldTierPosHpBase = 1.092;
inline constexpr double kWorldTierPosApBase = 1.055;
inline constexpr double kWorldTierPosCoreBase = 1.052;
inline constexpr double kWorldTierPosDefBase = 1.028;
inline constexpr double kWorldTierPosAgiBase = 1.028;
inline constexpr double kWorldTierPosAbilityBase = 1.062;
inline constexpr double kWorldTierPosExpBase = 1.19;
inline constexpr double kWorldTierPosZennyBase = 1.17;
inline constexpr int kWorldTierPosRateBonusPerTier = 15;
inline constexpr int kWorldTierPosPackDivisor = 5;
inline constexpr double kWorldTierPartyOffenseBase = 1.052;
inline constexpr double kWorldTierPartyDefenseBase = 1.026;
inline constexpr double kWorldTierPartyHealBase = 1.038;
inline constexpr double kWorldTierPartyGrowthBase = 1.022;
inline constexpr double kWorldTierPartyBuffPctPerTier = 2.0;
inline constexpr double kWorldTierPartyCritPctPerTier = 0.75;
inline constexpr double kWorldTierPartyAgiBase = 1.020;
inline constexpr double kWorldTierPartyApCostBase = 0.985;

[[nodiscard]] constexpr std::string_view FormatDragonTierRoman(int tier) noexcept
{
    constexpr std::array<std::string_view, static_cast<std::size_t>(kWorldTierMax)> kRomans = {
        "I",  "II",  "III",  "IV",  "V",  "VI",  "VII",  "VIII",  "IX",  "X",
        "XI", "XII", "XIII", "XIV", "XV", "XVI", "XVII", "XVIII", "XIX", "XX",
    };
    if (tier < 1 || tier > kWorldTierMax)
    {
        return "";
    }
    return kRomans[static_cast<std::size_t>(tier - 1)];
}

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

inline constexpr double kBossDragonTrialHpBonusPerTier = 0.012;
inline constexpr double kBossDragonTrialOffBonusPerTier = 0.006;
inline constexpr std::int64_t kBossRewardBonusPct = 25;
inline constexpr double kEnemyExpExponent = 2.00;
inline constexpr double kEnemyZennyExponent = 1.60;

// Hyperbolic player stat bonus caps and half-saturation constants.
inline constexpr double kSkillPwrMaxBonusPct = 48.0;
inline constexpr double kSkillPwrHalfK = 190.0;
inline constexpr double kMagicIntMaxBonusPct = 30.0;
inline constexpr double kMagicIntHalfK = 250.0;
inline constexpr double kHealIntMaxBonusPct = 42.0;
inline constexpr double kHealIntHalfK = 200.0;
inline constexpr double kBreathHpMaxBonusPct = 36.0;
inline constexpr double kBreathHpHalfK = 1000.0;
inline constexpr double kCritAgiMaxBonusPct = 10.0;
inline constexpr double kCritAgiHalfK = 260.0;
inline constexpr double kTurnSpeedMaxBonusPct = 20.0;
inline constexpr double kTurnSpeedHalfK = 240.0;

// Spell critting constants shared between settings, combat hooks, and tests.
inline constexpr int kSpellCritPercentMin = 0;
inline constexpr int kSpellCritPercentMax = 100;
inline constexpr int kSpellCritUIMax = 50;
inline constexpr int kSpellCritStep = 5;
inline constexpr int kSpellCritDefaultModern = 5;
inline constexpr std::int64_t kSpellCritIntDivisor = 45;
inline constexpr std::int32_t kSpellCritPhysicalShareDivisor = 6;
inline constexpr std::int32_t kSpellCritMaxNonGuaranteedPct = 40;
inline constexpr std::int32_t kSpellCritSmoothBonus = 0;
inline constexpr std::int32_t kSpellCritLuckyBonus = 2;
inline constexpr std::int64_t kSpellCritDamagePercent = 150;

// Shared combat, consumable, breath, equipment regen, and field hazard reference constants.
inline constexpr std::int64_t kMagicIntSoftCap = 200;
inline constexpr std::int64_t kHealIntSoftCap = 200;
inline constexpr std::int64_t kCritAgiSoftCap = 120;
inline constexpr std::int64_t kTurnSpeedAgiSoftCap = 120;
inline constexpr std::int64_t kSkillStatSoftCap = 250;
inline constexpr std::int64_t kSkillAgiHalfDivisor = 2;
inline constexpr std::int64_t kBreathHpSoftCap = 1200;
inline constexpr std::int64_t kConsumableIntScaleFactor = 2; // 0.5x dampened INT bonus vs spells
inline constexpr std::int64_t kRetailPoolRefHp = 999;
inline constexpr std::int64_t kRetailPoolRefAp = 999;
inline constexpr std::int64_t kEquipRegenRefHp = 500;
inline constexpr std::int64_t kEquipRegenMax = 999;
inline constexpr std::uint64_t kTurnRegenBaseBp = 200U;
inline constexpr std::uint64_t kTurnRegenApBaseBp = 225U;
inline constexpr std::int64_t kTurnRegenStatSoftCap = 200;
inline constexpr std::uint64_t kTurnRegenStatDivisor = 2U;
inline constexpr std::int64_t kPecoRegenPercent = 110;
inline constexpr std::int64_t kPecoDrainPercent = 90;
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

inline constexpr std::int32_t kDefaultSpellCritBonusPct = 1;
inline constexpr std::int32_t kDefaultComebackPeakPct = 10;
inline constexpr std::int32_t kDefaultPartyEdgePct = 10;
inline constexpr std::int32_t kPartyEdgeHardCapPct = 15;
inline constexpr double kDefaultPostTableExp = 1.12;
inline constexpr double kDrainApCapScale = 0.5;
inline constexpr std::int64_t kComebackHpThresholdDivisor = 4;
inline constexpr double kDefenseMultDamp = 0.5;
inline constexpr double kDefaultBuffMaxBonusPct = 40.0;
inline constexpr double kDefaultDebuffRatioScale = 0.35;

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
inline constexpr std::int64_t kEnemyPhysicalOpposedMaxPct = 115;
inline constexpr std::int64_t kEnemyMagicOpposedMaxPct = 118;
inline constexpr std::int64_t kReviveClassicHitPct = 75;
inline constexpr std::int64_t kStatusIntAnchor = 60;
inline constexpr std::int64_t kStatusIntDeltaScale = 28;
inline constexpr std::int64_t kStatusMinPct = 35;
inline constexpr std::int64_t kStatusMaxPct = 95;
inline constexpr std::int64_t kStatusSmoothBonusPct = 1;
inline constexpr std::int64_t kStatusLuckyBonusPct = 7;
inline constexpr std::int64_t kBuffStepCapPct = 50;
inline constexpr double kBuffScaleIntHalfK = 180.0;
inline constexpr std::int64_t kDebuffCapNormal = -30;
inline constexpr std::int64_t kDebuffCapBoss = -22;
inline constexpr double kBossDebuffBaseFactor = 0.70;
inline constexpr double kDebuffIntAnchor = 60.0;

inline constexpr std::size_t kEncounterSlotCount = 8U;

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

inline constexpr std::array<ModeValue, 4> kFieldStepRegenPresets = {{
    {kFieldStepRegenOff, 0},
    {kFieldStepRegenLight, 50},
    {kFieldStepRegenMedium, 100},
    {kFieldStepRegenStrong, 200},
}};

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

} // namespace scaling
