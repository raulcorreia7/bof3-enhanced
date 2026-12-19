#ifndef GAME_FORMULAS_FORMULA_CANONICAL_H
#define GAME_FORMULAS_FORMULA_CANONICAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Counts and sizes read straight from the decomp headers, so formula policy never repeats
     * game-supplied limits. */
    typedef struct FormulaCanonicalCounts
    {
        int growth_character_count;
        int growth_level_count;
        int ability_count;
        int character_ability_count;
        int character_count;
        int item_stack_max;
    } FormulaCanonicalCounts;

    typedef struct FormulaCanonicalAbility
    {
        uint32_t type;
        uint32_t ability_flags;
        uint32_t cost;
        uint32_t power;
    } FormulaCanonicalAbility;

    const FormulaCanonicalCounts* FormulaCanonicalCountsGet(void);
    const void* FormulaLevelGrowthTable(void);
    int FormulaCanonicalLevelGrowthRowSize(void);
    int FormulaCanonicalAbilityCount(void);
    int FormulaCanonicalAbilityInfo(int ability_id, FormulaCanonicalAbility* out);
    uint32_t FormulaCanonicalAbilityScalingFlags(int ability_id);

    /* Thin C bridge to the forced-included port ABI so C++ modules can query live hook caps. */
    int64_t FormulaCanonicalHookCap(const char* name, int64_t default_value);

#ifdef __cplusplus
}
#endif

#endif
