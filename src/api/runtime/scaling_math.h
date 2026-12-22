#pragma once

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

// True ABI, integer-width, and engine-safety ceilings.
inline constexpr int kBattleStatCap = 32767; // Battle_ScaleStat / s16
inline constexpr int kDamageCapUncapped = 32767; // BattleTurn.hp_change / s16
inline constexpr int64_t kSafeRewardCeiling = 2'000'000'000; // s32 compare in Char_ApplyLevelUps
inline constexpr int kEnemyHpCap = 65534; // 65535 is infinite HP sentinel
inline constexpr int kEnemyHpSentinel = 65535;
inline constexpr int kEnemyApCap = 65534; // 65535 is infinite AP sentinel
inline constexpr int kEnemyApSentinel = 65535;
inline constexpr int kEnemyExpCap = 65535; // EnemyBattler.exp is u16
inline constexpr int kEnemyZennyCap = 65535; // EnemyBattler.zenny is u16
inline constexpr int kEnemyLevelCap = 9999; // Battle_RollBaseDamage overflows > 10922
inline constexpr int kApCostCeiling = 255; // Ability.cost is u8
inline constexpr int kChanceCeiling = 255; // drop roll is u8
inline constexpr int kStealCeiling = 256;
inline constexpr int kEscapeCeiling = 64;
inline constexpr int kItemStackCeiling = 99; // inventory count ceiling

// Area enemy scaling modes and presets.
inline constexpr int kAreaScalingOff = 0;
inline constexpr int kAreaScalingUnder = 1;
inline constexpr int kAreaScalingClose = 2;
inline constexpr int kAreaScalingEqual = 3;
inline constexpr int kAreaScalingOver = 4;
inline constexpr int kAreaScalingHard = 5;
inline constexpr int kAreaScalingCustom = 6;
inline constexpr int kAreaScalingDefault = kAreaScalingClose;
inline constexpr int kAreaScalingOffsetMin = -9999;
inline constexpr int kAreaScalingOffsetMax = 9999;
inline constexpr int kAreaScalingOffsetDefault = -1;
inline constexpr int kAreaScalingTargetMin = 0;
inline constexpr int kAreaScalingTargetMax = kEnemyLevelCap;

inline constexpr int kAreaScalingOffsetUiMin = -50;
inline constexpr int kAreaScalingOffsetUiMax = 50;
inline constexpr int kAreaScalingTargetUiMin = 0;
inline constexpr int kAreaScalingTargetUiMax = 999;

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
inline constexpr int kFieldStepRegenPercentMin = -5000;
inline constexpr int kFieldStepRegenPercentMax = 5000;
inline constexpr int kFieldStepRegenPercentUiMin = -500;
inline constexpr int kFieldStepRegenPercentUiMax = 500;

inline constexpr std::array<ModeValue, 4> kFieldStepRegenPresets = {{
    {kFieldStepRegenOff, 0},
    {kFieldStepRegenLight, 50},
    {kFieldStepRegenMedium, 100},
    {kFieldStepRegenStrong, 200},
}};

inline constexpr int kFieldStepRegenDefault = kFieldStepRegenLight;
inline constexpr int kFieldStepRegenDefaultPercent = 50;

// Lifted user-configurable setting bounds (hard bounds vs ergonomic UI slider hints).
inline constexpr int kCombatScalingMinPercent = -5000;
inline constexpr int kCombatScalingMaxPercent = 5000;
inline constexpr int kCombatScalingUiMinPercent = -500;
inline constexpr int kCombatScalingUiMaxPercent = 500;
inline constexpr int kCombatScalingStepPercent = 5;

inline constexpr int kFastRunSpeedMinPercent = 10;
inline constexpr int kFastRunSpeedMaxPercent = 1000;
inline constexpr int kFastRunSpeedUiMinPercent = 15;
inline constexpr int kFastRunSpeedUiMaxPercent = 400;
inline constexpr int kFastRunSpeedDefaultPercent = 150;

inline constexpr int kLevelingSpeedMinPercent = -10'000;
inline constexpr int kLevelingSpeedMaxPercent = 10'000;
inline constexpr int kLevelingSpeedUiMinPercent = -500;
inline constexpr int kLevelingSpeedUiMaxPercent = 1000;
inline constexpr int kLevelingSpeedStepPercent = 25;
inline constexpr int kLevelingSpeedNeutralPercent = 100;
inline constexpr int kLevelingSpeedDefaultPercent = 150;

