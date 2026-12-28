#ifndef GAME_FORMULAS_GAME_CANONICAL_H
#define GAME_FORMULAS_GAME_CANONICAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Counts and sizes read straight from the decomp headers, so formula rules never repeat
     * game-supplied limits. */
    typedef struct GameCanonicalCounts
    {
        int growth_character_count;
        int growth_level_count;
        int ability_count;
        int character_ability_count;
        int character_count;
        int item_stack_max;
    } GameCanonicalCounts;

    typedef struct GameCanonicalAbility
    {
        uint32_t type;
        uint32_t ability_flags;
        uint32_t cost;
        uint32_t power;
    } GameCanonicalAbility;

    const GameCanonicalCounts* GameCanonicalCountsGet(void);
    const void* GameCanonicalLevelGrowthTable(void);
    int GameCanonicalLevelGrowthRowSize(void);
    int GameCanonicalAbilityCount(void);
    int GameCanonicalAbilityInfo(int ability_id, GameCanonicalAbility* out);
    int GameCanonicalEnemyAbilityInfo(int ability_id, uint8_t* targeting_flags, uint8_t* type,
                                      uint8_t* cost, uint8_t* power, uint16_t* trait_mask);
    uint32_t GameCanonicalAbilityScalingFlags(int ability_id);
    int32_t GameCanonicalPercentFull(void);

    /* Thin C bridge to the forced-included port ABI so C++ modules can query live hook caps. */
    int64_t GameCanonicalHookCap(const char* name, int64_t default_value);

#ifdef __cplusplus
}
#endif

#endif
