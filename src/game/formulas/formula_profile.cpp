// Implements the C ABI declared in formula_profile.h with C++ internals.
#include "formula_profile.h"

#include "formula_values.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <limits>

namespace
{

constexpr int32_t kPercentUnit = 100; // percent denominator and stat points per +100%
constexpr int32_t kFullEfficiencyPct = 100;
constexpr int32_t kZero = 0;
constexpr int32_t kNeutralPercent = 100;
constexpr int32_t kNeutralRuleMinPercent = 25;
constexpr int32_t kNeutralRuleMaxPercent = 40000;
constexpr int32_t kVanillaIntPer100 = 100;

/* Schema bounds for profile repair/validation. They protect ABI integer widths, not game balance.
 */
constexpr int32_t kLevelSchemaMin = 1;
constexpr int32_t kLevelSchemaMax = std::numeric_limits<uint8_t>::max(); // Character.level is u8
constexpr uint32_t kExpCeilingSchemaMin = 1U;
constexpr uint32_t kExpCeilingSchemaMax = 2'000'000'000U; // stay within hook's signed 32-bit API
constexpr uint32_t kExtendedExpComponentSchemaMax = 1'000'000'000U; // avoids u32 row-cost wrap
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

/* Deliberate formula-policy tuning. None of these are canonical game values; they are the named
 * rationale for what each preset chooses. */
constexpr uint32_t kExtendedExpBaseDefault = std::numeric_limits<uint16_t>::max(); // u16 row cap
constexpr uint32_t kExtendedExpStepTuning = 4096U; // cost added each level beyond the table

constexpr int32_t kBalancedIntSoftCap = 250; // taper starts at typical endgame INT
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

constexpr int32_t kBasisPointsOnePercent = SCALING_BASIS_POINTS / kPercentUnit;
constexpr int32_t kBasisPointsHalfPercent = kBasisPointsOnePercent / 2;
constexpr int32_t kBasisPointsTwoPercent = 2 * kBasisPointsOnePercent;
constexpr int32_t kBasisPointsFivePercent = 5 * kBasisPointsOnePercent;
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

constexpr int32_t kEconomyNeutralPercent = 100;
constexpr int32_t kShopMinPriceDefault = 1;

int32_t ClampI32(int32_t value, int32_t low, int32_t high)
{
    return std::clamp(value, low, high);
}

int32_t ClampI64ToI32(int64_t value, int32_t low, int32_t high)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, low, high));
}

void SetRule(MagicScaleRule* rule, int enabled, int32_t base_percent, ScalingStat stat1,
             int32_t per1, ScalingStat stat2, int32_t per2, int32_t min_percent,
             int32_t max_percent, int32_t soft_cap, int32_t post_cap_efficiency)
{
    *rule = MagicScaleRule{};
    rule->enabled = enabled;
    rule->base_percent = base_percent;
    rule->terms[0].stat = static_cast<uint8_t>(stat1);
    rule->terms[0].per_100_stat = per1;
    rule->terms[1].stat = static_cast<uint8_t>(stat2);
    rule->terms[1].per_100_stat = per2;
    rule->min_percent = min_percent;
    rule->max_percent = max_percent;
    rule->stat_soft_cap = soft_cap;
    rule->post_cap_efficiency_pct = post_cap_efficiency;
}

void SetFieldRegenRule(FieldRegenRule* rule, int enabled, int32_t interval_steps,
                       int32_t rate_basis_points, int32_t min_flat)
{
    rule->enabled = enabled;
    rule->interval_steps = interval_steps;
    rule->rate_basis_points = rate_basis_points;
    rule->min_flat = min_flat;
}

void SetVanillaMagicRule(MagicScaleRule* rule, int32_t stat_cap)
{
    SetRule(rule, 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE, kVanillaIntPer100,
            SCALING_STAT_NONE, kZero, kNeutralRuleMinPercent, kNeutralRuleMaxPercent, stat_cap,
            kFullEfficiencyPct);
}

