#include "scaling/formulas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace scaling
{
int AreaPresetOffset(int mode, bool& matched) noexcept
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

int AreaPresetOffset(int mode) noexcept
{
    bool matched = false;
    return AreaPresetOffset(mode, matched);
}

int EvalWorldTierLevelBias(int raw_tier, int party_avg_level) noexcept
{
    const int tier = std::clamp(raw_tier, kWorldTierMin, kWorldTierMax);
    if (tier == kWorldTierNeutral)
    {
        return 0;
    }
    const int lvl = std::max(1, party_avg_level);
    const int extra = (tier * std::max(0, lvl - 20)) / kPercent;
    return tier + extra;
}

int EvalDragonTrialTargetLevel(int base_level, int party_avg_level, int world_tier) noexcept
{
    if (base_level <= 0 || party_avg_level <= 0)
    {
        return base_level;
    }
    const int tier = std::clamp(world_tier, kWorldTierMin, kWorldTierMax);
    if (tier == kWorldTierNeutral)
    {
        return base_level;
    }
    const int tier_bias = EvalWorldTierLevelBias(tier, party_avg_level);
    const int target = std::max(base_level, party_avg_level + tier_bias);
    return std::clamp(target, 1, kEnemyLevelCap);
}

int EvalEffectivePartyLevel(std::span<const int> member_levels) noexcept
{
    const std::size_t n = member_levels.size();
    if (n == 0U)
    {
        return 1;
    }
    if (n == 1U)
    {
        return std::max(1, member_levels[0]);
    }
    const std::size_t mid_idx = (n - 1U) / 2U;
    int median = 1;
    constexpr std::size_t kStackSortLimit = 64U;
    if (n <= kStackSortLimit)
    {
        std::array<int, kStackSortLimit> buf{};
        for (std::size_t i = 0U; i < n; ++i)
        {
            buf[i] = std::max(1, member_levels[i]);
        }
        std::nth_element(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(mid_idx),
                         buf.begin() + static_cast<std::ptrdiff_t>(n));
        median = buf[mid_idx];
    }
    else
    {
        int lo = std::max(1, member_levels[0]);
        int hi = lo;
        for (const int raw : member_levels)
        {
            const int v = std::max(1, raw);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        while (lo < hi)
        {
            const int mid = lo + ((hi - lo) / 2);
            std::size_t le_count = 0U;
            for (const int raw : member_levels)
            {
                if (std::max(1, raw) <= mid)
                {
                    ++le_count;
                }
            }
            if (le_count > mid_idx)
            {
                hi = mid;
            }
            else
            {
                lo = mid + 1;
            }
        }
        median = lo;
    }

    const auto med = static_cast<double>(median);
    const double slack = std::max(6.0, 0.50 * med);
    const double threshold = med + slack;
    const double cap_above = std::max(4.0, 0.25 * med);
    const double half_k = std::max(12.0, 0.75 * med);

    double sum = 0.0;
    for (const int raw : member_levels)
    {
        const auto lvl = static_cast<double>(std::max(1, raw));
        if (lvl <= threshold)
        {
            sum += lvl;
        }
        else
        {
            sum += threshold + EvalHyperbolicCap(lvl - threshold, cap_above, half_k);
        }
    }
    return std::max(1, static_cast<int>(std::lround(sum / static_cast<double>(n))));
}

std::int64_t EvalTrueHit2RN(std::int64_t pct) noexcept
{
    const std::int64_t p = std::clamp<std::int64_t>(pct, 0, kPercent);
    if (p <= 50)
    {
        return ((p * p) + 25) / 50;
    }
    const std::int64_t inv = kPercent - p;
    return kPercent - (((inv * inv) + 25) / 50);
}

std::int64_t EvalTrueHitAboveHalf(std::int64_t pct) noexcept
{
    constexpr std::int64_t kHalfPercent = kPercent / 2;
    const std::int64_t p = std::clamp<std::int64_t>(pct, 0, kPercent);
    return p > kHalfPercent ? EvalTrueHit2RN(p) : p;
}

DifficultyScalingState NormalizeDifficultyScalingState(DifficultyScalingState s) noexcept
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

DifficultyScalingState TransitionDifficultyMode(DifficultyScalingState s, int next_mode) noexcept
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

DifficultyScalingState TransitionDragonTrialTier(DifficultyScalingState s, int tier) noexcept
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

DifficultyScalingState TransitionDragonTrialDirector(DifficultyScalingState s,
                                                     int director) noexcept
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

DifficultyScalingState TransitionEnemyLevelPreset(DifficultyScalingState s, int preset) noexcept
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

DifficultyScalingState TransitionEnemyLevelOffset(DifficultyScalingState s, int offset) noexcept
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

DifficultyScalingState TransitionEnemyLevelTarget(DifficultyScalingState s, int target) noexcept
{
    s.monster_level_target = std::clamp(target, kAreaScalingTargetMin, kAreaScalingTargetMax);
    if (s.monster_level_target > 0 && s.monster_level_scaling != kAreaScalingOff)
    {
        s.monster_level_scaling = kAreaScalingCustom;
    }
    return s;
}

int AreaScalingDelta(int scaling_mode, int level_offset, int level_target,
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

std::array<std::uint8_t, kEncounterSlotCount> ApplySpawnChanceDelta(int delta) noexcept
{
    constexpr std::array<int, kEncounterSlotCount> kShrinkStep = {0, 3, 5, 4, 4, 4, 4, 4};
    constexpr int kMaxDeltaMag = 16;
    constexpr int kBoostSlotStart = 3;
    constexpr std::uint8_t kFullChance = 0x10U;
    constexpr int kMaxSpawnChance = kFullChance;
    std::array<std::uint8_t, kEncounterSlotCount> chances = kRetailEncounterSpawnChances;
    chances[0] = kFullChance;
    if (delta < 0)
    {
        const int mag = std::min(-delta, kMaxDeltaMag);
        for (std::size_t i = 1U; i < chances.size(); ++i)
        {
            const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
            chances[i] = static_cast<std::uint8_t>(
                std::clamp(base - (mag * kShrinkStep[i]), 0, kMaxSpawnChance));
        }
        return chances;
    }
    const int boost = std::min<int>(delta, kMaxDeltaMag);
    for (std::size_t i = kBoostSlotStart; i < chances.size(); ++i)
    {
        const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
        chances[i] = static_cast<std::uint8_t>(std::clamp(base + (boost * 2), 0, kMaxSpawnChance));
    }
    return chances;
}

namespace
{
constexpr std::uint64_t kPackMixWeyl = 0x9E3779B97F4A7C15ULL;
constexpr std::uint64_t kPackMixMul1 = 0xBF58476D1CE4E5B9ULL;
constexpr std::uint64_t kPackMixMul2 = 0x94D049BB133111EBULL;
constexpr unsigned kPackMixShift1 = 30U;
constexpr unsigned kPackMixShift2 = 27U;
constexpr unsigned kPackMixShift3 = 31U;

[[nodiscard]] int RollPackPercent(std::uint64_t seed) noexcept
{
    std::uint64_t z = seed + kPackMixWeyl;
    z = (z ^ (z >> kPackMixShift1)) * kPackMixMul1;
    z = (z ^ (z >> kPackMixShift2)) * kPackMixMul2;
    z ^= (z >> kPackMixShift3);
    return static_cast<int>(z % static_cast<std::uint64_t>(kPercent));
}
} // namespace

std::array<std::uint8_t, kEncounterSlotCount>
ComputeEncounterSpawnChances(int /*scaling_mode*/, int /*level_offset*/, int /*level_target*/,
                             int /*party_avg_level*/, int world_tier,
                             int enemy_pack_scaling) noexcept
{
    const int pack = std::clamp(enemy_pack_scaling, kEnemyPackOff, kMaxEnemyPackScaling);
    if (pack == kEnemyPackOff)
    {
        return kRetailEncounterSpawnChances;
    }
    if (pack == kEnemyPackAdaptive)
    {
        const int wt = std::clamp(world_tier, kWorldTierMin, kWorldTierMax);
        if (wt == kWorldTierNeutral)
        {
            return kRetailEncounterSpawnChances;
        }
        // Taper slots 3..7 smoothly across DT 1..20 with per-slot ceilings strictly < 16
        // so high-tier encounters vary dynamically instead of always maxing all 8 slots.
        constexpr std::array<std::uint8_t, kEncounterSlotCount> kAdaptiveSlotCeiling = {
            0x10U, 0x10U, 0x10U, 14U, 13U, 11U, 9U, 7U,
        };
        constexpr std::size_t kAdaptiveSlotStart = 3U;
        std::array<std::uint8_t, kEncounterSlotCount> chances = kRetailEncounterSpawnChances;
        for (std::size_t i = kAdaptiveSlotStart; i < chances.size(); ++i)
        {
            const int base = static_cast<int>(kRetailEncounterSpawnChances[i]);
            const int ceil_v = static_cast<int>(kAdaptiveSlotCeiling[i]);
            const int span = ceil_v - base;
            const int scaled = base + (((span * wt) + (kWorldTierMax / 2)) / kWorldTierMax);
            chances[i] = static_cast<std::uint8_t>(std::clamp(scaled, base, ceil_v));
        }
        return chances;
    }
    return ApplySpawnChanceDelta(pack);
}

int ComputeScalingReinforcementCount(int /*scaling_mode*/, int /*level_offset*/,
                                     int /*level_target*/, int /*party_avg_level*/, int world_tier,
                                     int enemy_pack_scaling) noexcept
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

int RollDynamicReinforcementCount(int /*scaling_mode*/, int /*level_offset*/, int /*level_target*/,
                                  int /*party_avg_level*/, int world_tier, int enemy_pack_scaling,
                                  std::uint64_t battle_seed) noexcept
{
    const int pack = std::clamp(enemy_pack_scaling, kEnemyPackOff, kMaxEnemyPackScaling);
    if (pack == kEnemyPackOff)
    {
        return 0;
    }

    struct PackCutoffs
    {
        int max_wt;
        std::array<int, 3> cutoffs;
    };

    const auto eval_cutoffs = [](int roll, const std::array<int, 3>& c) noexcept -> int
    {
        if (roll < c[0])
        {
            return 0;
        }
        if (roll < c[1])
        {
            return 1;
        }
        return roll < c[2] ? 2 : 3;
    };

    const int roll = RollPackPercent(battle_seed);
    if (pack == kEnemyPackAdaptive)
    {
        const int wt = std::clamp(world_tier, kWorldTierMin, kWorldTierMax);
        if (wt <= kWorldTierNeutral)
        {
            return 0;
        }
        static constexpr std::array<PackCutoffs, 4> kAdaptiveRows{{
            {4, {55, 90, 100}},
            {9, {30, 75, 95}},
            {14, {20, 55, 85}},
            {kWorldTierMax, {15, 40, 75}},
        }};
        for (const auto& row : kAdaptiveRows)
        {
            if (wt <= row.max_wt)
            {
                return eval_cutoffs(roll, row.cutoffs);
            }
        }
        return eval_cutoffs(roll, kAdaptiveRows.back().cutoffs);
    }
    if (pack == kEnemyPackSubtle)
    {
        return eval_cutoffs(roll, {40, 100, 100});
    }
    if (pack == kEnemyPackBalanced)
    {
        return eval_cutoffs(roll, {20, 65, 100});
    }
    return eval_cutoffs(roll, {0, 15, 55});
}

int FieldRegenPresetPercent(int mode, bool& matched) noexcept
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

int EffectiveFieldRegenPercent(int mode, int custom_percent) noexcept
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

int SelectHarmonicSpeedIndex(int base_idx, int speed_pct, int& accum, int min_idx,
                             int max_idx) noexcept
{
    if (speed_pct == kPercent)
    {
        return base_idx;
    }
    const auto idx_pct_x2 = [base_idx](int idx) noexcept -> std::int64_t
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

std::int64_t EvalRetailPhysicalDamage(std::int64_t attacker_pwr, std::int64_t defender_def,
                                      std::uint32_t roll_index, int element_mod_pct,
                                      bool low_bit_bonus) noexcept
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

std::int64_t EvalRetailMagicDamage(std::int64_t base_value, std::int64_t attacker_int,
                                   std::int64_t defender_int, std::uint32_t roll_index,
                                   int element_mod_pct) noexcept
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

std::int32_t EvalFormationBonusDelta(int formation, int slot, FormationBonusKind kind,
                                     std::int32_t syn) noexcept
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

std::int64_t SoftCap(std::int64_t raw, std::int64_t soft_cap, std::int32_t post_cap_efficiency_pct,
                     std::int32_t full) noexcept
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
    const auto eff = static_cast<std::int64_t>(post_cap_efficiency_pct);
    const std::int64_t q = excess / full;
    const std::int64_t r = excess % full;
    return soft_cap + (q * eff) + ((r * eff) / full);
}

std::int64_t MultiplyCapped(std::int64_t value, std::int64_t multiplier,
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

std::int64_t ScalePercentRound(std::int64_t value, std::int64_t percent,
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

std::int64_t ScalePercentRoundPositive(std::int64_t value, std::int64_t percent,
                                       std::int64_t ceiling) noexcept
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

std::int32_t PartyEdgePercent(std::int32_t setting_pct) noexcept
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

std::int64_t ApplyPartyFactor(std::int64_t sym_val, std::int64_t factor) noexcept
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

std::int64_t ApplyPartyEdge(std::int64_t sym_pct, bool is_party, std::int32_t setting_pct) noexcept
{
    if (!is_party || sym_pct <= 0)
    {
        return sym_pct;
    }
    const std::int32_t edge = PartyEdgePercent(setting_pct);
    return edge <= 0 ? sym_pct : ApplyPartyFactor(sym_pct, kPercent + edge);
}

std::int64_t ApplyPartyDrainEdge(std::int64_t sym_val, bool is_party,
                                 std::int32_t setting_pct) noexcept
{
    if (!is_party || sym_val <= 0)
    {
        return sym_val;
    }
    const std::int32_t edge = PartyEdgePercent(setting_pct);
    return edge <= 0 ? sym_val : ApplyPartyFactor(sym_val, kPercent - edge);
}

std::int64_t ApplyLearnRatePercent(std::int64_t denom, std::int32_t pct) noexcept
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

std::int64_t ApplyEscapeRatePercent(std::int64_t value, std::int32_t pct) noexcept
{
    if (pct <= 0)
    {
        return -1;
    }
    return pct == kPercent ? value : ScalePercentRound(value, pct, kEscapeCeiling);
}

std::int64_t ApplyStealRatePercent(std::int64_t value, std::int32_t pct) noexcept
{
    if (pct <= 0)
    {
        return 0;
    }
    return pct == kPercent ? value : ScalePercentRound(value, pct, kStealCeiling);
}

std::uint64_t StepFixedPointPool(std::uint64_t& acc, std::uint64_t step_fp, std::uint64_t scale,
                                 std::uint64_t current, std::uint64_t max_val, bool healing,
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

std::int64_t EvalAbilityStatAxis(const CombatStatBlock& stats, AbilityStatAxis axis) noexcept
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

std::int64_t EvalCompositeStat(const CombatStatBlock& stats, AbilityStatAxis primary,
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

std::int64_t ApplySpellCritDamage(std::int64_t damage, std::int64_t cap,
                                  std::int64_t crit_dmg_pct) noexcept
{
    if (damage <= 0)
    {
        return damage;
    }
    const std::int64_t ceiling = cap > 0 ? cap : kDamageCapUncapped;
    const std::int64_t pct = crit_dmg_pct > kPercent ? crit_dmg_pct : kSpellCritDamagePercent;
    return ScalePercentRoundPositive(damage, pct, ceiling);
}

std::int64_t ScaleRegenStep(const RegenScaleRequest& req) noexcept
{
    if (req.kind == RegenKind::Equipment)
    {
        return ScaleEquipRegen(req.value, req.max_pool, req.percent, req.curve, req.world_tier,
                               req.config);
    }
    if (req.accumulator == nullptr || req.max_pool <= 0)
    {
        return 0;
    }
    return static_cast<std::int64_t>(
        StepFixedPointPool(*req.accumulator, req.step_fp, req.fp_scale, req.current,
                           static_cast<std::uint64_t>(req.max_pool), req.healing, req.drain_floor));
}

std::int64_t ScaleAdventureRate(const AdventureScaleRequest& req) noexcept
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
        return req.factor <= 0 ? 0
                               : ScalingSystem::ClampResult(
                                     MultiplyCapped(req.value, req.factor, kFishingBiteChanceMax),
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

std::int32_t EvalPityThreshold(std::int32_t base_chance, std::int32_t ceiling, std::int32_t misses,
                               std::int32_t step, std::int32_t max_misses) noexcept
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

std::int64_t EvalLearnDenomSchedule(std::int64_t denom, int attempts, int guarantee_attempts,
                                    std::int64_t start, int max_shift) noexcept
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

std::int64_t EvalLearnDenomSmooth(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(denom, std::max<std::int64_t>(1, ((denom * 2) + 2) / 3));
    return EvalLearnDenomSchedule(denom, attempts, 4, start, 7);
}

std::int64_t EvalLearnDenomPity(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 1) / 2), 8);
    return EvalLearnDenomSchedule(denom, attempts, 3, start, 3);
}

std::int64_t EvalLearnDenomFast(std::int64_t denom, int attempts) noexcept
{
    const std::int64_t start =
        std::min<std::int64_t>(std::max<std::int64_t>(1, (denom + 3) / 4), 4);
    return EvalLearnDenomSchedule(denom, attempts, 2, start, 2);
}

std::int64_t ComposeScaleMultipliers(std::int64_t base, std::int64_t mult_pct_a,
                                     std::int64_t mult_pct_b, std::int64_t cap) noexcept
{
    if (base <= 0)
    {
        return base;
    }
    const std::int64_t step_a = ScalePercentRoundPositive(base, mult_pct_a, cap);
    return ScalePercentRoundPositive(step_a, mult_pct_b, cap);
}

} // namespace scaling
