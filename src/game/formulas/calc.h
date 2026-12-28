#ifndef GAME_FORMULAS_CALC_H
#define GAME_FORMULAS_CALC_H

#include "calc_rules.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define CALC_OPS_VERSION 1U

    typedef struct CalcLevelGains
    {
        int32_t hp;
        int32_t ap;
        int32_t power;
        int32_t defense;
        int32_t agility;
        int32_t intelligence;
        uint8_t ability;
        uint8_t extra_ability;
    } CalcLevelGains;

    typedef enum CalcLevelOp
    {
        CALC_LEVEL_EXP_COST = 0,
        CALC_LEVEL_GAINS,
        CALC_LEVEL_TOTAL_EXP,
        CALC_LEVEL_NEXT_EXP,
        CALC_LEVEL_FOR_EXP,
        CALC_LEVEL_CAP_STAT,
        CALC_LEVEL_OP_COUNT
    } CalcLevelOp;

    typedef struct CalcLevelRequest
    {
        uint8_t op; /* CalcLevelOp */
        int character;
        int level;
        uint8_t value; /* CalcValue for stat caps */
        int32_t raw;
        uint32_t exp;
    } CalcLevelRequest;

    typedef struct CalcLevelResult
    {
        uint32_t exp;
        int32_t level;
        int32_t value;
        CalcLevelGains gains;
    } CalcLevelResult;

    /* Replaceable calculation interface for level-up EXP, gains, and stat caps. */
    typedef struct CalcOps
    {
        uint32_t version;
        uint32_t struct_size;
        void* context;
        int32_t (*level_calc)(void* context, const CalcRules* rules,
                              const CalcLevelRequest* request, CalcLevelResult* out);
    } CalcOps;

    const CalcOps* CalcDefaultOps(void);
    int CalcOpsValid(const CalcOps* ops);

    uint32_t CalcLevelUpExp(const CalcOps* ops, const CalcRules* rules, int character,
                            int target_level);
    void CalcLevelUpGains(const CalcOps* ops, const CalcRules* rules, int character,
                          int target_level, CalcLevelGains* out);
    uint32_t CalcTotalExpForLevel(const CalcOps* ops, const CalcRules* rules, int character,
                                  int level);
    uint32_t CalcNextLevelExp(const CalcOps* ops, const CalcRules* rules, int character,
                              int current_level);
    int CalcLevelForExp(const CalcOps* ops, const CalcRules* rules, int character, uint32_t exp);
    int32_t CalcCapStat(const CalcOps* ops, const CalcRules* rules, CalcValue stat, int32_t raw);

#ifdef __cplusplus
}
#endif

#endif
