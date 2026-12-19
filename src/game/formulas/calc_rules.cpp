#include "calc_rules.h"

#include "game_canonical.h"
#include "game_limits.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <limits>

namespace
{

/* Schema bounds protect ABI integer widths, not game balance. */
constexpr int32_t kFullEfficiencyPct = 100;
constexpr int32_t kZero = 0;
constexpr int32_t kLevelSchemaMin = 1;
constexpr int32_t kLevelSchemaMax = std::numeric_limits<uint8_t>::max(); // Character.level is u8
constexpr uint32_t kExpCeilingSchemaMin = 1U;
constexpr uint32_t kExpCeilingSchemaMax = 2'000'000'000U; // stay within hook's signed 32-bit API
constexpr uint32_t kPastTableExpComponentSchemaMax = 1'000'000'000U; // avoids u32 row-cost wrap
constexpr int32_t kStatCapSchemaMin = 1;
constexpr int32_t kStatCapSchemaMax = std::numeric_limits<uint16_t>::max(); // stat fields are u16
constexpr int32_t kApCapSchemaMin = 0;
constexpr int32_t kHpCapSchemaMin = 1;
constexpr int32_t kEfficiencySchemaMin = 0;
constexpr int32_t kEfficiencySchemaMax = 100;
constexpr int32_t kRulePercentSchemaMax = 100000; // 1000x ceiling
constexpr int32_t kRuleMinPercentSchemaMin = 1;
constexpr int32_t kTermPer100SchemaLimit = 1000; // +-1000 percentage points per 100 stat
constexpr int32_t kRuleSoftCapSchemaMin = 0;
constexpr int32_t kRegenIntervalSchemaMax = 100000;
constexpr int32_t kRegenRateBpSchemaMax = 100000; // up to 1000% of max per tick
constexpr int32_t kMinFlatSchemaMax = std::numeric_limits<uint16_t>::max();
constexpr int32_t kPityMaxMissesSchemaMax = 1000;
constexpr int32_t kDropPityStepSchemaMax = std::numeric_limits<uint8_t>::max(); // roll is 0..255
constexpr int32_t kStealPityStepSchemaMax = 1 << 8; // 1/256 odds units
constexpr int32_t kLearnShiftStepSchemaMax = 8;
constexpr int32_t kBitShiftSchemaMax = std::numeric_limits<int32_t>::digits - 1;
constexpr int32_t kEscapeDoubleSchemaMax = 1;
constexpr int32_t kApCostPercentSchemaMax = 1000; // up to 1000%
constexpr int32_t kApCostCapSchemaMax = std::numeric_limits<uint8_t>::max(); // cost field is u8
constexpr int32_t kShopPercentSchemaMin = 1;
constexpr int32_t kShopPercentSchemaMax = 10000; // 1..10000%
constexpr int32_t kShopMinPriceSchemaMin = 1;
constexpr int32_t kEncounterRateSchemaMax = 1000; // 0..1000%

/* Named tuning policy for the non-retail presets. These are deliberate rule choices, not
 * canonical game defaults; retail defaults come from game_canonical and game_limits. */
constexpr uint32_t kPastTableExpBaseDefault =
    std::numeric_limits<uint16_t>::max(); // u16 row cost cap
constexpr uint32_t kPastTableExpStepTuning = 4096U;

constexpr int32_t kNeutralRuleMinPercent = 25;
constexpr int32_t kNeutralRuleMaxPercent = 40000;
constexpr int32_t kBalancedIntSoftCap = 250;
constexpr int32_t kBalancedPostCapEfficiencyPct = 50;
constexpr int32_t kBalancedMinMagicPercent = 50;
constexpr int32_t kBalancedMaxMagicPercent = 1000;
constexpr int32_t kBalancedMaxControlPercent = 500;

constexpr int32_t kExtendedMaxLevel = 150;
constexpr uint32_t kExtendedExpCeiling = 25'000'000U;
constexpr int32_t kExtendedPostCapEfficiencyPct = 75;
constexpr int32_t kExtendedStatHardCap = 2999;
constexpr int32_t kExtendedRuleMinPercent = 50;
constexpr int32_t kExtendedPostCapIntEfficiencyPct = 60;
constexpr int32_t kExtendedControlIntPer100 = 25;
constexpr int32_t kExtendedControlMaxPercent = 300;
constexpr int32_t kExtendedDrainHpIntPer100 = 50;
constexpr int32_t kExtendedDrainHpMaxPercent = 400;
constexpr int32_t kDrainApIntPer100 = 25;
constexpr int32_t kDrainApMaxPercent = 300;
constexpr int32_t kLevelPer100Five = 5;
constexpr int32_t kLevelPer100Ten = 10;
constexpr int32_t kExtendedPercentHpMaxPercent = 150;
constexpr int32_t kExtendedInstantDeathIntPer100 = 25;
constexpr int32_t kExtendedInstantDeathMaxPercent = 200;
constexpr int32_t kExtendedBreathMaxPercent = 200;
constexpr int32_t kHybridLevelPer100 = 5;
constexpr int32_t kHybridMaxPercent = 150;
constexpr int32_t kReviveIntPer100 = 25;
constexpr int32_t kReviveMaxPercent = 200;

constexpr int32_t kUnboundedMaxLevel = kLevelSchemaMax;
constexpr uint32_t kUnboundedExpCeiling = 99'999'999U;
constexpr int32_t kUnboundedPostCapEfficiencyPct = 50;
constexpr int32_t kUnboundedStatHardCap = 4999;
constexpr int32_t kUnboundedHpCap = 9999;
constexpr int32_t kUnboundedApCap = 9999;
constexpr int32_t kUnboundedAttackMaxPercent = 2000;
constexpr int32_t kUnboundedControlIntPer100 = 50;
constexpr int32_t kUnboundedControlMaxPercent = 400;
constexpr int32_t kUnboundedDrainHpIntPer100 = 75;
constexpr int32_t kUnboundedDrainHpMaxPercent = 500;
constexpr int32_t kUnboundedDrainApMaxPercent = 300;
constexpr int32_t kUnboundedPercentHpMaxPercent = 250;
constexpr int32_t kUnboundedInstantDeathIntPer100 = 30;
constexpr int32_t kUnboundedInstantDeathMaxPercent = 250;
constexpr int32_t kUnboundedBreathMaxPercent = 250;
constexpr int32_t kUnboundedMaxHpPer100 = 10;
constexpr int32_t kUnboundedAgilityPer100 = 10;
constexpr int32_t kUnboundedMinPercent = 50;
constexpr int32_t kControlNeutralMinPercent = 100;
constexpr int32_t kControlNeutralMaxPercent = 100;

constexpr int32_t kRegenMinFlat = 1;
constexpr int32_t kBalancedHpRegenIntervalSteps = 10;
constexpr int32_t kBalancedApRegenIntervalSteps = 20;
constexpr int32_t kExtendedHpRegenIntervalSteps = 8;
constexpr int32_t kExtendedApRegenIntervalSteps = 16;
constexpr int32_t kUnboundedHpRegenIntervalSteps = 5;
constexpr int32_t kUnboundedApRegenIntervalSteps = 10;

constexpr int32_t kBalancedDropPityStep = 4;
constexpr int32_t kBalancedDropPityMaxMisses = 12;
constexpr int32_t kBalancedStealPityStep = 32;
constexpr int32_t kBalancedStealPityMaxMisses = 6;
constexpr int32_t kLearnPityShiftStep = 1;
constexpr int32_t kBalancedLearnPityMaxShift = 4;
constexpr int32_t kExtendedDropPityStep = 6;
constexpr int32_t kExtendedDropPityMaxMisses = 10;
constexpr int32_t kExtendedStealPityStep = 48;
constexpr int32_t kExtendedStealPityMaxMisses = 5;
constexpr int32_t kExtendedLearnPityMaxShift = 6;
constexpr int32_t kUnboundedDropPityStep = 8;
constexpr int32_t kUnboundedDropPityMaxMisses = 8;
constexpr int32_t kUnboundedStealPityStep = 64;
constexpr int32_t kUnboundedStealPityMaxMisses = 4;
constexpr int32_t kUnboundedLearnPityMaxShift = 7;
constexpr int32_t kEscapeDoubleChanceEnabled = 1;

int32_t ClampI32(int32_t value, int32_t low, int32_t high)
{
    return std::clamp(value, low, high);
}

int32_t ZennySchemaMax()
{
    const int32_t limit = GameLimitDefault(GAME_LIMIT_ZENNY);
    return limit >= kShopMinPriceSchemaMin ? limit : std::numeric_limits<int32_t>::max();
}

int32_t ClampI64ToI32(int64_t value, int32_t low, int32_t high)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, low, high));
}