inline constexpr int kMinCheatMultiplier = -1000;
inline constexpr int kMaxCheatMultiplier = 1000;
inline constexpr int kCheatMultiplierUiMin = -100;
inline constexpr int kCheatMultiplierUiMax = 100;
inline constexpr int kMaxFishMultiplier = 1000;
inline constexpr int kFishMultiplierUiMin = -100;
inline constexpr int kFishMultiplierUiMax = 100;

inline constexpr int kEncounterRateMinPercent = -10'000;
inline constexpr int kEncounterRateMaxPercent = 10'000;
inline constexpr int kEncounterRateUiMinPercent = 0;
inline constexpr int kEncounterRateUiMaxPercent = 500;
inline constexpr int kEncounterRateStepPercent = 10;

inline constexpr int kBenchExpMinPercent = -10'000;
inline constexpr int kBenchExpMaxPercent = 10'000;
inline constexpr int kBenchExpUiMinPercent = -500;
inline constexpr int kBenchExpUiMaxPercent = 500;
inline constexpr int kBenchExpStepPercent = 25;

inline constexpr int kApCostPercentMin = -10'000;
inline constexpr int kApCostPercentMax = 10'000;
inline constexpr int kApCostPercentUiMin = -500;
inline constexpr int kApCostPercentUiMax = 500;
inline constexpr int kApCostPercentDefault = 100;
inline constexpr int kApCostPercentStep = 25;

inline constexpr int kShopPricePercentMin = -10'000;
inline constexpr int kShopPricePercentMax = 10'000;
inline constexpr int kShopPricePercentUiMin = -500;
inline constexpr int kShopPricePercentUiMax = 500;
inline constexpr int kShopPricePercentStep = 5;

inline constexpr int kFairySpeedMin = 0;
inline constexpr int kFairySpeedMax = 1000;
inline constexpr int kFairySpeedUiMax = 100;

inline constexpr int kRatePercentMin = 0;
inline constexpr int kRatePercentDefault = 100;
inline constexpr int kRatePercentStep = 25;
inline constexpr int kLearnRatePercentMax = 10000;
inline constexpr int kLearnRatePercentUiMax = 1000;
inline constexpr int kStealRatePercentMax = 10000;
inline constexpr int kStealRatePercentUiMax = 1000;
inline constexpr int kEscapeRatePercentMax = 1000;
inline constexpr int kEscapeRatePercentUiMax = 1000;

inline constexpr int kMaxLevelRetail = 99;
inline constexpr int kMaxLevelUnlocked = 255;
inline constexpr int kMaxRngMode = 3;
inline constexpr int kMaxScaleCurve = 2;
inline constexpr double kEnemyAbilityExponent = 0.90;

enum class ScaleCurve : std::uint8_t
{
    Classic = 0,
    Revamped = 1,
    Surge = 2,
};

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

[[nodiscard]] constexpr std::array<std::uint8_t, 8>
ComputeEncounterSpawnChances(int scaling_mode, int level_offset, int level_target,
                             int party_avg_level) noexcept
{
    if (scaling_mode <= kAreaScalingOff)
    {
        return kRetailEncounterSpawnChances;
    }
    const int delta = AreaScalingDelta(scaling_mode, level_offset, level_target, party_avg_level);
    if (delta == 0)
    {
        return kRetailEncounterSpawnChances;
    }
    std::array<std::uint8_t, 8> chances = kRetailEncounterSpawnChances;
    chances[0] = 0x10U;
    if (delta < 0)
    {
        // Shrink slots 1..7 smoothly while keeping slot 0 guaranteed (>= 1 enemy).
        const int mag = delta <= -16 ? 16 : -delta;
        for (std::size_t i = 1U; i < chances.size(); ++i)
        {
            const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
            const int step = i == 1U ? 3 : (i == 2U ? 5 : 4);
            chances[i] = static_cast<std::uint8_t>(std::clamp(base - (mag * step), 0, 0x10));
        }
        return chances;
    }
    // Positive delta: smoothly boost slots 3..7 up to 0x10 (100% spawn rate).
    const int boost = std::min<int>(delta, 16);
    for (std::size_t i = 3U; i < chances.size(); ++i)
    {
        const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
        chances[i] = static_cast<std::uint8_t>(std::clamp(base + (boost * 2), 0, 0x10));
    }
    return chances;
}