void LoadRetail(FormulaProfile* p)
{
    *p = FormulaProfile{};
    p->version = FORMULA_PROFILE_VERSION;
    const int32_t hp_cap = FormulaLimitDefault(FORMULA_LIMIT_HP);
    const int32_t ap_cap = FormulaLimitDefault(FORMULA_LIMIT_AP);
    const int32_t stat_cap = FormulaLimitDefault(FORMULA_LIMIT_STAT);
    p->progression = ProgressionProfile{
        .max_level = FormulaLimitDefault(FORMULA_LIMIT_LEVEL),
        .exp_ceiling = static_cast<uint32_t>(FormulaLimitDefault(FORMULA_LIMIT_EXP)),
        .stat_soft_cap = stat_cap,
        .post_cap_efficiency_pct = kFullEfficiencyPct,
        .stat_hard_cap = stat_cap,
        .hp_cap = hp_cap,
        .ap_cap = ap_cap,
        .extended_exp_base = kExtendedExpBaseDefault,
        .extended_exp_step = kExtendedExpStepTuning,
    };

    const MagicScaleRule neutral = {.enabled = 1,
                                    .base_percent = kNeutralPercent,
                                    .terms = {{SCALING_STAT_NONE, kZero},
                                              {SCALING_STAT_NONE, kZero},
                                              {SCALING_STAT_NONE, kZero}},
                                    .min_percent = kNeutralRuleMinPercent,
                                    .max_percent = kNeutralRuleMaxPercent,
                                    .stat_soft_cap = stat_cap,
                                    .post_cap_efficiency_pct = kFullEfficiencyPct};
    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        p->magic[i] = neutral;
    }
    SetVanillaMagicRule(&p->magic[ABILITY_CAT_ATTACK], stat_cap);
    SetVanillaMagicRule(&p->magic[ABILITY_CAT_HEAL], stat_cap);
    SetVanillaMagicRule(&p->magic[ABILITY_CAT_DRAGON], stat_cap);

    p->field_regen.hp =
        FieldRegenRule{0, kBalancedHpRegenIntervalSteps, kBasisPointsOnePercent, kRegenMinFlat};
    p->field_regen.ap =
        FieldRegenRule{0, kBalancedApRegenIntervalSteps, kBasisPointsHalfPercent, kRegenMinFlat};
    p->rng = RngProfile{0, 0, 0, 0, 0, 0, 0};
    p->economy = EconomyProfile{
        .ap_cost_percent = kEconomyNeutralPercent,
        .dragon_ap_percent = kEconomyNeutralPercent,
        .ap_cost_cap = kApCostCapSchemaMax,
        .shop_buy_percent = kEconomyNeutralPercent,
        .shop_sell_percent = kEconomyNeutralPercent,
        .shop_min_price = kShopMinPriceDefault,
        .shop_max_price = FormulaLimitDefault(FORMULA_LIMIT_ZENNY),
        .enforce_no_arbitrage = 1,
        .encounter_rate_percent = kEconomyNeutralPercent,
    };
}

void LoadBalanced(FormulaProfile* p)
{
    LoadRetail(p);
    /* Keep vanilla linear INT until level-appropriate soft cap, then taper so late buffs do not
     * explode quadratically. Other families stay neutral until configured. */
    for (const AbilityCategory category :
         {ABILITY_CAT_ATTACK, ABILITY_CAT_HEAL, ABILITY_CAT_DRAGON})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
                kVanillaIntPer100, SCALING_STAT_NONE, kZero, kBalancedMinMagicPercent,
                kBalancedMaxMagicPercent, kBalancedIntSoftCap, kBalancedPostCapEfficiencyPct);
    }
    for (const AbilityCategory category : {ABILITY_CAT_STATUS, ABILITY_CAT_STAT_CHANGE})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_NONE, kZero,
                SCALING_STAT_NONE, kZero, kBalancedMinMagicPercent, kBalancedMaxControlPercent,
                FormulaLimitDefault(FORMULA_LIMIT_STAT), kFullEfficiencyPct);
    }

    /* HP recovers faster than AP: AP is the tactical resource, HP is attrition recovery. */
    SetFieldRegenRule(&p->field_regen.hp, 1, kBalancedHpRegenIntervalSteps, kBasisPointsOnePercent,
                      kRegenMinFlat);
    SetFieldRegenRule(&p->field_regen.ap, 1, kBalancedApRegenIntervalSteps, kBasisPointsHalfPercent,
                      kRegenMinFlat);
    p->rng = RngProfile{kBalancedDropPityStep,     kBalancedDropPityMaxMisses,
                        kBalancedStealPityStep,    kBalancedStealPityMaxMisses,
                        kLearnPityShiftStep,       kBalancedLearnPityMaxShift,
                        kEscapeDoubleChanceEnabled};
    p->economy.enforce_no_arbitrage = 1;
}