void SetRule(CalcScaleRule* rule, int enabled, int32_t base_percent, CalcSource source1,
             int32_t per1, CalcSource source2, int32_t per2, int32_t min_percent,
             int32_t max_percent, int32_t soft_cap, int32_t post_cap_efficiency)
{
    *rule = CalcScaleRule{};
    rule->enabled = enabled;
    rule->base_percent = base_percent;
    rule->terms[0].source = static_cast<uint8_t>(source1);
    rule->terms[0].per_100_source = per1;
    rule->terms[1].source = static_cast<uint8_t>(source2);
    rule->terms[1].per_100_source = per2;
    rule->min_percent = min_percent;
    rule->max_percent = max_percent;
    rule->source_soft_cap = soft_cap;
    rule->post_cap_efficiency_pct = post_cap_efficiency;
}

void SetRegenRule(CalcRegenRule* rule, int enabled, int32_t interval_steps,
                  int32_t rate_basis_points, int32_t min_flat)
{
    rule->enabled = enabled;
    rule->interval_steps = interval_steps;
    rule->rate_basis_points = rate_basis_points;
    rule->min_flat = min_flat;
}

void SetVanillaIntRule(CalcScaleRule* rule, int32_t full_percent, int32_t stat_cap)
{
    /* The retail engine's magic and heal formulas multiply by (Intelligence + 100) percent. */
    SetRule(rule, 1, full_percent, CALC_SOURCE_INTELLIGENCE, full_percent, CALC_SOURCE_NONE, kZero,
            kNeutralRuleMinPercent, kNeutralRuleMaxPercent, stat_cap, kFullEfficiencyPct);
}

