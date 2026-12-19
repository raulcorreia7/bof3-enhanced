// Implements the C ABI declared in progression.h with C++ internals.
#include "progression.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>

/* The retail level table lives in the decomp C ABI. The 8-byte row is mirrored here while
 * progression_bridge.c exposes the table through the host's level_growth redirect. */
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

static_assert(sizeof(LevelGrowthRow) == 8);

constexpr int kGrowthCharacterCount = 7;
constexpr int kProgressionTailStart = 80;
constexpr int kProgressionTailEnd = 98;
constexpr int kProgressionTailCount = kProgressionTailEnd - kProgressionTailStart + 1;
constexpr int kProgressionVanillaRows = 99;

extern "C" const void* FormulasLevelGrowthTable(void);

namespace
{

const LevelGrowthRow& VanillaRow(int character_index, int row_index)
{
    const auto* table = static_cast<const LevelGrowthRow*>(FormulasLevelGrowthTable());
    return table[character_index * kProgressionVanillaRows + row_index];
}

bool ValidCharacter(int character_index)
{
    return character_index >= 0 && character_index < kGrowthCharacterCount;
}

FormulaProfile EffectiveProfile(const FormulaProfile* profile)
{
    if (profile != nullptr)
    {
        return *profile;
    }
    FormulaProfile retail{};
    FormulaProfileLoadPreset(&retail, FORMULA_PRESET_RETAIL);
    return retail;
}

int ClampInt(int value, int low, int high)
{
    return std::clamp(value, low, high);
}

void DecodeVanillaRow(const LevelGrowthRow& row, LevelGains& out)
{
    out.hp = row.hp;
    out.ap = row.ap;
    out.power = row.power_defense >> 4;
    out.defense = row.power_defense & 0xFU;
    out.agility = row.agility_intelligence >> 4;
    out.intelligence = row.agility_intelligence & 0xFU;
    out.ability = row.ability;
    out.extra_ability = row.extra_ability;
}

int SpreadTailGain(int tail_total, int extra_level_index)
{
    const int before = tail_total * extra_level_index / kProgressionTailCount;
    const int after = tail_total * (extra_level_index + 1) / kProgressionTailCount;
    return after - before;
}

} // namespace

uint32_t ProgressionRowExp(int character_index, int row_index, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index) || row_index <= 0)
    {
        return 0U;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = ClampInt(effective.progression.max_level, 1, 255);
    if (row_index >= max_level)
    {
        return 0U;
    }
    if (row_index < kProgressionVanillaRows)
    {
        return static_cast<uint32_t>(VanillaRow(character_index, row_index).exp);
    }
    const uint64_t base = effective.progression.extended_exp_base;
    const uint64_t step = effective.progression.extended_exp_step;
    const uint64_t rows_after_v1 = (uint64_t)(row_index - (kProgressionVanillaRows - 1));
    uint64_t cost = base + step * rows_after_v1;
    if (cost > 2000000000ULL)
    {
        cost = 2000000000ULL;
    }
    if (cost > effective.progression.exp_ceiling)
    {
        cost = effective.progression.exp_ceiling;
    }
    return (uint32_t)cost;
}

LevelGains ProgressionRowGains(int character_index, int row_index, const FormulaProfile* profile)
{
    LevelGains gains{};
    if (!ValidCharacter(character_index) || row_index < 0)
    {
        return gains;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = ClampInt(effective.progression.max_level, 1, 255);
    if (row_index >= max_level)
    {
        return gains;
    }
    if (row_index < kProgressionVanillaRows)
    {
        DecodeVanillaRow(VanillaRow(character_index, row_index), gains);
        return gains;
    }

    std::array<int, 6> tail{};
    for (int lvl = kProgressionTailStart; lvl <= kProgressionTailEnd; ++lvl)
    {
        LevelGains sample{};
        DecodeVanillaRow(VanillaRow(character_index, lvl), sample);
        tail[0] += sample.hp;
        tail[1] += sample.ap;
        tail[2] += sample.power;
        tail[3] += sample.defense;
        tail[4] += sample.agility;
        tail[5] += sample.intelligence;
    }
    const int n = row_index - kProgressionVanillaRows;
    std::array<int*, 6> values = {&gains.hp,      &gains.ap,      &gains.power,
                                  &gains.defense, &gains.agility, &gains.intelligence};
    for (size_t i = 0; i < values.size(); ++i)
    {
        *values[i] = SpreadTailGain(tail[i], n);
    }
    gains.ability = 0;
    gains.extra_ability = 0;
    return gains;
}

uint32_t ProgressionTotalExpForLevel(int character_index, int level, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index))
    {
        return 0U;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = ClampInt(effective.progression.max_level, 1, 255);
    const int target = ClampInt(level, 1, max_level);
    uint64_t total = 0U;
    for (int row = 1; row < target; ++row)
    {
        total += ProgressionRowExp(character_index, row, &effective);
        if (total >= effective.progression.exp_ceiling)
        {
            return effective.progression.exp_ceiling;
        }
    }
    return (uint32_t)total;
}

uint32_t ProgressionNextLevelExp(int character_index, int level, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index))
    {
        return 0U;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = ClampInt(effective.progression.max_level, 1, 255);
    if (level <= 0 || level >= max_level)
    {
        return 0U;
    }
    return ProgressionTotalExpForLevel(character_index, level + 1, &effective);
}

int ProgressionLevelForExp(int character_index, uint32_t exp, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index))
    {
        return 1;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = ClampInt(effective.progression.max_level, 1, 255);
    int level = 1;
    for (int candidate = 2; candidate <= max_level; ++candidate)
    {
        if (exp < ProgressionTotalExpForLevel(character_index, candidate, &effective))
        {
            break;
        }
        level = candidate;
    }
    return level;
}

int32_t ProgressionApplyStatCap(int32_t raw_value, const FormulaProfile* profile,
                                ProgressionStat stat)
{
    const FormulaProfile effective = EffectiveProfile(profile);
    const ProgressionProfile* pr = &effective.progression;
    int32_t hard_cap = pr->stat_hard_cap;
    if (stat == PROGRESSION_STAT_HP)
    {
        hard_cap = pr->hp_cap;
    }
    else if (stat == PROGRESSION_STAT_AP)
    {
        hard_cap = pr->ap_cap;
    }
    if (raw_value <= pr->stat_soft_cap)
    {
        return raw_value > hard_cap ? hard_cap : raw_value;
    }
    if (pr->stat_soft_cap <= 0)
    {
        return raw_value > hard_cap ? hard_cap : raw_value;
    }
    if (pr->post_cap_efficiency_pct >= 100)
    {
        return raw_value > hard_cap ? hard_cap : raw_value;
    }
    int64_t value = (int64_t)pr->stat_soft_cap +
                    ((int64_t)raw_value - pr->stat_soft_cap) * pr->post_cap_efficiency_pct / 100;
    if (value > hard_cap)
    {
        value = hard_cap;
    }
    if (value < INT_MIN)
    {
        value = INT_MIN;
    }
    if (value > INT_MAX)
    {
        value = INT_MAX;
    }
    return (int32_t)value;
}