void LoadExtended(FormulaProfile* p)
{
    LoadBalanced(p);
    const int32_t neutral_cap = FormulaLimitDefault(FORMULA_LIMIT_STAT);
    p->progression.max_level = kExtendedMaxLevel;
    p->progression.exp_ceiling = kExtendedExpCeiling;
    p->progression.post_cap_efficiency_pct = kExtendedPostCapEfficiencyPct;
    p->progression.stat_hard_cap = kExtendedStatHardCap;
    p->progression.hp_cap = kExtendedStatHardCap;
    p->progression.ap_cap = kExtendedStatHardCap;

    for (const AbilityCategory category :
         {ABILITY_CAT_ATTACK, ABILITY_CAT_HEAL, ABILITY_CAT_DRAGON})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
                kVanillaIntPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
                kBalancedMaxMagicPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    }
    for (const AbilityCategory category : {ABILITY_CAT_STATUS, ABILITY_CAT_STAT_CHANGE})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
                kExtendedControlIntPer100, SCALING_STAT_LEVEL, kLevelPer100Five,
                kExtendedRuleMinPercent, kExtendedControlMaxPercent, kBalancedIntSoftCap,
                kExtendedPostCapIntEfficiencyPct);
    }
    SetRule(&p->magic[ABILITY_CAT_DRAIN_HP], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kExtendedDrainHpIntPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
            kExtendedDrainHpMaxPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_AP], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kDrainApIntPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
            kDrainApMaxPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_PERCENT_HP], 1, kNeutralPercent, SCALING_STAT_LEVEL,
            kLevelPer100Five, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
            kExtendedPercentHpMaxPercent, neutral_cap, kFullEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_INSTANT_DEATH], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kExtendedInstantDeathIntPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
            kExtendedInstantDeathMaxPercent, kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_BREATH], 1, kNeutralPercent, SCALING_STAT_LEVEL, kLevelPer100Five,
            SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent, kExtendedBreathMaxPercent,
            neutral_cap, kFullEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_HYBRID_PHYSICAL], 1, kNeutralPercent, SCALING_STAT_LEVEL,
            kHybridLevelPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent,
            kHybridMaxPercent, neutral_cap, kFullEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_REVIVE], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kReviveIntPer100, SCALING_STAT_NONE, kZero, kExtendedRuleMinPercent, kReviveMaxPercent,
            kBalancedIntSoftCap, kExtendedPostCapIntEfficiencyPct);

    SetFieldRegenRule(&p->field_regen.hp, 1, kExtendedHpRegenIntervalSteps, kBasisPointsTwoPercent,
                      kRegenMinFlat);
    SetFieldRegenRule(&p->field_regen.ap, 1, kExtendedApRegenIntervalSteps, kBasisPointsOnePercent,
                      kRegenMinFlat);
    p->rng = RngProfile{kExtendedDropPityStep,     kExtendedDropPityMaxMisses,
                        kExtendedStealPityStep,    kExtendedStealPityMaxMisses,
                        kLearnPityShiftStep,       kExtendedLearnPityMaxShift,
                        kEscapeDoubleChanceEnabled};
}