void LoadRetail(CalcRules* rules)
{
    *rules = CalcRules{};
    rules->version = CALC_RULES_VERSION;
    const int32_t full = GameCanonicalPercentFull();
    const int32_t hp_cap = GameLimitDefault(GAME_LIMIT_HP);
    const int32_t ap_cap = GameLimitDefault(GAME_LIMIT_AP);
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    rules->levels = CalcLevelRules{
        .max_level = GameLimitDefault(GAME_LIMIT_LEVEL),
        .exp_ceiling = static_cast<uint32_t>(GameLimitDefault(GAME_LIMIT_EXP)),
        .stat_soft_cap = stat_cap,
        .post_cap_efficiency_pct = full,
        .stat_hard_cap = stat_cap,
        .hp_cap = hp_cap,
        .ap_cap = ap_cap,
        .past_table_exp_base = kPastTableExpBaseDefault,
        .past_table_exp_step = kPastTableExpStepTuning,
    };

    const CalcScaleRule neutral = {.enabled = 1,
                                   .base_percent = full,
                                   .terms = {{CALC_SOURCE_NONE, kZero},
                                             {CALC_SOURCE_NONE, kZero},
                                             {CALC_SOURCE_NONE, kZero},
                                             {CALC_SOURCE_NONE, kZero}},
                                   .min_percent = kNeutralRuleMinPercent,
                                   .max_percent = kNeutralRuleMaxPercent,
                                   .source_soft_cap = stat_cap,
                                   .post_cap_efficiency_pct = kFullEfficiencyPct};
    for (int i = 0; i < CALC_VALUE_COUNT; ++i)
    {
        rules->scaling[i] = neutral;
    }
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_MAGIC_ATTACK], full, stat_cap);
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_HEAL], full, stat_cap);
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_DRAGON], full, stat_cap);

    rules->regen.hp = CalcRegenRule{0, 1, kZero, kZero};
    rules->regen.ap = CalcRegenRule{0, 1, kZero, kZero};
    rules->chance = CalcChanceRules{0, 0, 0, 0, 0, 0, 0};
    rules->economy = CalcEconomyRules{
        .ap_cost_percent = full,
        .dragon_ap_percent = full,
        .ap_cost_cap = kApCostCapSchemaMax,
        .shop_buy_percent = full,
        .shop_sell_percent = full,
        .shop_min_price = kShopMinPriceSchemaMin,
        .shop_max_price = GameLimitDefault(GAME_LIMIT_ZENNY),
        .enforce_no_arbitrage = 1,
        .encounter_rate_percent = full,
    };
}

void LoadBalanced(CalcRules* rules)
{
    LoadRetail(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    const int32_t bp_half_percent = bp_one_percent / 2;

    for (const CalcValue value : {CALC_VALUE_MAGIC_ATTACK, CALC_VALUE_HEAL, CALC_VALUE_DRAGON})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_INTELLIGENCE, full, CALC_SOURCE_NONE,
                kZero, kBalancedMinMagicPercent, kBalancedMaxMagicPercent, kBalancedIntSoftCap,
                kBalancedPostCapEfficiencyPct);
    }
    for (const CalcValue value : {CALC_VALUE_STATUS, CALC_VALUE_STAT_CHANGE})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
                kBalancedMinMagicPercent, kBalancedMaxControlPercent, stat_cap, kFullEfficiencyPct);
    }

    SetRegenRule(&rules->regen.hp, 1, kBalancedHpRegenIntervalSteps, bp_one_percent, kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kBalancedApRegenIntervalSteps, bp_half_percent,
                 kRegenMinFlat);
    rules->chance = CalcChanceRules{kBalancedDropPityStep,     kBalancedDropPityMaxMisses,
                                    kBalancedStealPityStep,    kBalancedStealPityMaxMisses,
                                    kLearnPityShiftStep,       kBalancedLearnPityMaxShift,
                                    kEscapeDoubleChanceEnabled};
    rules->economy.enforce_no_arbitrage = 1;
}

