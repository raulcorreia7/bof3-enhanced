/* Single C bridge to the decomp's canonical counts, level table, ability metadata and
 * percent scale. */
#include "game_canonical.h"

#include "game/ability.h"
#include "game/character.h"
#include "game/item.h"
#include "game/records.h"

#include "calc_abilities.h"
#include "common/util.h"
#include "port.h"

#include <cstdint>

/* Decomp macros are not visible to C++ formula code because port.h fixes C linkage for them, so
 * this bridge is the only place that reads them. */
static const GameCanonicalCounts kCounts = {
    .growth_character_count = LEVEL_GROWTH_CHARACTER_COUNT,
    .growth_level_count = LEVEL_GROWTH_LEVEL_COUNT,
    .ability_count = ABILITY_COUNT,
    .character_ability_count = CHARACTER_ABILITY_COUNT,
    .character_count = CHAR_INDEX_COUNT,
    .item_stack_max = ITEM_STACK_MAX,
};

const GameCanonicalCounts* GameCanonicalCountsGet(void)
{
    return &kCounts;
}

const void* GameCanonicalLevelGrowthTable(void)
{
    /* g_LevelGrowth is a macro over HOOK_TABLE_BASE, so hook table redirects stay live. */
    return &g_LevelGrowth[0][0];
}

int GameCanonicalLevelGrowthRowSize(void)
{
    return (int)sizeof(LevelGrowth);
}

int GameCanonicalAbilityCount(void)
{
    return kCounts.ability_count;
}

int GameCanonicalAbilityInfo(int ability_id, GameCanonicalAbility* out)
{
    if (out == nullptr || ability_id < 0 || ability_id >= kCounts.ability_count)
    {
        return 0;
    }
    out->type = g_Abilities[ability_id].type;
    out->ability_flags = g_Abilities[ability_id].ability_flags;
    out->cost = g_Abilities[ability_id].cost;
    out->power = g_Abilities[ability_id].power;
    return 1;
}

int GameCanonicalEnemyAbilityInfo(int ability_id, uint8_t* targeting_flags, uint8_t* type,
                                  uint8_t* cost, uint8_t* power, uint16_t* trait_mask)
{
    if (ability_id <= 0 || ability_id >= kCounts.ability_count)
    {
        return 0;
    }
    const volatile Ability& ab = g_Abilities[ability_id];
    if (targeting_flags != nullptr)
    {
        *targeting_flags = ab.targeting_flags;
    }
    if (type != nullptr)
    {
        *type = ab.type;
    }
    if (cost != nullptr)
    {
        *cost = ab.cost;
    }
    if (power != nullptr)
    {
        *power = ab.power;
    }
    if (trait_mask != nullptr)
    {
        *trait_mask = static_cast<uint16_t>(static_cast<uint16_t>(ab.element) |
                                            static_cast<uint16_t>(ab.ability_flags) << 8U);
    }
    return 1;
}

uint32_t GameCanonicalAbilityScalingFlags(int ability_id)
{
    if (ability_id <= 0 || ability_id >= kCounts.ability_count)
    {
        return 0U;
    }
    uint32_t flags = 0U;
    if ((g_Abilities[ability_id].ability_flags & ABILITY_PHYSICAL) != 0)
    {
        flags |= ABILITY_FLAG_PHYSICAL;
    }
    if ((g_Abilities[ability_id].ability_flags & ABILITY_AFFECTS_STATS) != 0)
    {
        flags |= ABILITY_FLAG_AFFECTS_STATS;
    }
    return flags;
}

int32_t GameCanonicalPercentFull(void)
{
    return PERCENT_FULL;
}

int64_t GameCanonicalHookCap(const char* name, int64_t default_value)
{
    return Port_HookCap(name, default_value);
}
