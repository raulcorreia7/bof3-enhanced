#include "calc_rules.h"

#include "game_canonical.h"
#include "game_limits.h"
#include "runtime/scaling_constants.h"
#include "runtime/scaling_math.h"
#include "runtime/scaling_system.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <limits>
#include <span>

namespace
{

/* Schema bounds protect ABI integer widths, not game balance. */
constexpr int32_t kFullEfficiencyPct = 100;
constexpr int32_t kZero = 0;
constexpr int32_t kLevelSchemaMin = 1;
constexpr int32_t kLevelSchemaMax = std::numeric_limits<uint8_t>::max(); // Character.level is u8
constexpr uint32_t kExpCeilingSchemaMin = 1U;
constexpr uint32_t kExpCeilingSchemaMax =
    static_cast<uint32_t>(runtime::detail::kSafeRewardCeiling); // stay within hook's s32 API
constexpr uint32_t kPastTableExpComponentSchemaMax = 1'000'000'000U; // avoids u32 row-cost wrap
constexpr int32_t kStatCapSchemaMin = 1;
constexpr int32_t kStatCapSchemaMax = std::numeric_limits<uint16_t>::max(); // stat fields are u16
constexpr int32_t kApCapSchemaMin = 0;
constexpr int32_t kHpCapSchemaMin = 1;
constexpr int32_t kEfficiencySchemaMin = 0;
constexpr int32_t kEfficiencySchemaMax = 100;
constexpr int32_t kRulePercentSchemaMax = 1'000'000; // 10,000x ceiling
constexpr int32_t kRuleMinPercentSchemaMin = 1;
constexpr int32_t kTermPer100SchemaLimit = 100'000; // +-100,000 percentage points per 100 stat
constexpr int32_t kRuleSoftCapSchemaMin = 0;
constexpr int32_t kRegenIntervalSchemaMax = 100000;
constexpr int32_t kRegenRateBpSchemaMax = 1'000'000; // up to 10,000% of max per tick
constexpr int32_t kMinFlatSchemaMax = std::numeric_limits<uint16_t>::max();
constexpr int32_t kPityMaxMissesSchemaMax = 1000;
constexpr int32_t kDropPityStepSchemaMax = std::numeric_limits<uint8_t>::max(); // roll is 0..255
constexpr int32_t kLearnShiftStepSchemaMax = 8;
constexpr int32_t kBitShiftSchemaMax = std::numeric_limits<int32_t>::digits - 1;
constexpr int32_t kEscapeDoubleSchemaMax = 1;
constexpr int32_t kApCostPercentSchemaMax = 10'000; // up to 10,000%
constexpr int32_t kApCostCapSchemaMax = std::numeric_limits<uint8_t>::max(); // cost field is u8
constexpr int32_t kShopPercentSchemaMin = 1;
constexpr int32_t kShopPercentSchemaMax = 100'000; // 1..100,000%
constexpr int32_t kShopMinPriceSchemaMin = 1;
constexpr int32_t kEncounterRateSchemaMax = 100'000; // 0..100,000%

/* Named tuning policy for the non-retail presets. These are deliberate rule choices, not
 * canonical game defaults; retail defaults come from game_canonical and game_limits. */
constexpr uint32_t kPastTableExpBaseDefault =
    std::numeric_limits<uint16_t>::max(); // u16 row cost cap
constexpr uint32_t kPastTableExpStepTuning = 4096U;

constexpr int32_t kNeutralRuleMinPercent = 25;
constexpr int32_t kNeutralRuleMaxPercent = 40000;
constexpr int32_t kControlNeutralMinPercent = 100;
constexpr int32_t kControlNeutralMaxPercent = 100;
constexpr int32_t kPlayerEdgeBasePercent = 110;
constexpr int32_t kBalancedIntSoftCap = 250;
constexpr int32_t kBalancedPostCapEfficiencyPct = 50;
constexpr int32_t kBalancedPhysicalPwrPer100 = 22;
constexpr int32_t kBalancedPhysicalAgiPer100 = 11;
constexpr int32_t kBalancedControlIntPer100 = 15;
constexpr int32_t kBalancedDrainHpIntPer100 = 25;
constexpr int32_t kBalancedDrainApIntPer100 = 15;
constexpr int32_t kBalancedInstantDeathIntPer100 = 15;
constexpr int32_t kBalancedBreathMaxHpPer100 = 5;
constexpr int32_t kBalancedReviveIntPer100 = 20;
constexpr int32_t kCritAgiSoftCap = 120;
constexpr int32_t kCritAgiPer100 = 15;
constexpr int32_t kSpeedAgiPer100 = 25;
constexpr int32_t kWalkSpeedMinPercent = runtime::detail::kFastRunSpeedMinPercent;
constexpr int32_t kWalkSpeedMaxPercent = runtime::detail::kFastRunSpeedMaxPercent;

constexpr int32_t kExtendedMaxLevel = 150;
constexpr uint32_t kExtendedExpCeiling = 25'000'000U;
constexpr int32_t kExtendedPostCapEfficiencyPct = 75;
constexpr int32_t kExtendedStatHardCap = 2999;
constexpr int32_t kExtendedPostCapIntEfficiencyPct = 60;
constexpr int32_t kExtendedPhysicalPwrPer100 = 25;
constexpr int32_t kExtendedPhysicalAgiPer100 = 12;
constexpr int32_t kExtendedControlIntPer100 = 25;
constexpr int32_t kExtendedDrainHpIntPer100 = 50;
constexpr int32_t kDrainApIntPer100 = 25;
constexpr int32_t kLevelPer100Five = 5;
constexpr int32_t kLevelPer100Ten = 10;
constexpr int32_t kExtendedInstantDeathIntPer100 = 25;
constexpr int32_t kHybridLevelPer100 = 5;
constexpr int32_t kReviveIntPer100 = 25;

constexpr int32_t kUnboundedMaxLevel = kLevelSchemaMax;
constexpr uint32_t kUnboundedExpCeiling = kExpCeilingSchemaMax;
constexpr int32_t kUnboundedPostCapEfficiencyPct = 50;
constexpr int32_t kUnboundedStatHardCap = runtime::detail::kBattleStatCap;
constexpr int32_t kUnboundedHpCap = runtime::detail::kEnemyHpCap;
constexpr int32_t kUnboundedApCap = runtime::detail::kEnemyApCap;
constexpr int32_t kUnboundedPhysicalPwrPer100 = 30;
constexpr int32_t kUnboundedPhysicalAgiPer100 = 15;
constexpr int32_t kUnboundedControlIntPer100 = 50;
constexpr int32_t kUnboundedDrainHpIntPer100 = 75;
constexpr int32_t kUnboundedInstantDeathIntPer100 = 30;
constexpr int32_t kUnboundedMaxHpPer100 = 10;
constexpr int32_t kUnboundedAgilityPer100 = 10;

constexpr int32_t kRegenMinFlat = 1;
constexpr int32_t kBalancedHpRegenIntervalSteps = 10;
constexpr int32_t kBalancedApRegenIntervalSteps = 20;
constexpr int32_t kExtendedHpRegenIntervalSteps = 8;
constexpr int32_t kExtendedApRegenIntervalSteps = 16;
constexpr int32_t kUnboundedHpRegenIntervalSteps = 5;
constexpr int32_t kUnboundedApRegenIntervalSteps = 10;

constexpr int32_t kBalancedDropPityStep = 4;
constexpr int32_t kBalancedDropPityMaxMisses = 12;
constexpr int32_t kLearnPityShiftStep = 1;
constexpr int32_t kBalancedLearnPityMaxShift = 4;
constexpr int32_t kExtendedDropPityStep = 6;
constexpr int32_t kExtendedDropPityMaxMisses = 10;
constexpr int32_t kExtendedLearnPityMaxShift = 6;
constexpr int32_t kUnboundedDropPityStep = 8;
constexpr int32_t kUnboundedDropPityMaxMisses = 8;
constexpr int32_t kUnboundedLearnPityMaxShift = 7;
constexpr int32_t kEscapeDoubleChanceEnabled = 1;

int32_t ClampI32(int32_t value, int32_t low, int32_t high)
{
    return std::clamp(value, low, high);
}

int32_t ZennySchemaMax()
{
    return static_cast<int32_t>(kExpCeilingSchemaMax);
}

int32_t ClampI64ToI32(int64_t value, int32_t low, int32_t high)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, low, high));
}