void LoadExtended(CalcRules* rules)
{
    LoadBalanced(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t neutral_cap = GameLimitDefault(GAME_LIMIT_STAT);
    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    const int32_t bp_two_percent = 2 * bp_one_percent;
    rules->levels.max_level = kExtendedMaxLevel;
    rules->levels.exp_ceiling = kExtendedExpCeiling;
    rules->levels.post_cap_efficiency_pct = kExtendedPostCapEfficiencyPct;
    rules->levels.stat_hard_cap = kExtendedStatHardCap;
    rules->levels.hp_cap = kExtendedStatHardCap;
    rules->levels.ap_cap = kExtendedStatHardCap;

    for (const CalcValue value : {CALC_VALUE_MAGIC_ATTACK, CALC_VALUE_HEAL, CALC_VALUE_DRAGON})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_INTELLIGENCE, full, CALC_SOURCE_NONE,
                kZero, kExtendedRuleMinPercent, kBalancedMaxMagicPercent, kBalancedIntSoftCap,
                kExtendedPostCapIntEfficiencyPct);
    }
    for (const CalcValue value : {CALC_VALUE_STATUS, CALC_VALUE_STAT_CHANGE})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_INTELLIGENCE,
                kExtendedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five,
                kExtendedRuleMinPercent, kExtendedControlMaxPercent, kBalancedIntSoftCap,
                kExtendedPostCapIntEfficiencyPct);
    }
    SetRule(&rules->scaling[CALC_VALUE_DRAIN_HP], 1, full, CALC_SOURCE_INTELLIGENCE,
            kExtendedDrainHpIntPer100, CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent,
            kExtendedDrainHpMaxPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_DRAIN_AP], 1, full, CALC_SOURCE_INTELLIGENCE,
            kDrainApIntPer100, CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent, kDrainApMaxPercent,
            kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_PERCENT_HP], 1, full, CALC_SOURCE_LEVEL, kLevelPer100Five,
            CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent, kExtendedPercentHpMaxPercent,
            neutral_cap, kFullEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_INSTANT_DEATH], 1, full, CALC_SOURCE_INTELLIGENCE,
            kExtendedInstantDeathIntPer100, CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent,
            kExtendedInstantDeathMaxPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_BREATH], 1, full, CALC_SOURCE_LEVEL, kLevelPer100Five,
            CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent, kExtendedBreathMaxPercent,
            neutral_cap, kFullEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_HYBRID_PHYSICAL], 1, full, CALC_SOURCE_LEVEL,
            kHybridLevelPer100, CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent, kHybridMaxPercent,
            neutral_cap, kFullEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_REVIVE], 1, full, CALC_SOURCE_INTELLIGENCE, kReviveIntPer100,
            CALC_SOURCE_NONE, kZero, kExtendedRuleMinPercent, kReviveMaxPercent,
            kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);

    SetRegenRule(&rules->regen.hp, 1, kExtendedHpRegenIntervalSteps, bp_two_percent, kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kExtendedApRegenIntervalSteps, bp_one_percent, kRegenMinFlat);
    rules->chance = CalcChanceRules{kExtendedDropPityStep,     kExtendedDropPityMaxMisses,
                                    kExtendedStealPityStep,    kExtendedStealPityMaxMisses,
                                    kLearnPityShiftStep,       kExtendedLearnPityMaxShift,
                                    kEscapeDoubleChanceEnabled};
}

