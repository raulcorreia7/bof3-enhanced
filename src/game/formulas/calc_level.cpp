#include "calc.h"
#include "calc_detail.h"
#include "calc_rules.h"
#include "engine/scaling/formulas.h"
#include "game_canonical.h"
#include "sdk/runtime/encounter_tier_overrides.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>

/* Mirrors the decomp LevelGrowth row layout exposed through game_canonical.c. */
constexpr int kLevelGrowthByteFieldCount = 6;

struct LevelGrowthRow
{
    uint16_t exp;
    uint8_t hp;
    uint8_t ap;
    uint8_t power_defense;
    uint8_t agility_intelligence;
    uint8_t ability;
    uint8_t extra_ability;
};

static_assert(sizeof(LevelGrowthRow) ==
                  sizeof(uint16_t) + (kLevelGrowthByteFieldCount * sizeof(uint8_t)),
              "level growth row must match the decomp binary layout");

namespace
{

constexpr int kMinLevel = 1;
constexpr int kNoAbility = 0;
constexpr int kPackedStatBitShift = 4;
constexpr uint8_t kPackedStatMask = 0x0F;
/* Post-retail growth spreads the average of the final 49 retail rows (Lv 50..98) per extra level.
 */
constexpr int kTailWindowRows = 49;
constexpr int kPostRetailMinHpGain = 1;
constexpr int kTailHp = 0;
constexpr int kTailAp = kTailHp + 1;
constexpr int kTailPower = kTailAp + 1;
constexpr int kTailDefense = kTailPower + 1;
constexpr int kTailAgility = kTailDefense + 1;
constexpr int kTailIntelligence = kTailAgility + 1;
constexpr int kTailFieldCount = kTailIntelligence + 1;

int CharacterCount()
{
    return GameCanonicalCountsGet()->growth_character_count;
}

int VanillaRowCount()
{
    return GameCanonicalCountsGet()->growth_level_count;
}

const LevelGrowthRow* VanillaTable()
{
    return static_cast<const LevelGrowthRow*>(GameCanonicalLevelGrowthTable());
}

const LevelGrowthRow& VanillaRow(int character_index, int row_index)
{
    return VanillaTable()[(character_index * VanillaRowCount()) + row_index];
}

bool ValidCharacter(int character_index)
{
    return character_index >= 0 && character_index < CharacterCount();
}

int MaxLevel(const CalcLevelRules* levels)
{
    return std::clamp(levels->max_level, kMinLevel,
                      static_cast<int>(std::numeric_limits<uint8_t>::max()));
}

void DecodeVanillaRow(const LevelGrowthRow& row, CalcLevelGains& out)
{
    out.hp = row.hp;
    out.ap = row.ap;
    out.power = row.power_defense >> kPackedStatBitShift;
    out.defense = row.power_defense & kPackedStatMask;
    out.agility = row.agility_intelligence >> kPackedStatBitShift;
    out.intelligence = row.agility_intelligence & kPackedStatMask;
    out.ability = row.ability;
    out.extra_ability = row.extra_ability;
}

int SpreadTailGain(int tail_total, int extra_level_index, int tail_count)
{
    const int before = tail_total * extra_level_index / tail_count;
    const int after = tail_total * (extra_level_index + 1) / tail_count;
    return after - before;
}

uint32_t RowExp(int character_index, int row_index, const CalcLevelRules* levels)
{
    if (!ValidCharacter(character_index) || row_index <= 0 || row_index >= MaxLevel(levels))
    {
        return 0U;
    }
    const int vanilla_rows = VanillaRowCount();
    if (row_index < vanilla_rows)
    {
        return static_cast<uint32_t>(VanillaRow(character_index, row_index).exp);
    }
    return scaling::EvalPostTableExp(row_index, vanilla_rows, levels->past_table_exp_base,
                                     levels->past_table_exp_step, levels->exp_ceiling,
                                     static_cast<scaling::ScaleCurve>(levels->scaling_curve),
                                     &runtime::HostScalingConfig());
}

void RowGains(int character_index, int row_index, const CalcLevelRules* levels, CalcLevelGains* out)
{
    *out = CalcLevelGains{};
    if (!ValidCharacter(character_index) || row_index < 0 || row_index >= MaxLevel(levels))
    {
        return;
    }
    const int vanilla_rows = VanillaRowCount();
    if (row_index < vanilla_rows)
    {
        DecodeVanillaRow(VanillaRow(character_index, row_index), *out);
        return;
    }

    const int tail_count = std::min(kTailWindowRows, vanilla_rows - 1);
    if (tail_count <= 0)
    {
        return;
    }
    const int tail_start = vanilla_rows - tail_count;
    std::array<int, kTailFieldCount> tail{};
    for (int row = tail_start; row < vanilla_rows; ++row)
    {
        CalcLevelGains sample{};
        DecodeVanillaRow(VanillaRow(character_index, row), sample);
        tail[kTailHp] += sample.hp;
        tail[kTailAp] += sample.ap;
        tail[kTailPower] += sample.power;
        tail[kTailDefense] += sample.defense;
        tail[kTailAgility] += sample.agility;
        tail[kTailIntelligence] += sample.intelligence;
    }
    const int extra_level_index = row_index - vanilla_rows;
    std::array<int*, kTailFieldCount> values = {&out->hp,      &out->ap,      &out->power,
                                                &out->defense, &out->agility, &out->intelligence};
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        *values[i] = SpreadTailGain(tail[i], extra_level_index, tail_count);
    }
    out->hp = std::max(out->hp, kPostRetailMinHpGain);
    out->ability = static_cast<uint8_t>(kNoAbility);
    out->extra_ability = static_cast<uint8_t>(kNoAbility);
}

