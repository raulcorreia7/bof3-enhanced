#pragma once

namespace runtime::detail
{
inline constexpr int kBossScalingNative = 0;
inline constexpr int kEnemyPackDefault = 0;
inline constexpr int kMaxLevelRetail = 99;
inline constexpr int kWorldTierNeutral = 0;

inline constexpr int kEnemyLevelCap = 255;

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

inline constexpr int kFieldStepRegenOff = 0;
inline constexpr int kFieldStepRegenLight = 1;
inline constexpr int kFieldStepRegenMedium = 2;
inline constexpr int kFieldStepRegenStrong = 3;
inline constexpr int kFieldStepRegenCustom = 4;
inline constexpr int kFieldStepRegenPercentMin = -200;
inline constexpr int kFieldStepRegenPercentMax = 300;
inline constexpr int kFieldStepRegenDefault = kFieldStepRegenLight;
inline constexpr int kFieldStepRegenDefaultPercent = 50;

inline constexpr int kCombatScalingMinPercent = -200;
inline constexpr int kCombatScalingMaxPercent = 300;

inline constexpr int kFastRunSpeedMinPercent = 50;
inline constexpr int kFastRunSpeedMaxPercent = 300;
inline constexpr int kFastRunSpeedDefaultPercent = 150;

inline constexpr int kDifficultyModeOff = 0;
inline constexpr int kDifficultyModeDragonTrial = 1;
inline constexpr int kDifficultyModeEnemyLevel = 2;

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

inline constexpr int kMinCheatMultiplier = 0;
inline constexpr int kMaxCheatMultiplier = 10;
inline constexpr int kMaxFishMultiplier = 10;

inline constexpr int kApCostPercentMin = 0;
inline constexpr int kApCostPercentMax = 300;
inline constexpr int kApCostPercentDefault = 100;
inline constexpr int kApCostPercentStep = 25;

inline constexpr int kRatePercentDefault = 100;
inline constexpr int kMaxRngMode = 3;
inline constexpr int kApCostCeiling = 255;
} // namespace runtime::detail