void LoadUnbounded(FormulaProfile* p)
{
    LoadExtended(p);
    const int32_t neutral_cap = FormulaLimitDefault(FORMULA_LIMIT_STAT);
    p->progression.max_level = kUnboundedMaxLevel;
    p->progression.exp_ceiling = kUnboundedExpCeiling;
    p->progression.post_cap_efficiency_pct = kUnboundedPostCapEfficiencyPct;
    p->progression.stat_hard_cap = kUnboundedStatHardCap;
    p->progression.hp_cap = kUnboundedHpCap;
    p->progression.ap_cap = kUnboundedApCap;

    for (const AbilityCategory category :
         {ABILITY_CAT_ATTACK, ABILITY_CAT_HEAL, ABILITY_CAT_DRAGON})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
                kVanillaIntPer100, SCALING_STAT_LEVEL, kLevelPer100Ten, kUnboundedMinPercent,
                kUnboundedAttackMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    }
    for (const AbilityCategory category : {ABILITY_CAT_STATUS, ABILITY_CAT_STAT_CHANGE})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
                kUnboundedControlIntPer100, SCALING_STAT_LEVEL, kLevelPer100Five,
                kUnboundedMinPercent, kUnboundedControlMaxPercent, neutral_cap,
                kUnboundedPostCapEfficiencyPct);
    }
    SetRule(&p->magic[ABILITY_CAT_DRAIN_HP], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kUnboundedDrainHpIntPer100, SCALING_STAT_LEVEL, kLevelPer100Five, kUnboundedMinPercent,
            kUnboundedDrainHpMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_DRAIN_AP], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kDrainApIntPer100, SCALING_STAT_LEVEL, kLevelPer100Five, kUnboundedMinPercent,
            kUnboundedDrainApMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_PERCENT_HP], 1, kNeutralPercent, SCALING_STAT_LEVEL,
            kLevelPer100Ten, SCALING_STAT_NONE, kZero, kUnboundedMinPercent,
            kUnboundedPercentHpMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_INSTANT_DEATH], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kUnboundedInstantDeathIntPer100, SCALING_STAT_LEVEL, kLevelPer100Five,
            kUnboundedMinPercent, kUnboundedInstantDeathMaxPercent, neutral_cap,
            kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_BREATH], 1, kNeutralPercent, SCALING_STAT_LEVEL, kLevelPer100Ten,
            SCALING_STAT_MAX_HP, kUnboundedMaxHpPer100, kUnboundedMinPercent,
            kUnboundedBreathMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_HYBRID_PHYSICAL], 1, kNeutralPercent, SCALING_STAT_AGILITY,
            kUnboundedAgilityPer100, SCALING_STAT_LEVEL, kHybridLevelPer100, kUnboundedMinPercent,
            kHybridMaxPercent, neutral_cap, kUnboundedPostCapEfficiencyPct);
    SetRule(&p->magic[ABILITY_CAT_REVIVE], 1, kNeutralPercent, SCALING_STAT_INTELLIGENCE,
            kReviveIntPer100, SCALING_STAT_NONE, kZero, kUnboundedMinPercent, kReviveMaxPercent,
            neutral_cap, kUnboundedPostCapEfficiencyPct);
    for (const AbilityCategory category : {ABILITY_CAT_CLEANSE, ABILITY_CAT_UTILITY})
    {
        SetRule(&p->magic[category], 1, kNeutralPercent, SCALING_STAT_NONE, kZero,
                SCALING_STAT_NONE, kZero, kControlNeutralMinPercent, kControlNeutralMaxPercent,
                neutral_cap, kFullEfficiencyPct);
    }

    SetFieldRegenRule(&p->field_regen.hp, 1, kUnboundedHpRegenIntervalSteps,
                      kBasisPointsFivePercent, kRegenMinFlat);
    SetFieldRegenRule(&p->field_regen.ap, 1, kUnboundedApRegenIntervalSteps, kBasisPointsTwoPercent,
                      kRegenMinFlat);
    p->rng = RngProfile{kUnboundedDropPityStep,    kUnboundedDropPityMaxMisses,
                        kUnboundedStealPityStep,   kUnboundedStealPityMaxMisses,
                        kLearnPityShiftStep,       kUnboundedLearnPityMaxShift,
                        kEscapeDoubleChanceEnabled};
}

} // namespace

void FormulaProfileLoadPreset(FormulaProfile* out, FormulaPreset preset)
{
    if (out == nullptr)
    {
        return;
    }
    switch (preset)
    {
    case FORMULA_PRESET_BALANCED:
        LoadBalanced(out);
        break;
    case FORMULA_PRESET_EXTENDED:
        LoadExtended(out);
        break;
    case FORMULA_PRESET_UNBOUNDED:
        LoadUnbounded(out);
        break;
    case FORMULA_PRESET_RETAIL:
    default:
        LoadRetail(out);
        break;
    }
    FormulaProfileNormalize(out);
}

const char* FormulaProfilePresetName(FormulaPreset preset)
{
    switch (preset)
    {
    case FORMULA_PRESET_RETAIL:
        return "retail";
    case FORMULA_PRESET_BALANCED:
        return "balanced";
    case FORMULA_PRESET_EXTENDED:
        return "extended";
    case FORMULA_PRESET_UNBOUNDED:
        return "unbounded";
    default:
        return "custom";
    }
}

const char* FormulaProfilePresetDescription(FormulaPreset preset)
{
    switch (preset)
    {
    case FORMULA_PRESET_RETAIL:
        return "Exact vanilla formulas, caps and progression.";
    case FORMULA_PRESET_BALANCED:
        return "Vanilla level cap with tapered late INT, smooth RNG pity, split HP/AP field regen "
               "and no shop arbitrage.";
    case FORMULA_PRESET_EXTENDED:
        return "Extended level cap, soft-capped post-vanilla growth, mild scaling for every magic "
               "family and stronger field recovery.";
    case FORMULA_PRESET_UNBOUNDED:
        return "Maximum representable level, diminishing returns past the soft caps, every magic "
               "family scales with its relevant stats and capped RNG pity.";
    default:
        return "Custom formula profile.";
    }
}