template <typename T> bool InRange(T value, T low, T high)
{
    return value >= low && value <= high;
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

void SetVanillaIntRule(CalcScaleRule* rule, int32_t vanilla, int32_t stat_cap)
{
    /* The retail engine's magic and heal formulas multiply by (Intelligence + 100) percent. */
    SetRule(rule, 1, vanilla, CALC_SOURCE_INTELLIGENCE, vanilla, CALC_SOURCE_NONE, kZero,
            kNeutralRuleMinPercent, kNeutralRuleMaxPercent, stat_cap, kFullEfficiencyPct);
}

void LoadRetailScaling(CalcRules* rules, int32_t full, int32_t stat_cap)
{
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
    for (CalcScaleRule& rule : rules->scaling)
    {
        rule = neutral;
    }
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_MAGIC_ATTACK], full, stat_cap);
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_HEAL], full, stat_cap);
    SetVanillaIntRule(&rules->scaling[CALC_VALUE_DRAGON], full, stat_cap);
}

void LoadRetailRules(CalcRules* rules, int32_t full, int32_t hp_cap, int32_t ap_cap,
                     int32_t stat_cap)
{
    rules->levels = CalcLevelRules{
        .max_level = std::min(GameLimitDefault(GAME_LIMIT_LEVEL),
                              GameCanonicalCountsGet()->growth_level_count),
        .exp_ceiling = static_cast<uint32_t>(GameLimitDefault(GAME_LIMIT_EXP)),
        .stat_soft_cap = stat_cap,
        .post_cap_efficiency_pct = full,
        .stat_hard_cap = stat_cap,
        .hp_cap = hp_cap,
        .ap_cap = ap_cap,
        .past_table_exp_base = kPastTableExpBaseDefault,
        .past_table_exp_step = kPastTableExpStepTuning,
        .scaling_curve = 0,
    };
    LoadRetailScaling(rules, full, stat_cap);
    rules->regen.hp = CalcRegenRule{0, 1, kZero, kZero};
    rules->regen.ap = CalcRegenRule{0, 1, kZero, kZero};
    rules->chance = CalcChanceRules{0, 0, 0, 0, 0};
    rules->economy = CalcEconomyRules{
        .ap_cost_percent = full,
        .dragon_ap_percent = full,
        .ap_cost_cap = kApCostCapSchemaMax,
        .shop_buy_percent = full,
        .shop_sell_percent = full / 2,
        .shop_min_price = kShopMinPriceSchemaMin,
        .shop_max_price = GameLimitDefault(GAME_LIMIT_ZENNY),
        .enforce_no_arbitrage = 1,
        .encounter_rate_percent = full,
    };
}