void LoadUnbounded(CalcRules* rules)
{
    LoadExtended(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t neutral_cap = GameLimitDefault(GAME_LIMIT_STAT);
    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    const int32_t bp_two_percent = 2 * bp_one_percent;
    const int32_t bp_five_percent = 5 * bp_one_percent;
    rules->levels.max_level = kUnboundedMaxLevel;
    rules->levels.exp_ceiling = kUnboundedExpCeiling;
    rules->levels.post_cap_efficiency_pct = kUnboundedPostCapEfficiencyPct;
    rules->levels.stat_hard_cap = kUnboundedStatHardCap;
    rules->levels.hp_cap = kUnboundedHpCap;
    rules->levels.ap_cap = kUnboundedApCap;

    for (const CalcValue value : {CALC_VALUE_MAGIC_ATTACK, CALC_VALUE_HEAL, CALC_VALUE_DRAGON})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_INTELLIGENCE, full, CALC_SOURCE_LEVEL,
                kLevelPer100Ten, kUnboundedMinPercent, kUnboundedAttackMaxPercent, neutral_cap,
                kUnboundedPostCapEfficiencyPct);
    }
    for (const CalcValue value : {CALC_VALUE_STATUS, CALC_VALUE_STAT_CHANGE})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_INTELLIGENCE,
                kUnboundedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five,
                kUnboundedMinPercent, kUnboundedControlMaxPercent, neutral_cap,
                kUnboundedPostCapEfficiencyPct);
    }
    SetRule(&rules->scaling[CALC_VALUE_DRAIN_HP], 1, full, CALC_SOURCE_INTELLIGENCE,
            kUnboundedDrainHpIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kUnboundedMinPercent,
            kUnboundedDrainHpMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_DRAIN_AP], 1, full, CALC_SOURCE_INTELLIGENCE,
            kDrainApIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kUnboundedMinPercent,
            kUnboundedDrainApMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_PERCENT_HP], 1, full, CALC_SOURCE_LEVEL, kLevelPer100Ten,
            CALC_SOURCE_NONE, kZero, kUnboundedMinPercent, kUnboundedPercentHpMaxPercent,
            neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_INSTANT_DEATH], 1, full, CALC_SOURCE_INTELLIGENCE,
            kUnboundedInstantDeathIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five,
            kUnboundedMinPercent, kUnboundedInstantDeathMaxPercent, neutral_cap,
            kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_BREATH], 1, full, CALC_SOURCE_LEVEL, kLevelPer100Ten,
            CALC_SOURCE_MAX_HP, kUnboundedMaxHpPer100, kUnboundedMinPercent,
            kUnboundedBreathMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_HYBRID_PHYSICAL], 1, full, CALC_SOURCE_AGILITY,
            kUnboundedAgilityPer100, CALC_SOURCE_LEVEL, kHybridLevelPer100, kUnboundedMinPercent,
            kHybridMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&rules->scaling[CALC_VALUE_REVIVE], 1, full, CALC_SOURCE_INTELLIGENCE, kReviveIntPer100,
            CALC_SOURCE_NONE, kZero, kUnboundedMinPercent, kReviveMaxPercent, neutral_cap,
            kUnboundedPostCapEfficiencyPct);
    for (const CalcValue value : {CALC_VALUE_CLEANSE, CALC_VALUE_UTILITY})
    {
        SetRule(&rules->scaling[value], 1, full, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
                kControlNeutralMinPercent, kControlNeutralMaxPercent, neutral_cap,
                kFullEfficiencyPct);
    }

    SetRegenRule(&rules->regen.hp, 1, kUnboundedHpRegenIntervalSteps, bp_five_percent,
                 kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kUnboundedApRegenIntervalSteps, bp_two_percent,
                 kRegenMinFlat);
    rules->chance = CalcChanceRules{kUnboundedDropPityStep,    kUnboundedDropPityMaxMisses,
                                    kUnboundedStealPityStep,   kUnboundedStealPityMaxMisses,
                                    kLearnPityShiftStep,       kUnboundedLearnPityMaxShift,
                                    kEscapeDoubleChanceEnabled};
}

} // namespace

void CalcRulesLoadPreset(CalcRules* out, CalcPreset preset)
{
    if (out == nullptr)
    {
        return;
    }
    switch (preset)
    {
    case CALC_PRESET_BALANCED:
        LoadBalanced(out);
        break;
    case CALC_PRESET_EXTENDED:
        LoadExtended(out);
        break;
    case CALC_PRESET_UNBOUNDED:
        LoadUnbounded(out);
        break;
    case CALC_PRESET_RETAIL:
    default:
        LoadRetail(out);
        break;
    }
    CalcRulesNormalize(out);
}

const char* CalcPresetName(CalcPreset preset)
{
    switch (preset)
    {
    case CALC_PRESET_RETAIL:
        return "retail";
    case CALC_PRESET_BALANCED:
        return "balanced";
    case CALC_PRESET_EXTENDED:
        return "extended";
    case CALC_PRESET_UNBOUNDED:
        return "unbounded";
    default:
        return "custom";
    }
}