void FormulaProfileNormalize(FormulaProfile* profile)
{
    if (profile == nullptr)
    {
        return;
    }
    profile->version = FORMULA_PROFILE_VERSION;
    const int32_t zenny_schema_max = FormulaLimitDefault(FORMULA_LIMIT_ZENNY);
    ProgressionProfile* pr = &profile->progression;
    pr->max_level = ClampI32(pr->max_level, kLevelSchemaMin, kLevelSchemaMax);
    pr->exp_ceiling = static_cast<uint32_t>(ClampI64ToI32(
        (int64_t)pr->exp_ceiling, (int32_t)kExpCeilingSchemaMin, (int32_t)kExpCeilingSchemaMax));
    pr->stat_soft_cap = ClampI32(pr->stat_soft_cap, kStatCapSchemaMin, kStatCapSchemaMax);
    pr->post_cap_efficiency_pct =
        ClampI32(pr->post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
    pr->stat_hard_cap = ClampI32(pr->stat_hard_cap, pr->stat_soft_cap, kStatCapSchemaMax);
    pr->hp_cap = ClampI32(pr->hp_cap, kHpCapSchemaMin, kStatCapSchemaMax);
    pr->ap_cap = ClampI32(pr->ap_cap, kApCapSchemaMin, kStatCapSchemaMax);
    if (pr->extended_exp_base == 0U)
    {
        pr->extended_exp_base = kExtendedExpBaseDefault;
    }
    if (pr->extended_exp_base > kExtendedExpComponentSchemaMax)
    {
        pr->extended_exp_base = kExtendedExpComponentSchemaMax;
    }
    if (pr->extended_exp_step > kExtendedExpComponentSchemaMax)
    {
        pr->extended_exp_step = kExtendedExpComponentSchemaMax;
    }

    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        MagicScaleRule* rule = &profile->magic[i];
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->base_percent = ClampI32(rule->base_percent, 0, kRulePercentSchemaMax);
        for (int t = 0; t < SCALING_MAX_TERMS; ++t)
        {
            if (rule->terms[t].stat >= static_cast<uint8_t>(SCALING_STAT_COUNT))
            {
                rule->terms[t].stat = static_cast<uint8_t>(SCALING_STAT_NONE);
                rule->terms[t].per_100_stat = kZero;
            }
            rule->terms[t].per_100_stat = ClampI32(rule->terms[t].per_100_stat,
                                                   -kTermPer100SchemaLimit, kTermPer100SchemaLimit);
        }
        rule->min_percent =
            ClampI32(rule->min_percent, kRuleMinPercentSchemaMin, kRulePercentSchemaMax);
        rule->max_percent = ClampI32(rule->max_percent, rule->min_percent, kRulePercentSchemaMax);
        rule->stat_soft_cap =
            ClampI32(rule->stat_soft_cap, kRuleSoftCapSchemaMin, kStatCapSchemaMax);
        rule->post_cap_efficiency_pct =
            ClampI32(rule->post_cap_efficiency_pct, kEfficiencySchemaMin, kEfficiencySchemaMax);
    }

    FieldRegenRule* rules[2] = {&profile->field_regen.hp, &profile->field_regen.ap};
    for (FieldRegenRule* rule : rules)
    {
        rule->enabled = rule->enabled != 0 ? 1 : 0;
        rule->interval_steps = ClampI32(rule->interval_steps, 1, kRegenIntervalSchemaMax);
        rule->rate_basis_points = ClampI32(rule->rate_basis_points, 0, kRegenRateBpSchemaMax);
        rule->min_flat = ClampI32(rule->min_flat, 0, kMinFlatSchemaMax);
    }

    RngProfile* rng = &profile->rng;
    rng->drop_pity_step = ClampI32(rng->drop_pity_step, 0, kDropPityStepSchemaMax);
    rng->drop_pity_max_misses = ClampI32(rng->drop_pity_max_misses, 0, kPityMaxMissesSchemaMax);
    rng->steal_pity_step = ClampI32(rng->steal_pity_step, 0, kStealPityStepSchemaMax);
    rng->steal_pity_max_misses = ClampI32(rng->steal_pity_max_misses, 0, kPityMaxMissesSchemaMax);
    rng->learn_pity_shift_step = ClampI32(rng->learn_pity_shift_step, 0, kLearnShiftStepSchemaMax);
    rng->learn_pity_max_shift = ClampI32(rng->learn_pity_max_shift, 0, kBitShiftSchemaMax);
    rng->escape_double_chance = ClampI32(rng->escape_double_chance, 0, kEscapeDoubleSchemaMax);

    EconomyProfile* ec = &profile->economy;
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

int FormulaProfileValidate(const FormulaProfile* profile)
{
    if (profile == nullptr || profile->version != FORMULA_PROFILE_VERSION)
    {
        return 0;
    }
    const int32_t zenny_schema_max = FormulaLimitDefault(FORMULA_LIMIT_ZENNY);
    const ProgressionProfile* pr = &profile->progression;
    if (pr->max_level < kLevelSchemaMin || pr->max_level > kLevelSchemaMax ||
        pr->exp_ceiling < kExpCeilingSchemaMin || pr->exp_ceiling > kExpCeilingSchemaMax ||
        pr->stat_soft_cap < kStatCapSchemaMin || pr->stat_soft_cap > kStatCapSchemaMax ||
        pr->post_cap_efficiency_pct < kEfficiencySchemaMin ||
        pr->post_cap_efficiency_pct > kEfficiencySchemaMax ||
        pr->stat_hard_cap < pr->stat_soft_cap || pr->stat_hard_cap > kStatCapSchemaMax ||
        pr->hp_cap < kHpCapSchemaMin || pr->hp_cap > kStatCapSchemaMax ||
        pr->ap_cap < kApCapSchemaMin || pr->ap_cap > kStatCapSchemaMax ||
        pr->extended_exp_base < 1U || pr->extended_exp_base > kExtendedExpComponentSchemaMax ||
        pr->extended_exp_step > kExtendedExpComponentSchemaMax)
    {
        return 0;
    }
    for (int i = 0; i < ABILITY_CAT_COUNT; ++i)
    {
        const MagicScaleRule* rule = &profile->magic[i];
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->base_percent < 0 ||
            rule->base_percent > kRulePercentSchemaMax ||
            rule->min_percent < kRuleMinPercentSchemaMin || rule->max_percent < rule->min_percent ||
            rule->max_percent > kRulePercentSchemaMax ||
            rule->stat_soft_cap < kRuleSoftCapSchemaMin ||
            rule->stat_soft_cap > kStatCapSchemaMax ||
            rule->post_cap_efficiency_pct < kEfficiencySchemaMin ||
            rule->post_cap_efficiency_pct > kEfficiencySchemaMax)
        {
            return 0;
        }
        for (int t = 0; t < SCALING_MAX_TERMS; ++t)
        {
            if (rule->terms[t].stat >= static_cast<uint8_t>(SCALING_STAT_COUNT) ||
                rule->terms[t].per_100_stat < -kTermPer100SchemaLimit ||
                rule->terms[t].per_100_stat > kTermPer100SchemaLimit)
            {
                return 0;
            }
        }
    }
    const FieldRegenRule* regen[2] = {&profile->field_regen.hp, &profile->field_regen.ap};
    for (const FieldRegenRule* rule : regen)
    {
        if ((rule->enabled != 0 && rule->enabled != 1) || rule->interval_steps < 1 ||
            rule->interval_steps > kRegenIntervalSchemaMax || rule->rate_basis_points < 0 ||
            rule->rate_basis_points > kRegenRateBpSchemaMax || rule->min_flat < 0 ||
            rule->min_flat > kMinFlatSchemaMax)
        {
            return 0;
        }
    }
    const RngProfile* rng = &profile->rng;
    if (rng->drop_pity_step < 0 || rng->drop_pity_step > kDropPityStepSchemaMax ||
        rng->drop_pity_max_misses < 0 || rng->drop_pity_max_misses > kPityMaxMissesSchemaMax ||
        rng->steal_pity_step < 0 || rng->steal_pity_step > kStealPityStepSchemaMax ||
        rng->steal_pity_max_misses < 0 || rng->steal_pity_max_misses > kPityMaxMissesSchemaMax ||
        rng->learn_pity_shift_step < 0 || rng->learn_pity_shift_step > kLearnShiftStepSchemaMax ||
        rng->learn_pity_max_shift < 0 || rng->learn_pity_max_shift > kBitShiftSchemaMax ||
        (rng->escape_double_chance != 0 && rng->escape_double_chance != 1))
    {
        return 0;
    }
    const EconomyProfile* ec = &profile->economy;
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

int32_t MagicScaleEffectiveStat(int32_t stat, const MagicScaleRule* rule)
{
    if (stat <= 0)
    {
        return 0;
    }
    if (rule == nullptr || rule->stat_soft_cap <= 0 || stat <= rule->stat_soft_cap ||
        rule->post_cap_efficiency_pct >= kFullEfficiencyPct)
    {
        return stat;
    }
    const int64_t excess = (int64_t)(stat - rule->stat_soft_cap);
    const int64_t scaled = (int64_t)rule->stat_soft_cap +
                           excess * (int64_t)rule->post_cap_efficiency_pct / kPercentUnit;
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

int32_t MagicScalePercent(const MagicScaleRule* rule, const int32_t stats[SCALING_STAT_COUNT])
{
    if (rule == nullptr || rule->enabled == 0)
    {
        return kNeutralPercent;
    }
    int64_t percent = rule->base_percent;
    if (stats != nullptr)
    {
        for (int i = 0; i < SCALING_MAX_TERMS; ++i)
        {
            const uint8_t stat = rule->terms[i].stat;
            if (stat == static_cast<uint8_t>(SCALING_STAT_NONE) ||
                stat >= static_cast<uint8_t>(SCALING_STAT_COUNT))
            {
                continue;
            }
            const int32_t effective = MagicScaleEffectiveStat(stats[stat], rule);
            percent += (int64_t)effective * (int64_t)rule->terms[i].per_100_stat / kPercentUnit;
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

int32_t FormulaScalePercent(int32_t value, int32_t percent)
{
    return ClampI64ToI32((int64_t)value * (int64_t)percent / kPercentUnit, INT_MIN, INT_MAX);
}

int32_t MagicScaleApply(int32_t value, const MagicScaleRule* rule,
                        const int32_t stats[SCALING_STAT_COUNT], int32_t cap)
{
    if (value <= 0)
    {
        return value;
    }
    const int32_t percent = MagicScalePercent(rule, stats);
    int64_t scaled = (int64_t)value * (int64_t)percent / kPercentUnit;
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

void FieldRegenReset(FieldRegenState* state)
{
    if (state != nullptr)
    {
        *state = FieldRegenState{};
    }
}

namespace
{

void AdvanceRule(uint32_t* step_counter, const FieldRegenRule* rule, int32_t steps, int32_t current,
                 int32_t max_value, int32_t* out_ticks, int32_t* out_delta)
{
    *out_ticks = 0;
    *out_delta = 0;
    if (rule == nullptr || rule->enabled == 0 || rule->interval_steps <= 0 || steps <= 0 ||
        max_value <= 0 || current >= max_value)
    {
        return;
    }
    if (current < 0)
    {
        current = 0;
    }
    const uint64_t next = (uint64_t)*step_counter + (uint64_t)steps;
    const uint64_t ticks = next / (uint64_t)rule->interval_steps;
    *step_counter = (uint32_t)(next % (uint64_t)rule->interval_steps);
    if (ticks == 0U)
    {
        return;
    }
    int64_t per_tick = (int64_t)max_value * (int64_t)rule->rate_basis_points / SCALING_BASIS_POINTS;
    if (rule->min_flat > 0 && per_tick < (int64_t)rule->min_flat)
    {
        per_tick = rule->min_flat;
    }
    if (per_tick <= 0)
    {
        return;
    }
    int64_t total = per_tick * (int64_t)ticks;
    const int64_t room = (int64_t)max_value - current;
    if (total > room)
    {
        total = room;
    }
    *out_ticks = ClampI64ToI32((int64_t)ticks, 0, INT_MAX);
    *out_delta = ClampI64ToI32(total, 0, INT_MAX);
}

} // namespace

void FieldRegenAdvance(FieldRegenState* state, const FieldRegenConfig* config, int32_t steps,
                       int32_t current_hp, int32_t max_hp, int32_t current_ap, int32_t max_ap,
                       FieldRegenDelta* out)
{
    if (out == nullptr)
    {
        return;
    }
    *out = FieldRegenDelta{};
    if (state == nullptr || config == nullptr || steps <= 0)
    {
        return;
    }
    if (current_hp > 0)
    {
        AdvanceRule(&state->hp_steps, &config->hp, steps, current_hp, max_hp, &out->hp_ticks,
                    &out->hp_delta);
    }
    AdvanceRule(&state->ap_steps, &config->ap, steps, current_ap, max_ap, &out->ap_ticks,
                &out->ap_delta);
}

int32_t ChanceWithPity(int32_t base_chance, int32_t ceiling, int32_t misses, int32_t step,
                       int32_t max_misses)
{
    if (ceiling <= 0)
    {
        return 0;
    }
    base_chance = ClampI32(base_chance, 0, ceiling);
    if (max_misses <= 0 || misses <= 0)
    {
        return base_chance;
    }
    if (misses >= max_misses || step <= 0)
    {
        return misses >= max_misses ? ceiling : base_chance;
    }
    const int64_t adjusted = (int64_t)base_chance + (int64_t)misses * (int64_t)step;
    return ClampI64ToI32(adjusted, 0, ceiling);
}

int32_t LearnDenominatorWithPity(int32_t denominator, int32_t attempts, int32_t shift_step,
                                 int32_t max_shift)
{
    if (denominator <= 1)
    {
        return 1;
    }
    if (attempts <= 0 || shift_step <= 0 || max_shift <= 0)
    {
        return denominator;
    }
    int64_t shift = (int64_t)attempts * (int64_t)shift_step;
    if (shift > max_shift)
    {
        shift = max_shift;
    }
    if (shift >= kBitShiftSchemaMax)
    {
        return 1;
    }
    const int32_t shifted = denominator >> (int)shift;
    return shifted < 1 ? 1 : shifted;
}

int32_t EscapeChanceApply(int32_t base_escape, int32_t double_chance, int32_t ceiling)
{
    if (ceiling <= 0 || base_escape <= 0)
    {
        return 0;
    }
    int64_t value = ClampI32(base_escape, 0, ceiling);
    if (double_chance != 0)
    {
        value *= 2;
    }
    if (value > ceiling)
    {
        value = ceiling;
    }
    return (int32_t)value;
}

int32_t FormulaApCostApply(int32_t base_cost, int32_t cost_percent, int32_t cap)
{
    if (base_cost <= 0 || cost_percent <= 0)
    {
        return 0;
    }
    int64_t value = (int64_t)base_cost * (int64_t)cost_percent / kPercentUnit;
    if (value < 1)
    {
        value = 1;
    }
    if (cap > 0 && value > cap)
    {
        value = cap;
    }
    return ClampI64ToI32(value, 0, INT_MAX);
}

int32_t FormulaShopPriceApply(int32_t base_price, int32_t percent, int32_t min_price,
                              int32_t max_price)
{
    if (base_price <= 0)
    {
        return 0;
    }
    if (percent <= 0)
    {
        percent = 1;
    }
    int64_t value = (int64_t)base_price * (int64_t)percent / kPercentUnit;
    if (min_price > 0 && value < min_price)
    {
        value = min_price;
    }
    if (max_price > 0 && value > max_price)
    {
        value = max_price;
    }
    return ClampI64ToI32(value, 0, INT_MAX);
}

int32_t FormulaShopSellPriceApply(int32_t base_price, int32_t buy_percent, int32_t sell_percent,
                                  int32_t enforce_no_arbitrage, int32_t min_price,
                                  int32_t max_price)
{
    const int32_t sell = FormulaShopPriceApply(base_price, sell_percent, min_price, max_price);
    if (base_price <= 0 || enforce_no_arbitrage == 0)
    {
        return sell;
    }
    const int32_t buy = FormulaShopPriceApply(base_price, buy_percent, min_price, max_price);
    return sell > buy ? buy : sell;
}

int32_t FormulaEncounterThresholdApply(int32_t base_threshold, int32_t encounter_rate_percent)
{
    if (encounter_rate_percent <= 0)
    {
        return INT_MAX;
    }
    if (base_threshold <= 0 || encounter_rate_percent == kPercentUnit)
    {
        return base_threshold;
    }
    int64_t value = (int64_t)base_threshold * kPercentUnit / encounter_rate_percent;
    if (value < 1)
    {
        value = 1;
    }
    return ClampI64ToI32(value, 1, INT_MAX);
}

int32_t FormulaRewardScaleApply(int32_t value, int32_t multiplier, int32_t cap)
{
    if (value <= 0 || multiplier <= 1)
    {
        return ClampI32(value, 0, cap > 0 ? cap : INT_MAX);
    }
    int64_t scaled = (int64_t)value * (int64_t)multiplier;
    if (cap > 0 && scaled > cap)
    {
        scaled = cap;
    }
    return ClampI64ToI32(scaled, 0, INT_MAX);
}

int32_t ChanceScaleApply(int32_t base_chance, int32_t multiplier, int32_t cap)
{
    if (base_chance <= 0)
    {
        return 0;
    }
    int32_t value = base_chance;
    if (multiplier > 1)
    {
        const int64_t scaled = (int64_t)base_chance * (int64_t)multiplier;
        value = scaled > INT_MAX ? INT_MAX : (int32_t)scaled;
    }
    if (cap > 0 && value > cap)
    {
        value = cap;
    }
    return value;
}