void LoadRetail(CalcRules* rules)
{
    *rules = CalcRules{};
    rules->version = CALC_RULES_VERSION;
    const int32_t full = GameCanonicalPercentFull();
    const int32_t hp_cap = GameLimitDefault(GAME_LIMIT_HP);
    const int32_t ap_cap = GameLimitDefault(GAME_LIMIT_AP);
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    LoadRetailRules(rules, full, hp_cap, ap_cap, stat_cap);
}

struct RuleDescriptor
{
    CalcValue target;
    int32_t base_percent;
    CalcSource source1;
    int32_t per1;
    CalcSource source2;
    int32_t per2;
    int32_t min_percent;
    int32_t max_percent;
    int32_t soft_cap; // 0 = use default_soft_cap
    int32_t post_cap_efficiency;
};

void ApplyRuleTable(CalcRules* rules, std::span<const RuleDescriptor> table,
                    int32_t default_soft_cap)
{
    for (const RuleDescriptor& desc : table)
    {
        SetRule(&rules->scaling[desc.target], 1, desc.base_percent, desc.source1, desc.per1,
                desc.source2, desc.per2, desc.min_percent, desc.max_percent,
                desc.soft_cap > 0 ? desc.soft_cap : default_soft_cap, desc.post_cap_efficiency);
    }
}