const char* CalcPresetDescription(CalcPreset preset)
{
    switch (preset)
    {
    case CALC_PRESET_RETAIL:
        return "Exact vanilla formulas, caps and progression.";
    case CALC_PRESET_BALANCED:
        return "Vanilla level cap with tapered late INT, smooth RNG pity, split HP/AP field regen "
               "and no shop arbitrage.";
    case CALC_PRESET_EXTENDED:
        return "Extended level cap, soft-capped post-vanilla growth, mild scaling for every magic "
               "family and stronger field recovery.";
    case CALC_PRESET_UNBOUNDED:
        return "Maximum representable level, diminishing returns past the soft caps, every magic "
               "family scales with its relevant stats and capped RNG pity.";
    default:
        return "Custom formula rules.";
    }
}

void CalcRulesNormalize(CalcRules* rules)
{
    if (rules == nullptr)
    {
        return;
    }
    rules->version = CALC_RULES_VERSION;
    const int32_t zenny_schema_max = ZennySchemaMax();
    CalcLevelRules* lv = &rules->levels;
    lv->max_level = ClampI32(lv->max_level, kLevelSchemaMin, kLevelSchemaMax);
    lv->exp_ceiling = static_cast<uint32_t>(ClampI64ToI32(
        (int64_t)lv->exp_ceiling, (int32_t)kExpCeilingSchemaMin, (int32_t)kExpCeilingSchemaMax));
    lv->stat_soft_cap = ClampI32(lv->stat_soft_cap, kStatCapSchemaMin, kStatCapSchemaMax);
    lv->post_cap_efficiency_pct =
        ClampI32(lv->post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
    lv->stat_hard_cap = ClampI32(lv->stat_hard_cap, lv->stat_soft_cap, kStatCapSchemaMax);
    lv->hp_cap = ClampI32(lv->hp_cap, kHpCapSchemaMin, kStatCapSchemaMax);
    lv->ap_cap = ClampI32(lv->ap_cap, kApCapSchemaMin, kStatCapSchemaMax);
    if (lv->past_table_exp_base == 0U)
    {
        lv->past_table_exp_base = kPastTableExpBaseDefault;
    }
    if (lv->past_table_exp_base > kPastTableExpComponentSchemaMax)
    {
        lv->past_table_exp_base = kPastTableExpComponentSchemaMax;
    }
    if (lv->past_table_exp_step > kPastTableExpComponentSchemaMax)
    {
        lv->past_table_exp_step = kPastTableExpComponentSchemaMax;
    }

    for (int i = 0; i < CALC_VALUE_COUNT; ++i)
    {
        CalcScaleRule* rule = &rules->scaling[i];
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->base_percent = ClampI32(rule->base_percent, 0, kRulePercentSchemaMax);
        for (int t = 0; t < CALC_SCALE_MAX_TERMS; ++t)
        {
            if (rule->terms[t].source >= static_cast<uint8_t>(CALC_SOURCE_COUNT))
            {
                rule->terms[t].source = static_cast<uint8_t>(CALC_SOURCE_NONE);
                rule->terms[t].per_100_source = kZero;
            }
            rule->terms[t].per_100_source = ClampI32(
                rule->terms[t].per_100_source, -kTermPer100SchemaLimit, kTermPer100SchemaLimit);
        }
        rule->min_percent =
            ClampI32(rule->min_percent, kRuleMinPercentSchemaMin, kRulePercentSchemaMax);
        rule->max_percent = ClampI32(rule->max_percent, rule->min_percent, kRulePercentSchemaMax);
        rule->source_soft_cap =
            ClampI32(rule->source_soft_cap, kRuleSoftCapSchemaMin, kStatCapSchemaMax);
        rule->post_cap_efficiency_pct =
            ClampI32(rule->post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
    }

    CalcRegenRule* regen[2] = {&rules->regen.hp, &rules->regen.ap};
    for (CalcRegenRule* rule : regen)
    {
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->interval_steps = ClampI32(rule->interval_steps, 1, kRegenIntervalSchemaMax);
        rule->rate_basis_points = ClampI32(rule->rate_basis_points, 0, kRegenRateBpSchemaMax);
        rule->min_flat = ClampI32(rule->min_flat, 0, kMinFlatSchemaMax);
    }

    CalcChanceRules* chance = &rules->chance;
    chance->drop_pity_step = ClampI32(chance->drop_pity_step, 0, kDropPityStepSchemaMax);
    chance->drop_pity_max_misses =
        ClampI32(chance->drop_pity_max_misses, 0, kPityMaxMissesSchemaMax);
    chance->steal_pity_step = ClampI32(chance->steal_pity_step, 0, kStealPityStepSchemaMax);
    chance->steal_pity_max_misses =
        ClampI32(chance->steal_pity_max_misses, 0, kPityMaxMissesSchemaMax);
    chance->learn_pity_shift_step =
        ClampI32(chance->learn_pity_shift_step, 0, kLearnShiftStepSchemaMax);
    chance->learn_pity_max_shift = ClampI32(chance->learn_pity_max_shift, 0, kBitShiftSchemaMax);
    chance->escape_double_chance =
        ClampI32(chance->escape_double_chance, 0, kEscapeDoubleSchemaMax);

    CalcEconomyRules* ec = &rules->economy;
    ec->ap_cost_percent = ClampI32(ec->ap_cost_percent, 0, kApCostPercentSchemaMax);
    ec->dragon_ap_percent = ClampI32(ec->dragon_ap_percent, 0, kApCostPercentSchemaMax);
    ec->ap_cost_cap = ClampI32(ec->ap_cost_cap, 1, kApCostCapSchemaMax);
    ec->shop_buy_percent =
        ClampI32(ec->shop_buy_percent, kShopPercentSchemaMin, kShopPercentSchemaMax);
    ec->shop_sell_percent =
        ClampI32(ec->shop_sell_percent, kShopPercentSchemaMin, kShopPercentSchemaMax);
    ec->shop_min_price = ClampI32(ec->shop_min_price, kShopMinPriceSchemaMin, zenny_schema_max);
    ec->shop_max_price = ClampI32(ec->shop_max_price, ec->shop_min_price, zenny_schema_max);
    ec->enforce_no_arbitrage = ec->enforce_no_arbitrage != 0 ? 1 : 0;
    ec->encounter_rate_percent = ClampI32(ec->encounter_rate_percent, 0, kEncounterRateSchemaMax);
}

int CalcRulesValidate(const CalcRules* rules)
{
    if (rules == nullptr || rules->version != CALC_RULES_VERSION)
    {
        return 0;
    }
    const int32_t zenny_schema_max = ZennySchemaMax();
    const CalcLevelRules* lv = &rules->levels;
    if (lv->max_level < kLevelSchemaMin || lv->max_level > kLevelSchemaMax ||
        lv->exp_ceiling < kExpCeilingSchemaMin || lv->exp_ceiling > kExpCeilingSchemaMax ||
        lv->stat_soft_cap < kStatCapSchemaMin || lv->stat_soft_cap > kStatCapSchemaMax ||
        lv->post_cap_efficiency_pct < kEfficiencySchemaMin ||
        lv->post_cap_efficiency_pct > kEfficiencySchemaMax ||
        lv->stat_hard_cap < lv->stat_soft_cap || lv->stat_hard_cap > kStatCapSchemaMax ||
        lv->hp_cap < kHpCapSchemaMin || lv->hp_cap > kStatCapSchemaMax ||
        lv->ap_cap < kApCapSchemaMin || lv->ap_cap > kStatCapSchemaMax ||
        lv->past_table_exp_base < 1U || lv->past_table_exp_base > kPastTableExpComponentSchemaMax ||
        lv->past_table_exp_step > kPastTableExpComponentSchemaMax)
    {
        return 0;
    }
    for (int i = 0; i < CALC_VALUE_COUNT; ++i)
    {
        const CalcScaleRule* rule = &rules->scaling[i];
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->base_percent < 0 ||
            rule->base_percent > kRulePercentSchemaMax ||
            rule->min_percent < kRuleMinPercentSchemaMin || rule->max_percent < rule->min_percent ||
            rule->max_percent > kRulePercentSchemaMax ||
            rule->source_soft_cap < kRuleSoftCapSchemaMin ||
            rule->source_soft_cap > kStatCapSchemaMax ||
            rule->post_cap_efficiency_pct < kEfficiencySchemaMin ||
            rule->post_cap_efficiency_pct > kEfficiencySchemaMax)
        {
            return 0;
        }
        for (int t = 0; t < CALC_SCALE_MAX_TERMS; ++t)
        {
            if (rule->terms[t].source >= static_cast<uint8_t>(CALC_SOURCE_COUNT) ||
                rule->terms[t].per_100_source < -kTermPer100SchemaLimit ||
                rule->terms[t].per_100_source > kTermPer100SchemaLimit)
            {
                return 0;
            }
        }
    }
    const CalcRegenRule* regen[2] = {&rules->regen.hp, &rules->regen.ap};
    for (const CalcRegenRule* rule : regen)
    {
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->interval_steps < 1 ||
            rule->interval_steps > kRegenIntervalSchemaMax || rule->rate_basis_points < 0 ||
            rule->rate_basis_points > kRegenRateBpSchemaMax || rule->min_flat < 0 ||
            rule->min_flat > kMinFlatSchemaMax)
        {
            return 0;
        }
    }
    const CalcChanceRules* chance = &rules->chance;
    if (chance->drop_pity_step < 0 || chance->drop_pity_step > kDropPityStepSchemaMax ||
        chance->drop_pity_max_misses < 0 ||
        chance->drop_pity_max_misses > kPityMaxMissesSchemaMax || chance->steal_pity_step < 0 ||
        chance->steal_pity_step > kStealPityStepSchemaMax || chance->steal_pity_max_misses < 0 ||
        chance->steal_pity_max_misses > kPityMaxMissesSchemaMax ||
        chance->learn_pity_shift_step < 0 ||
        chance->learn_pity_shift_step > kLearnShiftStepSchemaMax ||
        chance->learn_pity_max_shift < 0 || chance->learn_pity_max_shift > kBitShiftSchemaMax ||
        (chance->escape_double_chance != 0 && chance->escape_double_chance != 1))
    {
        return 0;
    }
    const CalcEconomyRules* ec = &rules->economy;
    if (ec->ap_cost_percent < 0 || ec->ap_cost_percent > kApCostPercentSchemaMax ||
        ec->dragon_ap_percent < 0 || ec->dragon_ap_percent > kApCostPercentSchemaMax ||
        ec->ap_cost_cap < 1 || ec->ap_cost_cap > kApCostCapSchemaMax ||
        ec->shop_buy_percent < kShopPercentSchemaMin ||
        ec->shop_buy_percent > kShopPercentSchemaMax ||
        ec->shop_sell_percent < kShopPercentSchemaMin ||
        ec->shop_sell_percent > kShopPercentSchemaMax ||
        ec->shop_min_price < kShopMinPriceSchemaMin || ec->shop_max_price < ec->shop_min_price ||
        ec->shop_max_price > zenny_schema_max ||
        (ec->enforce_no_arbitrage != 0 && ec->enforce_no_arbitrage != 1) ||
        ec->encounter_rate_percent < 0 || ec->encounter_rate_percent > kEncounterRateSchemaMax)
    {
        return 0;
    }
    return 1;
}

