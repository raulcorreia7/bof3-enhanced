#ifndef GAME_FORMULAS_CALC_DETAIL_H
#define GAME_FORMULAS_CALC_DETAIL_H

#include "calc_rules.h"

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct CalcLevelGains CalcLevelGains;

    uint32_t CalcDetailLevelUpExp(int character, int target_level, const CalcRules* rules);
    void CalcDetailLevelUpGains(int character, int target_level, const CalcRules* rules,
                                CalcLevelGains* out);
    uint32_t CalcDetailTotalExpForLevel(int character, int level, const CalcRules* rules);
    uint32_t CalcDetailNextLevelExp(int character, int current_level, const CalcRules* rules);
    int CalcDetailLevelForExp(int character, uint32_t exp, const CalcRules* rules);
    int32_t CalcDetailCapStat(const CalcRules* rules, CalcValue stat, int32_t raw);

#ifdef __cplusplus
}
#endif

#endif
