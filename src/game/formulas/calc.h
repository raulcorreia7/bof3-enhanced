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

    typedef struct CalcRegenState
    {
        uint32_t hp_steps;
        uint32_t ap_steps;
    } CalcRegenState;

    typedef struct CalcRegenInput
    {
        int32_t steps;
        int32_t current_hp;
        int32_t max_hp;
        int32_t current_ap;
        int32_t max_ap;
    } CalcRegenInput;

    typedef struct CalcRegenDelta
    {
        int32_t hp_delta;
        int32_t ap_delta;
        int32_t hp_ticks;
        int32_t ap_ticks;
    } CalcRegenDelta;

    typedef enum CalcChanceKind
    {
        CALC_CHANCE_PITY = 0,
        CALC_CHANCE_LEARN,
        CALC_CHANCE_ESCAPE,
        CALC_CHANCE_KIND_COUNT
    } CalcChanceKind;

    /* step, max_misses, max_shift and double_chance override the matching CalcChanceRules entry
     * when nonzero. */
    typedef struct CalcChanceInput
    {
        uint8_t kind; /* CalcChanceKind */
        int32_t base;
        int32_t ceiling;
        int32_t misses;
        int32_t attempts;
        int32_t step;
        int32_t max_misses;
        int32_t max_shift;
        int32_t double_chance;
    } CalcChanceInput;

    typedef enum CalcEconomyOp
    {
        CALC_ECONOMY_AP_COST = 0,
        CALC_ECONOMY_DRAGON_AP_COST,
        CALC_ECONOMY_SHOP_BUY,
        CALC_ECONOMY_SHOP_SELL,
        CALC_ECONOMY_ENCOUNTER_STEPS,
        CALC_ECONOMY_SCALE_REWARD,
        CALC_ECONOMY_SCALE_CHANCE,
        CALC_ECONOMY_OP_COUNT
    } CalcEconomyOp;

    typedef struct CalcEconomyRequest
    {
        uint8_t op; /* CalcEconomyOp */
        int32_t base;
        int32_t extra;
        int32_t cap;
    } CalcEconomyRequest;

    /* Replaceable calculation interface. Copy CalcDefaultOps() and swap any callback; rules
     * remain plain data and can also be swapped independently. */
    typedef struct CalcOps
    {
        uint32_t version;
        uint32_t struct_size;
        void* context;
        int32_t (*scale_value)(void* context, const CalcRules* rules, uint8_t value, int32_t base,
                               const CalcSources* sources, int32_t cap);
        int32_t (*level_calc)(void* context, const CalcRules* rules,
                              const CalcLevelRequest* request, CalcLevelResult* out);
        void (*field_regen)(void* context, const CalcRules* rules, CalcRegenState* state,
                            const CalcRegenInput* input, CalcRegenDelta* out);
        int32_t (*chance)(void* context, const CalcRules* rules, const CalcChanceInput* input);
        int32_t (*economy)(void* context, const CalcRules* rules,
                           const CalcEconomyRequest* request);
    } CalcOps;

    const CalcOps* CalcDefaultOps(void);
    int CalcOpsValid(const CalcOps* ops);

    int32_t CalcScaleValue(const CalcOps* ops, const CalcRules* rules, CalcValue value,
                           int32_t base, const CalcSources* sources, int32_t cap);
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
    void CalcAdvanceFieldRegen(const CalcOps* ops, const CalcRules* rules, CalcRegenState* state,
                               const CalcRegenInput* input, CalcRegenDelta* out);
    int32_t CalcChance(const CalcOps* ops, const CalcRules* rules, const CalcChanceInput* input);
    int32_t CalcApCost(const CalcOps* ops, const CalcRules* rules, int dragon, int32_t base);
    int32_t CalcShopPrice(const CalcOps* ops, const CalcRules* rules, int sell, int32_t base);
    int32_t CalcEncounterSteps(const CalcOps* ops, const CalcRules* rules, int32_t base);
    int32_t CalcScaleReward(const CalcOps* ops, int32_t value, int32_t multiplier, int32_t cap);
    int32_t CalcScaleChance(const CalcOps* ops, int32_t base, int32_t multiplier, int32_t cap);

#ifdef __cplusplus
}
#endif

#endif