constexpr int32_t kUnboundedHpRegenPercent = 5;
constexpr int32_t kUnboundedApRegenPercent = 2;

constexpr auto kBalancedRules = std::to_array<RuleDescriptor>({
    {CALC_VALUE_MAGIC_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kPlayerEdgeBasePercent, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_HEAL, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_DRAGON, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_PHYSICAL_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_POWER,
     kBalancedPhysicalPwrPer100, CALC_SOURCE_AGILITY, kBalancedPhysicalAgiPer100,
     kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_HYBRID_PHYSICAL, kPlayerEdgeBasePercent, CALC_SOURCE_POWER,
     kBalancedPhysicalPwrPer100, CALC_SOURCE_AGILITY, kBalancedPhysicalAgiPer100,
     kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_STATUS, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kBalancedControlIntPer100,
     CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin, kRulePercentSchemaMax,
     kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_STAT_CHANGE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kBalancedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_DRAIN_HP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kBalancedDrainHpIntPer100, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_DRAIN_AP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kBalancedDrainApIntPer100, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_PERCENT_HP, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Five,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kFullEfficiencyPct},
    {CALC_VALUE_INSTANT_DEATH, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kBalancedInstantDeathIntPer100, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_BREATH, kPlayerEdgeBasePercent, CALC_SOURCE_MAX_HP, kBalancedBreathMaxHpPer100,
     CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_REVIVE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kBalancedReviveIntPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_CLEANSE, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
    {CALC_VALUE_UTILITY, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
    {CALC_VALUE_CRIT_CHANCE, kPlayerEdgeBasePercent, CALC_SOURCE_AGILITY, kCritAgiPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kCritAgiSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_REPRISAL, kPlayerEdgeBasePercent, CALC_SOURCE_AGILITY, kCritAgiPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kCritAgiSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_SPEED, kPlayerEdgeBasePercent, CALC_SOURCE_AGILITY, kSpeedAgiPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kCritAgiSoftCap,
     kBalancedPostCapEfficiencyPct},
    {CALC_VALUE_WALK_SPEED, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kWalkSpeedMinPercent, kWalkSpeedMaxPercent, 0, kFullEfficiencyPct},
});

constexpr auto kExtendedRules = std::to_array<RuleDescriptor>({
    {CALC_VALUE_MAGIC_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kPlayerEdgeBasePercent, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_HEAL, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_DRAGON, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_STATUS, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kExtendedControlIntPer100,
     CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin, kRulePercentSchemaMax,
     kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_STAT_CHANGE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kExtendedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_PHYSICAL_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_POWER,
     kExtendedPhysicalPwrPer100, CALC_SOURCE_AGILITY, kExtendedPhysicalAgiPer100,
     kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_DRAIN_HP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kExtendedDrainHpIntPer100, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_DRAIN_AP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kDrainApIntPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_PERCENT_HP, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Five,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kFullEfficiencyPct},
    {CALC_VALUE_INSTANT_DEATH, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kExtendedInstantDeathIntPer100, CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_BREATH, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Five,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kFullEfficiencyPct},
    {CALC_VALUE_HYBRID_PHYSICAL, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kHybridLevelPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kFullEfficiencyPct},
    {CALC_VALUE_REVIVE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kReviveIntPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, kBalancedIntSoftCap,
     kExtendedPostCapIntEfficiencyPct},
    {CALC_VALUE_CLEANSE, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
    {CALC_VALUE_UTILITY, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
});

constexpr auto kUnboundedRules = std::to_array<RuleDescriptor>({
    {CALC_VALUE_MAGIC_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Ten, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_HEAL, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_LEVEL, kLevelPer100Ten, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_DRAGON, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kPlayerEdgeBasePercent,
     CALC_SOURCE_LEVEL, kLevelPer100Ten, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_STATUS, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kUnboundedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_STAT_CHANGE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kUnboundedControlIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_DRAIN_HP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kUnboundedDrainHpIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_DRAIN_AP, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kDrainApIntPer100,
     CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_PHYSICAL_ATTACK, kPlayerEdgeBasePercent, CALC_SOURCE_POWER,
     kUnboundedPhysicalPwrPer100, CALC_SOURCE_AGILITY, kUnboundedPhysicalAgiPer100,
     kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_PERCENT_HP, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Ten,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_INSTANT_DEATH, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE,
     kUnboundedInstantDeathIntPer100, CALC_SOURCE_LEVEL, kLevelPer100Five, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_BREATH, kPlayerEdgeBasePercent, CALC_SOURCE_LEVEL, kLevelPer100Ten,
     CALC_SOURCE_MAX_HP, kUnboundedMaxHpPer100, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_HYBRID_PHYSICAL, kPlayerEdgeBasePercent, CALC_SOURCE_AGILITY,
     kUnboundedAgilityPer100, CALC_SOURCE_LEVEL, kHybridLevelPer100, kRuleMinPercentSchemaMin,
     kRulePercentSchemaMax, 0, kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_REVIVE, kPlayerEdgeBasePercent, CALC_SOURCE_INTELLIGENCE, kReviveIntPer100,
     CALC_SOURCE_NONE, kZero, kRuleMinPercentSchemaMin, kRulePercentSchemaMax, 0,
     kUnboundedPostCapEfficiencyPct},
    {CALC_VALUE_CLEANSE, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
    {CALC_VALUE_UTILITY, kFullEfficiencyPct, CALC_SOURCE_NONE, kZero, CALC_SOURCE_NONE, kZero,
     kControlNeutralMinPercent, kControlNeutralMaxPercent, 0, kFullEfficiencyPct},
});

void LoadBalanced(CalcRules* rules)
{
    LoadRetail(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t stat_cap = GameLimitDefault(GAME_LIMIT_STAT);
    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    const int32_t bp_half_percent = bp_one_percent / 2;

    ApplyRuleTable(rules, kBalancedRules, stat_cap);

    SetRegenRule(&rules->regen.hp, 1, kBalancedHpRegenIntervalSteps, bp_one_percent, kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kBalancedApRegenIntervalSteps, bp_half_percent,
                 kRegenMinFlat);
    rules->chance =
        CalcChanceRules{kBalancedDropPityStep, kBalancedDropPityMaxMisses, kLearnPityShiftStep,
                        kBalancedLearnPityMaxShift, kEscapeDoubleChanceEnabled};
    rules->economy.enforce_no_arbitrage = 1;
}

void LoadExtended(CalcRules* rules)
{
    LoadBalanced(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t neutral_cap = GameLimitDefault(GAME_LIMIT_STAT);
    rules->levels.max_level = kExtendedMaxLevel;
    rules->levels.exp_ceiling = kExtendedExpCeiling;
    rules->levels.post_cap_efficiency_pct = kExtendedPostCapEfficiencyPct;
    rules->levels.stat_hard_cap = kExtendedStatHardCap;
    rules->levels.hp_cap = kExtendedStatHardCap;
    rules->levels.ap_cap = kExtendedStatHardCap;

    ApplyRuleTable(rules, kExtendedRules, neutral_cap);

    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    SetRegenRule(&rules->regen.hp, 1, kExtendedHpRegenIntervalSteps, 2 * bp_one_percent,
                 kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kExtendedApRegenIntervalSteps, bp_one_percent, kRegenMinFlat);
    rules->chance =
        CalcChanceRules{kExtendedDropPityStep, kExtendedDropPityMaxMisses, kLearnPityShiftStep,
                        kExtendedLearnPityMaxShift, kEscapeDoubleChanceEnabled};
}

void LoadUnbounded(CalcRules* rules)
{
    LoadExtended(rules);
    const int32_t full = GameCanonicalPercentFull();
    const int32_t neutral_cap = GameLimitDefault(GAME_LIMIT_STAT);
    rules->levels.max_level = kUnboundedMaxLevel;
    rules->levels.exp_ceiling = kUnboundedExpCeiling;
    rules->levels.post_cap_efficiency_pct = kUnboundedPostCapEfficiencyPct;
    rules->levels.stat_hard_cap = kUnboundedStatHardCap;
    rules->levels.hp_cap = kUnboundedHpCap;
    rules->levels.ap_cap = kUnboundedApCap;

    ApplyRuleTable(rules, kUnboundedRules, neutral_cap);

    const int32_t bp_one_percent = CALC_BASIS_POINTS / full;
    SetRegenRule(&rules->regen.hp, 1, kUnboundedHpRegenIntervalSteps,
                 kUnboundedHpRegenPercent * bp_one_percent, kRegenMinFlat);
    SetRegenRule(&rules->regen.ap, 1, kUnboundedApRegenIntervalSteps,
                 kUnboundedApRegenPercent * bp_one_percent, kRegenMinFlat);
    rules->chance =
        CalcChanceRules{kUnboundedDropPityStep, kUnboundedDropPityMaxMisses, kLearnPityShiftStep,
                        kUnboundedLearnPityMaxShift, kEscapeDoubleChanceEnabled};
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
        return "Vanilla level cap with soft-capped scaling across all combat categories (+10% "
               "player edge), smooth RNG pity, split HP/AP field regen and no shop arbitrage.";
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

namespace
{

void NormalizeLevels(CalcLevelRules* lv)
{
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
    lv->past_table_exp_base = std::min(lv->past_table_exp_base, kPastTableExpComponentSchemaMax);
    lv->past_table_exp_step = std::min(lv->past_table_exp_step, kPastTableExpComponentSchemaMax);
    lv->scaling_curve = ClampI32(lv->scaling_curve, 0, runtime::detail::kMaxScaleCurve);
}

void NormalizeScalingRule(CalcScaleRule* rule)
{
    rule->enabled = rule->enabled != 0 ? 1 : 0;
    rule->base_percent = ClampI32(rule->base_percent, 0, kRulePercentSchemaMax);
    for (CalcScaleTerm& term : rule->terms)
    {
        if (term.source >= static_cast<uint8_t>(CALC_SOURCE_COUNT))
        {
            term.source = static_cast<uint8_t>(CALC_SOURCE_NONE);
            term.per_100_source = kZero;
        }
        term.per_100_source =
            ClampI32(term.per_100_source, -kTermPer100SchemaLimit, kTermPer100SchemaLimit);
    }
    rule->min_percent =
        ClampI32(rule->min_percent, kRuleMinPercentSchemaMin, kRulePercentSchemaMax);
    rule->max_percent = ClampI32(rule->max_percent, rule->min_percent, kRulePercentSchemaMax);
    rule->source_soft_cap =
        ClampI32(rule->source_soft_cap, kRuleSoftCapSchemaMin, kStatCapSchemaMax);
    rule->post_cap_efficiency_pct =
        ClampI32(rule->post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
}

void NormalizeScaling(CalcRules* rules)
{
    for (CalcScaleRule& rule : rules->scaling)
    {
        NormalizeScalingRule(&rule);
    }
}

void NormalizeRegen(CalcRegenRules* regen)
{
    CalcRegenRule* rules[2] = {&regen->hp, &regen->ap};
    for (CalcRegenRule* rule : rules)
    {
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->interval_steps = ClampI32(rule->interval_steps, 1, kRegenIntervalSchemaMax);
        rule->rate_basis_points =
            ClampI32(rule->rate_basis_points, -kRegenRateBpSchemaMax, kRegenRateBpSchemaMax);
        rule->min_flat = ClampI32(rule->min_flat, 0, kMinFlatSchemaMax);
    }
}

void NormalizeChance(CalcChanceRules* chance)
{
    chance->drop_pity_step = ClampI32(chance->drop_pity_step, 0, kDropPityStepSchemaMax);
    chance->drop_pity_max_misses =
        ClampI32(chance->drop_pity_max_misses, 0, kPityMaxMissesSchemaMax);
    chance->learn_pity_shift_step =
        ClampI32(chance->learn_pity_shift_step, 0, kLearnShiftStepSchemaMax);
    chance->learn_pity_max_shift = ClampI32(chance->learn_pity_max_shift, 0, kBitShiftSchemaMax);
    chance->escape_double_chance =
        ClampI32(chance->escape_double_chance, 0, kEscapeDoubleSchemaMax);
}

void NormalizeEconomy(CalcEconomyRules* ec, int32_t zenny_schema_max)
{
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

} // namespace

void CalcRulesNormalize(CalcRules* rules)
{
    if (rules == nullptr)
    {
        return;
    }
    rules->version = CALC_RULES_VERSION;
    const int32_t zenny_schema_max = ZennySchemaMax();
    NormalizeLevels(&rules->levels);
    NormalizeScaling(rules);
    NormalizeRegen(&rules->regen);
    NormalizeChance(&rules->chance);
    NormalizeEconomy(&rules->economy, zenny_schema_max);
}

namespace
{

bool ValidEnumFlag(int32_t value)
{
    return value == 0 || value == 1;
}

bool ValidLevels(const CalcLevelRules& lv)
{
    return InRange(lv.max_level, kLevelSchemaMin, kLevelSchemaMax) &&
           InRange(lv.exp_ceiling, kExpCeilingSchemaMin, kExpCeilingSchemaMax) &&
           InRange(lv.stat_soft_cap, kStatCapSchemaMin, kStatCapSchemaMax) &&
           InRange(lv.post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax) &&
           lv.stat_hard_cap >= lv.stat_soft_cap &&
           InRange(lv.stat_hard_cap, kStatCapSchemaMin, kStatCapSchemaMax) &&
           InRange(lv.hp_cap, kHpCapSchemaMin, kStatCapSchemaMax) &&
           InRange(lv.ap_cap, kApCapSchemaMin, kStatCapSchemaMax) && lv.past_table_exp_base >= 1U &&
           lv.past_table_exp_base <= kPastTableExpComponentSchemaMax &&
           lv.past_table_exp_step <= kPastTableExpComponentSchemaMax &&
           InRange(lv.scaling_curve, 0, runtime::detail::kMaxScaleCurve);
}

bool ValidScaleTerm(const CalcScaleTerm& term)
{
    return term.source < static_cast<uint8_t>(CALC_SOURCE_COUNT) &&
           InRange(term.per_100_source, -kTermPer100SchemaLimit, kTermPer100SchemaLimit);
}

bool ValidScaleRule(const CalcScaleRule& rule)
{
    const bool fields_valid =
        ValidEnumFlag(rule.enabled) && InRange(rule.base_percent, 0, kRulePercentSchemaMax) &&
        InRange(rule.min_percent, kRuleMinPercentSchemaMin, kRulePercentSchemaMax) &&
        InRange(rule.max_percent, rule.min_percent, kRulePercentSchemaMax) &&
        InRange(rule.source_soft_cap, kRuleSoftCapSchemaMin, kStatCapSchemaMax) &&
        InRange(rule.post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
    return fields_valid && std::ranges::all_of(rule.terms, ValidScaleTerm);
}

bool ValidRegenRule(const CalcRegenRule& rule)
{
    return ValidEnumFlag(rule.enabled) &&
           InRange(rule.interval_steps, 1, kRegenIntervalSchemaMax) &&
           InRange(rule.rate_basis_points, -kRegenRateBpSchemaMax, kRegenRateBpSchemaMax) &&
           InRange(rule.min_flat, 0, kMinFlatSchemaMax);
}

bool ValidRegen(const CalcRegenRules& regen)
{
    return ValidRegenRule(regen.hp) && ValidRegenRule(regen.ap);
}

bool ValidChance(const CalcChanceRules& chance)
{
    return InRange(chance.drop_pity_step, 0, kDropPityStepSchemaMax) &&
           InRange(chance.drop_pity_max_misses, 0, kPityMaxMissesSchemaMax) &&
           InRange(chance.learn_pity_shift_step, 0, kLearnShiftStepSchemaMax) &&
           InRange(chance.learn_pity_max_shift, 0, kBitShiftSchemaMax) &&
           ValidEnumFlag(chance.escape_double_chance);
}

bool ValidEconomy(const CalcEconomyRules& ec, int32_t zenny_schema_max)
{
    return InRange(ec.ap_cost_percent, 0, kApCostPercentSchemaMax) &&
           InRange(ec.dragon_ap_percent, 0, kApCostPercentSchemaMax) &&
           InRange(ec.ap_cost_cap, 1, kApCostCapSchemaMax) &&
           InRange(ec.shop_buy_percent, kShopPercentSchemaMin, kShopPercentSchemaMax) &&
           InRange(ec.shop_sell_percent, kShopPercentSchemaMin, kShopPercentSchemaMax) &&
           ec.shop_min_price >= kShopMinPriceSchemaMin && ec.shop_max_price >= ec.shop_min_price &&
           ec.shop_max_price <= zenny_schema_max && ValidEnumFlag(ec.enforce_no_arbitrage) &&
           InRange(ec.encounter_rate_percent, 0, kEncounterRateSchemaMax);
}

} // namespace

int CalcRulesValidate(const CalcRules* rules)
{
    if (rules == nullptr || rules->version != CALC_RULES_VERSION || !ValidLevels(rules->levels) ||
        !ValidRegen(rules->regen) || !ValidChance(rules->chance) ||
        !ValidEconomy(rules->economy, ZennySchemaMax()))
    {
        return 0;
    }
    for (const CalcScaleRule& rule : rules->scaling)
    {
        if (!ValidScaleRule(rule))
        {
            return 0;
        }
    }
    return 1;
}

int32_t CalcScaleEffectiveSource(int32_t raw, const CalcScaleRule* rule)
{
    const int32_t full = GameCanonicalPercentFull();
    const int64_t scaled = rule == nullptr
                               ? std::max<int64_t>(raw, 0)
                               : runtime::detail::SoftCap(raw, rule->source_soft_cap,
                                                          rule->post_cap_efficiency_pct, full);
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

namespace
{

int64_t RuleTermPercent(const CalcScaleTerm& term, const CalcSources* sources,
                        const CalcScaleRule& rule, int32_t full)
{
    const uint8_t source = term.source;
    if (source == static_cast<uint8_t>(CALC_SOURCE_NONE) ||
        source >= static_cast<uint8_t>(CALC_SOURCE_COUNT) || full <= 0)
    {
        return 0;
    }
    const int32_t effective = CalcScaleEffectiveSource(sources->value[source], &rule);
    return (static_cast<int64_t>(effective) * static_cast<int64_t>(term.per_100_source)) / full;
}

int64_t AddSaturatingI64(int64_t value, int64_t delta)
{
    if (delta > 0 && value > std::numeric_limits<int64_t>::max() - delta)
    {
        return std::numeric_limits<int64_t>::max();
    }
    if (delta < 0 && value < std::numeric_limits<int64_t>::min() - delta)
    {
        return std::numeric_limits<int64_t>::min();
    }
    return value + delta;
}

} // namespace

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
        for (const CalcScaleTerm& term : rule->terms)
        {
            percent = AddSaturatingI64(percent, RuleTermPercent(term, sources, *rule, full));
        }
    }
    const int64_t low = rule->min_percent > 0 ? rule->min_percent : kRuleMinPercentSchemaMin;
    const int64_t high = rule->max_percent >= low ? rule->max_percent : low;
    percent = std::clamp(percent, low, high);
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
    int64_t scaled = ((int64_t)value * (int64_t)percent) / full;
    scaled = std::max<int64_t>(scaled, 1);
    if (cap > 0)
    {
        scaled = std::min<int64_t>(scaled, cap);
    }
    return ClampI64ToI32(scaled, INT_MIN, INT_MAX);
}
