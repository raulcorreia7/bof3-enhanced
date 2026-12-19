#ifndef GAME_FORMULAS_CALC_RULES_H
#define GAME_FORMULAS_CALC_RULES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define CALC_RULES_VERSION 1U
#define CALC_SCALE_MAX_TERMS 4
#define CALC_BASIS_POINTS 10000

    /* Every numeric input that scaling rules can read, including all status and battle states. */
    typedef enum CalcSource
    {
        CALC_SOURCE_NONE = 0,
        CALC_SOURCE_MAX_HP,
        CALC_SOURCE_HP,
        CALC_SOURCE_MAX_AP,
        CALC_SOURCE_AP,
        CALC_SOURCE_POWER,
        CALC_SOURCE_DEFENSE,
        CALC_SOURCE_AGILITY,
        CALC_SOURCE_INTELLIGENCE,
        CALC_SOURCE_LEVEL,
        CALC_SOURCE_EXP,
        CALC_SOURCE_ZENNY,
        CALC_SOURCE_HIT_CHANCE,
        CALC_SOURCE_CRIT_CHANCE,
        CALC_SOURCE_EVASION,
        CALC_SOURCE_REPRISAL,
        CALC_SOURCE_SPEED,
        CALC_SOURCE_STATE_UNKNOWN_0,
        CALC_SOURCE_STATE_UNKNOWN_1,
        CALC_SOURCE_STATE_PARALYZED,
        CALC_SOURCE_STATE_BLIND,
        CALC_SOURCE_STATE_SILENCED,
        CALC_SOURCE_STATE_CONFUSED,
        CALC_SOURCE_STATE_SLEEPING,
        CALC_SOURCE_STATE_POISONED,
        CALC_SOURCE_STATE_PETRIFIED,
        CALC_SOURCE_STATE_UNKNOWN_9,
        CALC_SOURCE_STATE_EGG,
        CALC_SOURCE_STATE_LOW_HP,
        CALC_SOURCE_STATE_KO,
        CALC_SOURCE_STATE_DEFENDING,
        CALC_SOURCE_STATE_CHARGING,
        CALC_SOURCE_STATE_BERSERK,
        CALC_SOURCE_STATE_DRAGON_FORM,
        CALC_SOURCE_STATE_CRITICAL,
        CALC_SOURCE_COUNT
    } CalcSource;

    /* Every game value or stat that scaling rules can target. */
    typedef enum CalcValue
    {
        CALC_VALUE_MAX_HP = 0,
        CALC_VALUE_HP,
        CALC_VALUE_MAX_AP,
        CALC_VALUE_AP,
        CALC_VALUE_POWER,
        CALC_VALUE_DEFENSE,
        CALC_VALUE_AGILITY,
        CALC_VALUE_INTELLIGENCE,
        CALC_VALUE_LEVEL,
        CALC_VALUE_EXP,
        CALC_VALUE_ZENNY,
        CALC_VALUE_HIT_CHANCE,
        CALC_VALUE_CRIT_CHANCE,
        CALC_VALUE_EVASION,
        CALC_VALUE_REPRISAL,
        CALC_VALUE_SPEED,
        CALC_VALUE_PHYSICAL_ATTACK,
        CALC_VALUE_MAGIC_ATTACK,
        CALC_VALUE_HEAL,
        CALC_VALUE_STATUS,
        CALC_VALUE_STAT_CHANGE,
        CALC_VALUE_DRAIN_HP,
        CALC_VALUE_DRAIN_AP,
        CALC_VALUE_PERCENT_HP,
        CALC_VALUE_INSTANT_DEATH,
        CALC_VALUE_BREATH,
        CALC_VALUE_HYBRID_PHYSICAL,
        CALC_VALUE_DRAGON,
        CALC_VALUE_REVIVE,
        CALC_VALUE_CLEANSE,
        CALC_VALUE_UTILITY,
        CALC_VALUE_EXP_REWARD,
        CALC_VALUE_ZENNY_REWARD,
        CALC_VALUE_ITEM_COUNT,
        CALC_VALUE_DROP_CHANCE,
        CALC_VALUE_STEAL_CHANCE,
        CALC_VALUE_LEARN_CHANCE,
        CALC_VALUE_ESCAPE_CHANCE,
        CALC_VALUE_AP_COST,
        CALC_VALUE_DRAGON_AP_COST,
        CALC_VALUE_SHOP_BUY,
        CALC_VALUE_SHOP_SELL,
        CALC_VALUE_ENCOUNTER_RATE,
        CALC_VALUE_FIELD_REGEN_HP,
        CALC_VALUE_FIELD_REGEN_AP,
        CALC_VALUE_WALK_SPEED,
        CALC_VALUE_FISHING_TENSION,
        CALC_VALUE_DESERT_WATER,
        CALC_VALUE_COUNT
    } CalcValue;

    typedef struct CalcSources
    {
        int32_t value[CALC_SOURCE_COUNT];
    } CalcSources;

    typedef struct CalcScaleTerm
    {
        uint8_t source; /* CalcSource */
        int32_t per_100_source;
    } CalcScaleTerm;

    /* A rule turns a value into a percentage multiplier. Retail magic and healing use
     * base 100 + 100 per 100 Intelligence; other values default to a neutral 100%. */
    typedef struct CalcScaleRule
    {
        int enabled;
        int32_t base_percent;
        CalcScaleTerm terms[CALC_SCALE_MAX_TERMS];
        int32_t min_percent;
        int32_t max_percent;
        int32_t source_soft_cap;
        int32_t post_cap_efficiency_pct;
    } CalcScaleRule;

    typedef struct CalcLevelRules
    {
        int32_t max_level;
        uint32_t exp_ceiling;
        int32_t stat_soft_cap;
        int32_t post_cap_efficiency_pct;
        int32_t stat_hard_cap;
        int32_t hp_cap;
        int32_t ap_cap;
        uint32_t past_table_exp_base;
        uint32_t past_table_exp_step;
    } CalcLevelRules;

    typedef struct CalcRegenRule
    {
        int enabled;
        int32_t interval_steps;
        int32_t rate_basis_points;
        int32_t min_flat;
    } CalcRegenRule;

    typedef struct CalcRegenRules
    {
        CalcRegenRule hp;
        CalcRegenRule ap;
    } CalcRegenRules;

    typedef struct CalcChanceRules
    {
        int32_t drop_pity_step;
        int32_t drop_pity_max_misses;
        int32_t steal_pity_step;
        int32_t steal_pity_max_misses;
        int32_t learn_pity_shift_step;
        int32_t learn_pity_max_shift;
        int32_t escape_double_chance;
    } CalcChanceRules;

    typedef struct CalcEconomyRules
    {
        int32_t ap_cost_percent;
        int32_t dragon_ap_percent;
        int32_t ap_cost_cap;
        int32_t shop_buy_percent;
        int32_t shop_sell_percent;
        int32_t shop_min_price;
        int32_t shop_max_price;
        int32_t enforce_no_arbitrage;
        int32_t encounter_rate_percent;
    } CalcEconomyRules;

    typedef struct CalcRules
    {
        uint32_t version;
        CalcLevelRules levels;
        CalcScaleRule scaling[CALC_VALUE_COUNT];
        CalcRegenRules regen;
        CalcChanceRules chance;
        CalcEconomyRules economy;
    } CalcRules;

    typedef enum CalcPreset
    {
        CALC_PRESET_RETAIL = 0,
        CALC_PRESET_BALANCED,
        CALC_PRESET_EXTENDED,
        CALC_PRESET_UNBOUNDED,
        CALC_PRESET_COUNT
    } CalcPreset;

    void CalcRulesLoadPreset(CalcRules* out, CalcPreset preset);
    const char* CalcPresetName(CalcPreset preset);
    const char* CalcPresetDescription(CalcPreset preset);
    void CalcRulesNormalize(CalcRules* rules);
    int CalcRulesValidate(const CalcRules* rules);

    int32_t CalcScaleEffectiveSource(int32_t raw, const CalcScaleRule* rule);
    int32_t CalcScalePercent(const CalcScaleRule* rule, const CalcSources* sources);
    int32_t CalcPercent(int32_t value, int32_t percent);
    int32_t CalcApplyScaleRule(int32_t value, const CalcScaleRule* rule, const CalcSources* sources,
                               int32_t cap);

#ifdef __cplusplus
}
#endif

#endif