uint32_t TotalExpForLevel(int character_index, int level, const CalcLevelRules* levels)
{
    if (!ValidCharacter(character_index))
    {
        return 0U;
    }
    const int target = std::clamp(level, kMinLevel, MaxLevel(levels));
    const uint64_t ceiling = levels->exp_ceiling;
    uint64_t total = 0U;
    for (int row = 1; row < target; ++row)
    {
        total += RowExp(character_index, row, levels);
        if (total >= ceiling)
        {
            return levels->exp_ceiling;
        }
    }
    return static_cast<uint32_t>(total);
}

uint32_t NextLevelExp(int character_index, int level, const CalcLevelRules* levels)
{
    if (!ValidCharacter(character_index) || level <= 0 || level >= MaxLevel(levels))
    {
        return 0U;
    }
    return TotalExpForLevel(character_index, level + 1, levels);
}

int LevelForExp(int character_index, uint32_t exp, const CalcLevelRules* levels)
{
    if (!ValidCharacter(character_index))
    {
        return kMinLevel;
    }
    const int max_level = MaxLevel(levels);
    int level = kMinLevel;
    for (int candidate = kMinLevel + 1; candidate <= max_level; ++candidate)
    {
        if (exp < TotalExpForLevel(character_index, candidate, levels))
        {
            break;
        }
        level = candidate;
    }
    return level;
}

int32_t CapStat(const CalcLevelRules* levels, CalcValue stat, int32_t raw_value)
{
    int32_t hard_cap = levels->stat_hard_cap;
    if (stat == CALC_VALUE_MAX_HP || stat == CALC_VALUE_HP)
    {
        hard_cap = levels->hp_cap;
    }
    else if (stat == CALC_VALUE_MAX_AP || stat == CALC_VALUE_AP)
    {
        hard_cap = levels->ap_cap;
    }
    const int32_t full = GameCanonicalPercentFull();
    const int64_t value =
        scaling::SoftCap(raw_value, levels->stat_soft_cap, levels->post_cap_efficiency_pct, full);
    if (value > hard_cap)
    {
        return hard_cap;
    }
    return static_cast<int32_t>(std::clamp<int64_t>(value, INT_MIN, INT_MAX));
}

} // namespace

uint32_t CalcDetailLevelUpExp(int character, int target_level, const CalcRules* rules)
{
    return rules != nullptr ? RowExp(character, target_level, &rules->levels) : 0U;
}

void CalcDetailLevelUpGains(int character, int target_level, const CalcRules* rules,
                            CalcLevelGains* out)
{
    if (out == nullptr)
    {
        return;
    }
    if (rules == nullptr)
    {
        *out = CalcLevelGains{};
        return;
    }
    RowGains(character, target_level, &rules->levels, out);
}

uint32_t CalcDetailTotalExpForLevel(int character, int level, const CalcRules* rules)
{
    return rules != nullptr ? TotalExpForLevel(character, level, &rules->levels) : 0U;
}

uint32_t CalcDetailNextLevelExp(int character, int current_level, const CalcRules* rules)
{
    return rules != nullptr ? NextLevelExp(character, current_level, &rules->levels) : 0U;
}

int CalcDetailLevelForExp(int character, uint32_t exp, const CalcRules* rules)
{
    return rules != nullptr ? LevelForExp(character, exp, &rules->levels) : kMinLevel;
}

int32_t CalcDetailCapStat(const CalcRules* rules, CalcValue stat, int32_t raw)
{
    if (rules == nullptr || stat >= CALC_VALUE_COUNT)
    {
        return raw;
    }
    return CapStat(&rules->levels, stat, raw);
}
