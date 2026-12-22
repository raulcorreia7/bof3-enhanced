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

} // namespace machine::scaling
