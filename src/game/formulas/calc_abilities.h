#ifndef GAME_FORMULAS_CALC_ABILITIES_H
#define GAME_FORMULAS_CALC_ABILITIES_H

#include "calc_rules.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Semantic flags verified against the retail ability table and effect handlers. They describe
     * what a spell does, independent of its display name or ability type nibble. */
    typedef enum AbilityFlag
    {
        ABILITY_FLAG_NONE = 0,
        ABILITY_FLAG_DAMAGE = 1u << 0,
        ABILITY_FLAG_PHYSICAL = 1u << 1,
        ABILITY_FLAG_AFFECTS_STATS = 1u << 2,
        ABILITY_FLAG_STATUS = 1u << 3,
        ABILITY_FLAG_HEAL = 1u << 4,
        ABILITY_FLAG_REVIVE = 1u << 5,
        ABILITY_FLAG_CLEANSE = 1u << 6,
        ABILITY_FLAG_DRAIN_HP = 1u << 7,
        ABILITY_FLAG_DRAIN_AP = 1u << 8,
        ABILITY_FLAG_PERCENT_HP = 1u << 9,
        ABILITY_FLAG_INSTANT_DEATH = 1u << 10,
        ABILITY_FLAG_BREATH = 1u << 11,
        ABILITY_FLAG_DRAGON_GENE = 1u << 12,
        ABILITY_FLAG_STEAL = 1u << 13,
        ABILITY_FLAG_UTILITY = 1u << 14,
        ABILITY_FLAG_PLACEHOLDER = 1u << 15
    } AbilityFlag;

    typedef struct AbilityScalingSpec
    {
        uint8_t category; /* CalcValue */
        uint32_t flags;
        uint8_t primary_stat; /* CalcSource recommended by the mechanic */
        uint8_t secondary_stat; /* CalcSource alternate/secondary axis */
    } AbilityScalingSpec;

    typedef struct CalcAbilityInfo
    {
        uint8_t category; /* CalcValue */
        uint32_t flags; /* AbilityFlag bitmask */
        uint8_t primary_stat; /* CalcSource */
        uint8_t secondary_stat; /* CalcSource */
    } CalcAbilityInfo;

    int AbilityScalingCount(void);
    const AbilityScalingSpec* AbilityScalingSpecFor(int ability_id);
    int AbilityScalingCategoryFor(int ability_id);
    bool CalcAbilityLookup(int ability_id, CalcAbilityInfo* out);
    /* Returns 1 when all 1..227 abilities are classified with at least one semantic flag. */
    int AbilityScalingValidate(void);

#ifdef __cplusplus
}
#endif

#endif