int32_t CalcScaleEffectiveSource(int32_t raw, const CalcScaleRule* rule)
{
    if (raw <= 0)
    {
        return 0;
    }
    const int32_t full = GameCanonicalPercentFull();
    if (rule == nullptr || rule->source_soft_cap <= 0 || raw <= rule->source_soft_cap ||
        rule->post_cap_efficiency_pct >= full)
    {
        return raw;
    }
    const int64_t excess = (int64_t)(raw - rule->source_soft_cap);
    const int64_t scaled =
        (int64_t)rule->source_soft_cap + excess * (int64_t)rule->post_cap_efficiency_pct / full;
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

int32_t CalcScalePercent(const CalcScaleRule* rule, const CalcSources* sources)
{
    const int32_t full = GameCanonicalPercentFull();
    if (rule == nullptr || rule->enabled == 0)
    {
        return full;
    }
    int64_t percent = rule->base_percent;
    if (sources != nullptr)
    {
        for (int i = 0; i < CALC_SCALE_MAX_TERMS; ++i)
        {
            const uint8_t source = rule->terms[i].source;
            if (source == static_cast<uint8_t>(CALC_SOURCE_NONE) ||
                source >= static_cast<uint8_t>(CALC_SOURCE_COUNT))
            {
                continue;
            }
            const int32_t effective = CalcScaleEffectiveSource(sources->value[source], rule);
            percent += (int64_t)effective * (int64_t)rule->terms[i].per_100_source / full;
        }
    }
    int64_t low = rule->min_percent > 0 ? rule->min_percent : kRuleMinPercentSchemaMin;
    int64_t high = rule->max_percent >= low ? rule->max_percent : low;
    if (percent < low)
    {
        percent = low;
    }
    if (percent > high)
    {
        percent = high;
    }
    return ClampI64ToI32(percent, 1, kRulePercentSchemaMax);
}

int32_t CalcPercent(int32_t value, int32_t percent)
{
    const int32_t full = GameCanonicalPercentFull();
    if (full <= 0)
    {
        return 0;
    }
    return ClampI64ToI32((int64_t)value * (int64_t)percent / full, INT_MIN, INT_MAX);
}

int32_t CalcApplyScaleRule(int32_t value, const CalcScaleRule* rule, const CalcSources* sources,
                           int32_t cap)
{
    if (value <= 0)
    {
        return value;
    }
    const int32_t full = GameCanonicalPercentFull();
    if (full <= 0)
    {
        return 0;
    }
    const int32_t percent = CalcScalePercent(rule, sources);
    int64_t scaled = (int64_t)value * (int64_t)percent / full;
    if (scaled < 1)
    {
        scaled = 1;
    }
    if (cap > 0 && scaled > cap)
    {
        scaled = cap;
    }
    return ClampI64ToI32(scaled, INT_MIN, INT_MAX);
}