[[nodiscard]] constexpr int ComputeScalingReinforcementCount(int scaling_mode, int level_offset,
                                                             int level_target,
                                                             int party_avg_level) noexcept
{
    if (scaling_mode <= kAreaScalingOff)
    {
        return 0;
    }
    const int delta = AreaScalingDelta(scaling_mode, level_offset, level_target, party_avg_level);
    if (delta < 4)
    {
        return 0;
    }
    if (delta >= 12)
    {
        return 3;
    }
    if (delta >= 8)
    {
        return 2;
    }
    return 1;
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
    const double base = soft_cap > 0.0 ? soft_cap : 200.0;
    if (curve == ScaleCurve::Surge)
    {
        return StageCurveSpec{
            .knee_early = base * 0.25,
            .knee_late = base * 1.15,
            .mid_boost = 1.00,
            .mid_exp = 2.25,
            .late_exp = 0.78,
        };
    }
    return StageCurveSpec{
        .knee_early = base * 0.30,
        .knee_late = base * 1.10,
        .mid_boost = 0.65,
        .mid_exp = 2.00,
        .late_exp = 0.70,
    };
}

[[nodiscard]] constexpr StageCurveSpec LevelCurveSpec(ScaleCurve curve) noexcept
{
    if (curve == ScaleCurve::Surge)
    {
        return StageCurveSpec{
            .knee_early = 18.0,
            .knee_late = 60.0,
            .mid_boost = 0.85,
            .mid_exp = 2.10,
            .late_exp = 0.78,
        };
    }
    return StageCurveSpec{
        .knee_early = 20.0,
        .knee_late = 65.0,
        .mid_boost = 0.55,
        .mid_exp = 1.85,
        .late_exp = 0.72,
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
                                                       bool is_party, ScaleCurve curve) noexcept
{
    if (curve == ScaleCurve::Classic || !is_party || max_hp <= 0 || hp <= 0 || hp * 4 > max_hp)
    {
        return 0;
    }
    const double deficit = 1.0 - ((4.0 * static_cast<double>(hp)) / static_cast<double>(max_hp));
    const double peak = curve == ScaleCurve::Surge ? 20.0 : 12.0;
    return static_cast<std::int32_t>(std::llround(peak * deficit * deficit));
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

[[nodiscard]] constexpr double EvalRationalMitigation(double stat, double k_scale) noexcept
{
    if (stat <= 0.0 || k_scale <= 0.0)
    {
        return 0.0;
    }
    return stat / (stat + k_scale);
}

[[nodiscard]] inline std::int64_t
ScaleCombatPercentWithCurve(std::int64_t raw_stat, std::int64_t soft_cap, std::int64_t divisor,
                            std::int32_t setting_pct, bool is_party, ScaleCurve curve,
                            std::int32_t extra_edge_pct = 0, std::int32_t comeback_pct = 0,
                            std::int64_t min_sym_pct = 1) noexcept
{
    if (setting_pct == 0 || divisor <= 0)
    {
        return kPercent;
    }
    const std::int64_t eff_stat = EvalEffectiveStat(raw_stat, soft_cap, curve);
    if (curve == ScaleCurve::Classic && extra_edge_pct == 0 && comeback_pct == 0)
    {
        return CombatScalePercent(eff_stat, divisor, setting_pct, is_party, min_sym_pct);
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
    return ApplyPlayerEdge(sym_pct, is_party, setting_pct,
                           extra_edge_pct + std::max<std::int32_t>(0, comeback_pct));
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
    const double ratio = static_cast<double>(target_level) / static_cast<double>(base_level);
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
                                                     ScaleCurve curve, std::int64_t floor_val,
                                                     std::int64_t ceiling) noexcept
{
    if (value <= 0 || target_level <= 0 || base_level <= 0)
    {
        return value;
    }
    if (curve == ScaleCurve::Classic)
    {
        return ScalePowerLaw(value, target_level, base_level, exponent, floor_val, ceiling);
    }
    const StageCurveSpec spec = LevelCurveSpec(curve);
    const double eff_target = EvalStageCurve(static_cast<double>(target_level), spec);
    const double eff_base = EvalStageCurve(static_cast<double>(base_level), spec);
    if (eff_base <= 0.0)
    {
        return value;
    }
    const double raw = static_cast<double>(value) * std::pow(eff_target / eff_base, exponent);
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

[[nodiscard]] inline std::int64_t ScaleEnemyAbilityPower(std::int64_t value, int base_level,
                                                         int effective_level, int curve,
                                                         int cap) noexcept
{
    if (value <= 0 || base_level <= 0 || effective_level <= 0 || effective_level == base_level)
    {
        return value;
    }
    const auto scale_curve = static_cast<ScaleCurve>(std::clamp(curve, 0, kMaxScaleCurve));
    const std::int64_t ceiling = cap > 0 ? static_cast<std::int64_t>(cap) : kDamageCapUncapped;
    return ScaleRelativeLevel(value, effective_level, base_level, kEnemyAbilityExponent,
                              scale_curve, 1, ceiling);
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
    const double exp = curve == ScaleCurve::Surge ? 1.08 : 1.15;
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
        return denom;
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

} // namespace runtime::detail
