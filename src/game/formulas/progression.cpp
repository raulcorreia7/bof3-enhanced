// Implements the C ABI declared in progression.h with C++ internals.
#include "progression.h"

#include "formula_canonical.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>

/* Mirrors the decomp LevelGrowth row layout exposed through formula_canonical.c. */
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

static_assert(sizeof(LevelGrowthRow) == sizeof(uint16_t) + 6 * sizeof(uint8_t),
              "level growth row must match the decomp binary layout");

namespace
{

constexpr int32_t kPercentUnit = 100;
constexpr int32_t kMaxCharacterLevel = std::numeric_limits<uint8_t>::max();
constexpr int kMinLevel = 1;
constexpr int kNoAbility = 0;
constexpr int kPackedStatBitShift = 4;
constexpr uint8_t kPackedStatMask = 0x0F;
/* Post-retail growth spreads the average of the final 19 retail rows over each extra level. */
constexpr int kProgressionTailWindowRows = 19;

int CharacterCount()
{
    return FormulaCanonicalCountsGet()->growth_character_count;
}

int VanillaRowCount()
{
    return FormulaCanonicalCountsGet()->growth_level_count;
}

const LevelGrowthRow* VanillaTable()
{
    return static_cast<const LevelGrowthRow*>(FormulaLevelGrowthTable());
}

const LevelGrowthRow& VanillaRow(int character_index, int row_index)
{
    return VanillaTable()[character_index * VanillaRowCount() + row_index];
}

bool ValidCharacter(int character_index)
{
    return character_index >= 0 && character_index < CharacterCount();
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

int MaxLevel(const FormulaProfile& effective)
{
    return ClampInt(effective.progression.max_level, kMinLevel, kMaxCharacterLevel);
}

void DecodeVanillaRow(const LevelGrowthRow& row, LevelGains& out)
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

} // namespace

uint32_t ProgressionRowExp(int character_index, int row_index, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index) || row_index <= 0)
    {
        return 0U;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    if (row_index >= MaxLevel(effective))
    {
        return 0U;
    }
    const int vanilla_rows = VanillaRowCount();
    if (row_index < vanilla_rows)
    {
        return static_cast<uint32_t>(VanillaRow(character_index, row_index).exp);
    }
    const uint64_t base = effective.progression.extended_exp_base;
    const uint64_t step = effective.progression.extended_exp_step;
    const uint64_t rows_after_last_retail_row = (uint64_t)(row_index - (vanilla_rows - 1));
    uint64_t cost = base + step * rows_after_last_retail_row;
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
    if (row_index >= MaxLevel(effective))
    {
        return gains;
    }
    const int vanilla_rows = VanillaRowCount();
    if (row_index < vanilla_rows)
    {
        DecodeVanillaRow(VanillaRow(character_index, row_index), gains);
        return gains;
    }

    const int tail_count = std::min(kProgressionTailWindowRows, vanilla_rows - 1);
    if (tail_count <= 0)
    {
        return gains;
    }
    const int tail_start = vanilla_rows - tail_count;
    std::array<int, 6> tail{};
    for (int row = tail_start; row < vanilla_rows; ++row)
    {
        LevelGains sample{};
        DecodeVanillaRow(VanillaRow(character_index, row), sample);
        tail[0] += sample.hp;
        tail[1] += sample.ap;
        tail[2] += sample.power;
        tail[3] += sample.defense;
        tail[4] += sample.agility;
        tail[5] += sample.intelligence;
    }
    const int extra_level_index = row_index - vanilla_rows;
    std::array<int*, 6> values = {&gains.hp,      &gains.ap,      &gains.power,
                                  &gains.defense, &gains.agility, &gains.intelligence};
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        *values[i] = SpreadTailGain(tail[i], extra_level_index, tail_count);
    }
    gains.ability = static_cast<uint8_t>(kNoAbility);
    gains.extra_ability = static_cast<uint8_t>(kNoAbility);
    return gains;
}

uint32_t ProgressionTotalExpForLevel(int character_index, int level, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index))
    {
        return 0U;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int target = ClampInt(level, kMinLevel, MaxLevel(effective));
    const uint64_t ceiling = effective.progression.exp_ceiling;
    uint64_t total = 0U;
    for (int row = 1; row < target; ++row)
    {
        total += ProgressionRowExp(character_index, row, &effective);
        if (total >= ceiling)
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
    if (level <= 0 || level >= MaxLevel(effective))
    {
        return 0U;
    }
    return ProgressionTotalExpForLevel(character_index, level + 1, &effective);
}

int ProgressionLevelForExp(int character_index, uint32_t exp, const FormulaProfile* profile)
{
    if (!ValidCharacter(character_index))
    {
        return kMinLevel;
    }
    const FormulaProfile effective = EffectiveProfile(profile);
    const int max_level = MaxLevel(effective);
    int level = kMinLevel;
    for (int candidate = kMinLevel + 1; candidate <= max_level; ++candidate)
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
    if (pr->stat_soft_cap <= 0 || pr->post_cap_efficiency_pct >= kPercentUnit)
    {
        return raw_value > hard_cap ? hard_cap : raw_value;
    }
    int64_t value = (int64_t)pr->stat_soft_cap + ((int64_t)raw_value - pr->stat_soft_cap) *
                                                     pr->post_cap_efficiency_pct / kPercentUnit;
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
