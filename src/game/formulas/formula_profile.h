#ifndef GAME_FORMULAS_FORMULA_PROFILE_H
#define GAME_FORMULAS_FORMULA_PROFILE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Versioned, data-only profile of the tunable gameplay formulas. It is kept free of engine and
 * settings types so the same profile can drive validation, presets, UI descriptors and tests. */
#define FORMULA_PROFILE_VERSION 1U
#define SCALING_MAX_TERMS 3
#define SCALING_BASIS_POINTS 10000

    typedef enum ScalingStat
    {
        SCALING_STAT_NONE = 0,
        SCALING_STAT_POWER,
        SCALING_STAT_DEFENSE,
        SCALING_STAT_AGILITY,
        SCALING_STAT_INTELLIGENCE,
        SCALING_STAT_MAX_HP,
        SCALING_STAT_MAX_AP,
        SCALING_STAT_LEVEL,
        SCALING_STAT_COUNT
    } ScalingStat;

    /* Formula families for every ability. One rule per family; abilities in the same family share
     * the scaling formula while their classification and vanilla stat basis are verified by the
     * ability manifest. */
    typedef enum AbilityCategory
    {
        ABILITY_CAT_ATTACK = 0,
        ABILITY_CAT_HEAL,
        ABILITY_CAT_STATUS,
        ABILITY_CAT_STAT_CHANGE,
        ABILITY_CAT_DRAIN_HP,
        ABILITY_CAT_DRAIN_AP,
        ABILITY_CAT_PERCENT_HP,
        ABILITY_CAT_INSTANT_DEATH,
        ABILITY_CAT_BREATH,
        ABILITY_CAT_HYBRID_PHYSICAL,
        ABILITY_CAT_DRAGON,
        ABILITY_CAT_REVIVE,
        ABILITY_CAT_CLEANSE,
        ABILITY_CAT_UTILITY,
        ABILITY_CAT_COUNT
    } AbilityCategory;

    typedef struct ScalingTerm
    {
        uint8_t stat; /* ScalingStat */
        int32_t per_100_stat; /* percentage points added per 100 stat points */
    } ScalingTerm;

    /* The rule computes the total stat multiplier (percent) of a formula family relative to its
     * unscaled base value. For standard magic and healing the retail engine already uses
     * (100 + INT) percent, which is exactly base_percent=100 plus INT*100 per 100 stat. Profiles
     * using these rules replace that built-in linear term rather than stacking on top of it. */
    typedef struct MagicScaleRule
    {
        int enabled;
        int32_t base_percent;
        ScalingTerm terms[SCALING_MAX_TERMS];
        int32_t min_percent;
        int32_t max_percent;
        int32_t stat_soft_cap;
        int32_t post_cap_efficiency_pct;
    } MagicScaleRule;

    typedef struct ProgressionProfile
    {
        int32_t max_level; /* Character.level is u8; 1..255 */
        uint32_t exp_ceiling;
        int32_t stat_soft_cap;
        int32_t post_cap_efficiency_pct;
        int32_t stat_hard_cap;
        int32_t hp_cap;
        int32_t ap_cap;
        uint32_t extended_exp_base;
        uint32_t extended_exp_step;
    } ProgressionProfile;

    typedef struct FieldRegenRule
    {
        int enabled;
        int32_t interval_steps;
        int32_t rate_basis_points; /* 10000 = 100% of max per tick */
        int32_t min_flat;
    } FieldRegenRule;

    typedef struct FieldRegenConfig
    {
        FieldRegenRule hp;
        FieldRegenRule ap;
    } FieldRegenConfig;

    typedef struct FieldRegenState
    {
        uint32_t hp_steps;
        uint32_t ap_steps;
    } FieldRegenState;

    typedef struct FieldRegenDelta
    {
        int32_t hp_delta;
        int32_t ap_delta;
        int32_t hp_ticks;
        int32_t ap_ticks;
    } FieldRegenDelta;

    typedef struct RngProfile
    {
        int32_t drop_pity_step;
        int32_t drop_pity_max_misses;
        int32_t steal_pity_step;
        int32_t steal_pity_max_misses;
        int32_t learn_pity_shift_step;
        int32_t learn_pity_max_shift;
        int32_t escape_double_chance;
    } RngProfile;

    typedef struct EconomyProfile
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
    } EconomyProfile;

    typedef struct FormulaProfile
    {
        uint32_t version;
        ProgressionProfile progression;
        MagicScaleRule magic[ABILITY_CAT_COUNT];
        FieldRegenConfig field_regen;
        RngProfile rng;
        EconomyProfile economy;
    } FormulaProfile;

    typedef enum FormulaPreset
    {
        FORMULA_PRESET_RETAIL = 0,
        FORMULA_PRESET_BALANCED,
        FORMULA_PRESET_EXTENDED,
        FORMULA_PRESET_UNBOUNDED,
        FORMULA_PRESET_COUNT
    } FormulaPreset;

    void FormulaProfileLoadPreset(FormulaProfile* out, FormulaPreset preset);
    const char* FormulaProfilePresetName(FormulaPreset preset);
    const char* FormulaProfilePresetDescription(FormulaPreset preset);
    void FormulaProfileNormalize(FormulaProfile* profile);
    int FormulaProfileValidate(const FormulaProfile* profile);

    int32_t MagicScaleEffectiveStat(int32_t stat, const MagicScaleRule* rule);
    int32_t MagicScalePercent(const MagicScaleRule* rule, const int32_t stats[SCALING_STAT_COUNT]);
    int32_t FormulaScalePercent(int32_t value, int32_t percent);
    int32_t MagicScaleApply(int32_t value, const MagicScaleRule* rule,
                            const int32_t stats[SCALING_STAT_COUNT], int32_t cap);

    void FieldRegenReset(FieldRegenState* state);
    void FieldRegenAdvance(FieldRegenState* state, const FieldRegenConfig* config, int32_t steps,
                           int32_t current_hp, int32_t max_hp, int32_t current_ap, int32_t max_ap,
                           FieldRegenDelta* out);

    int32_t ChanceWithPity(int32_t base_chance, int32_t ceiling, int32_t misses, int32_t step,
                           int32_t max_misses);
    int32_t LearnDenominatorWithPity(int32_t denominator, int32_t attempts, int32_t shift_step,
                                     int32_t max_shift);
    int32_t EscapeChanceApply(int32_t base_escape, int32_t double_chance, int32_t ceiling);
    int32_t FormulaApCostApply(int32_t base_cost, int32_t cost_percent, int32_t cap);
    int32_t FormulaShopPriceApply(int32_t base_price, int32_t percent, int32_t min_price,
                                  int32_t max_price);
    int32_t FormulaShopSellPriceApply(int32_t base_price, int32_t buy_percent, int32_t sell_percent,
                                      int32_t enforce_no_arbitrage, int32_t min_price,
                                      int32_t max_price);
    int32_t FormulaEncounterThresholdApply(int32_t base_threshold, int32_t encounter_rate_percent);
    int32_t FormulaRewardScaleApply(int32_t value, int32_t multiplier, int32_t cap);
    int32_t ChanceScaleApply(int32_t base_chance, int32_t multiplier, int32_t cap);

#ifdef __cplusplus
}
#endif

#endif
