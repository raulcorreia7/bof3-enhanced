#ifndef GAME_FORMULAS_PROGRESSION_H
#define GAME_FORMULAS_PROGRESSION_H

#include "formula_profile.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum ProgressionStat
    {
        PROGRESSION_STAT_HP = 0,
        PROGRESSION_STAT_AP,
        PROGRESSION_STAT_POWER,
        PROGRESSION_STAT_DEFENSE,
        PROGRESSION_STAT_AGILITY,
        PROGRESSION_STAT_INTELLIGENCE
    } ProgressionStat;

    typedef struct LevelGains
    {
        int hp;
        int ap;
        int power;
        int defense;
        int agility;
        int intelligence;
        uint8_t ability;
        uint8_t extra_ability;
    } LevelGains;

    /* Vanilla rows 1..98 are returned verbatim. Rows from INDEX 99 onward (level 100+) use the
     * profile's extended EXP cost and spread the average of the level-80..98 growth tail across
     * each new level, with no new natural abilities. */
    uint32_t ProgressionRowExp(int character_index, int row_index, const FormulaProfile* profile);
    LevelGains ProgressionRowGains(int character_index, int row_index,
                                   const FormulaProfile* profile);
    uint32_t ProgressionTotalExpForLevel(int character_index, int level,
                                         const FormulaProfile* profile);
    uint32_t ProgressionNextLevelExp(int character_index, int level, const FormulaProfile* profile);
    int ProgressionLevelForExp(int character_index, uint32_t exp, const FormulaProfile* profile);
    int32_t ProgressionApplyStatCap(int32_t raw_value, const FormulaProfile* profile,
                                    ProgressionStat stat);

#ifdef __cplusplus
}
#endif

#endif
