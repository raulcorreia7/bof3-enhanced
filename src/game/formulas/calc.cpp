#include "calc.h"

#include "calc_detail.h"
#include "calc_rules.h"
#include "game_canonical.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <limits>

namespace
{

int32_t ClampI32(int32_t value, int32_t low, int32_t high)
{
    return std::clamp(value, low, high);
}

int32_t ClampI64ToI32(int64_t value, int32_t low, int32_t high)
{
    return static_cast<int32_t>(std::clamp<int64_t>(value, low, high));
}

const CalcOps* ActiveOps(const CalcOps* ops)
{
    const CalcOps* active = ops != nullptr ? ops : CalcDefaultOps();
    return CalcOpsValid(active) ? active : nullptr;
}

int64_t ComputeRegenAmount(const CalcRegenRule& rule, int32_t max_value, uint64_t ticks,
                           bool draining)
{
    const int64_t rate_mag =
        draining ? -(int64_t)rule.rate_basis_points : (int64_t)rule.rate_basis_points;
    int64_t per_tick = (int64_t)max_value * rate_mag / CALC_BASIS_POINTS;
    if (rule.min_flat > 0 && per_tick < (int64_t)rule.min_flat)
    {
        per_tick = rule.min_flat;
    }
    return per_tick > 0 ? per_tick * (int64_t)ticks : 0;
}

void AdvanceRegenRule(uint32_t* step_counter, const CalcRegenRule* rule, int32_t steps,
                      int32_t current, int32_t max_value, bool non_lethal, int32_t* out_ticks,
                      int32_t* out_delta)
{
    *out_ticks = 0;
    *out_delta = 0;
    if (rule == nullptr || rule->enabled == 0 || rule->interval_steps <= 0 || steps <= 0 ||
        max_value <= 0 || rule->rate_basis_points == 0)
    {
        return;
    }
    const bool draining = rule->rate_basis_points < 0;
    const int32_t floor_value = non_lethal ? 1 : 0;
    if ((!draining && current >= max_value) || (draining && current <= floor_value))
    {
        return;
    }
    current = std::max(current, 0);
    const uint64_t next = (uint64_t)*step_counter + (uint64_t)steps;
    const uint64_t ticks = next / (uint64_t)rule->interval_steps;
    *step_counter = (uint32_t)(next % (uint64_t)rule->interval_steps);
    if (ticks == 0U)
    {
        return;
    }
    const int64_t total = ComputeRegenAmount(*rule, max_value, ticks, draining);
    if (total <= 0)
    {
        return;
    }
    const int64_t room =
        draining ? ((int64_t)current - floor_value) : ((int64_t)max_value - current);
    const int32_t magnitude = ClampI64ToI32(std::min(total, room), 0, INT_MAX);
    *out_ticks = ClampI64ToI32((int64_t)ticks, 0, INT_MAX);
    *out_delta = draining ? -magnitude : magnitude;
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
    const int64_t adjusted = (int64_t)base_chance + ((int64_t)misses * (int64_t)step);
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
    const int64_t shift = std::min<int64_t>((int64_t)attempts * (int64_t)shift_step, max_shift);
    if (shift >= std::numeric_limits<int32_t>::digits - 1)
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
    value = std::min<int64_t>(value, ceiling);
    return (int32_t)value;
}

int32_t ApCostApply(int32_t base_cost, int32_t cost_percent, int32_t cap)
{
    const int32_t full = GameCanonicalPercentFull();
    if (base_cost <= 0 || cost_percent <= 0 || full <= 0)
    {
        return 0;
    }
    int64_t value = (int64_t)base_cost * (int64_t)cost_percent / full;
    value = std::max<int64_t>(value, 1);
    if (cap > 0 && value > cap)
    {
        value = cap;
    }
    return ClampI64ToI32(value, 0, INT_MAX);
}

int32_t ShopPriceApply(int32_t base_price, int32_t percent, int32_t min_price, int32_t max_price)
{
    const int32_t full = GameCanonicalPercentFull();
    if (base_price <= 0 || full <= 0)
    {
        return 0;
    }
    if (percent <= 0)
    {
        percent = 1;
    }
    int64_t value = (int64_t)base_price * (int64_t)percent / full;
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

int32_t ShopSellPriceApply(int32_t base_price, int32_t buy_percent, int32_t sell_percent,
                           int32_t enforce_no_arbitrage, int32_t min_price, int32_t max_price)
{
    const int32_t sell = ShopPriceApply(base_price, sell_percent, min_price, max_price);
    if (base_price <= 0 || enforce_no_arbitrage == 0)
    {
        return sell;
    }
    const int32_t buy = ShopPriceApply(base_price, buy_percent, min_price, max_price);
    return sell > buy ? buy : sell;
}

int32_t EncounterThresholdApply(int32_t base_threshold, int32_t encounter_rate_percent)
{
    const int32_t full = GameCanonicalPercentFull();
    if (encounter_rate_percent <= 0)
    {
        return INT_MAX;
    }
    if (base_threshold <= 0 || encounter_rate_percent == full)
    {
        return base_threshold;
    }
    int64_t value = (int64_t)base_threshold * full / encounter_rate_percent;
    value = std::max<int64_t>(value, 1);
    return ClampI64ToI32(value, 1, INT_MAX);
}

int32_t RewardScaleApply(int32_t value, int32_t multiplier, int32_t cap)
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

int32_t DefaultScaleValue(void* context, const CalcRules* rules, uint8_t value, int32_t base,
                          const CalcSources* sources, int32_t cap)
{
    (void)context;
    if (rules == nullptr || value >= CALC_VALUE_COUNT)
    {
        return base;
    }
    return CalcApplyScaleRule(base, &rules->scaling[value], sources, cap);
}

int32_t DefaultLevelCalc(void* context, const CalcRules* rules, const CalcLevelRequest* request,
                         CalcLevelResult* out)
{
    (void)context;
    if (out != nullptr)
    {
        *out = CalcLevelResult{};
    }
    if (rules == nullptr || request == nullptr || out == nullptr)
    {
        return 0;
    }
    switch (request->op)
    {
    case CALC_LEVEL_EXP_COST:
        out->exp = CalcDetailLevelUpExp(request->character, request->level, rules);
        break;
    case CALC_LEVEL_GAINS:
        CalcDetailLevelUpGains(request->character, request->level, rules, &out->gains);
        break;
    case CALC_LEVEL_TOTAL_EXP:
        out->exp = CalcDetailTotalExpForLevel(request->character, request->level, rules);
        break;
    case CALC_LEVEL_NEXT_EXP:
        out->exp = CalcDetailNextLevelExp(request->character, request->level, rules);
        break;
    case CALC_LEVEL_FOR_EXP:
        out->level = CalcDetailLevelForExp(request->character, request->exp, rules);
        break;
    case CALC_LEVEL_CAP_STAT:
        out->value = CalcDetailCapStat(rules, static_cast<CalcValue>(request->value), request->raw);
        break;
    default:
        return 0;
    }
    return 1;
}

void DefaultFieldRegen(void* context, const CalcRules* rules, CalcRegenState* state,
                       const CalcRegenInput* input, CalcRegenDelta* out)
{
    (void)context;
    if (out == nullptr)
    {
        return;
    }
    *out = CalcRegenDelta{};
    if (rules == nullptr || state == nullptr || input == nullptr || input->steps <= 0)
    {
        return;
    }
    if (input->current_hp > 0)
    {
        AdvanceRegenRule(&state->hp_steps, &rules->regen.hp, input->steps, input->current_hp,
                         input->max_hp, true, &out->hp_ticks, &out->hp_delta);
    }
    AdvanceRegenRule(&state->ap_steps, &rules->regen.ap, input->steps, input->current_ap,
                     input->max_ap, false, &out->ap_ticks, &out->ap_delta);
}

int32_t DefaultPityChance(const CalcRules* rules, const CalcChanceInput* input)
{
    int32_t step = input->step;
    int32_t max_misses = input->max_misses;
    if (rules != nullptr)
    {
        if (step <= 0)
        {
            step = rules->chance.drop_pity_step;
        }
        if (max_misses <= 0)
        {
            max_misses = rules->chance.drop_pity_max_misses;
        }
    }
    return ChanceWithPity(input->base, input->ceiling, input->misses, step, max_misses);
}

int32_t DefaultLearnChance(const CalcRules* rules, const CalcChanceInput* input)
{
    int32_t step = input->step;
    int32_t max_shift = input->max_shift;
    if (rules != nullptr)
    {
        if (step <= 0)
        {
            step = rules->chance.learn_pity_shift_step;
        }
        if (max_shift <= 0)
        {
            max_shift = rules->chance.learn_pity_max_shift;
        }
    }
    return LearnDenominatorWithPity(input->base, input->attempts, step, max_shift);
}

int32_t DefaultEscapeChance(const CalcRules* rules, const CalcChanceInput* input)
{
    int32_t double_chance = input->double_chance;
    if (double_chance == 0 && rules != nullptr)
    {
        double_chance = rules->chance.escape_double_chance;
    }
    return EscapeChanceApply(input->base, double_chance, input->ceiling);
}

int32_t DefaultChance(void* context, const CalcRules* rules, const CalcChanceInput* input)
{
    (void)context;
    if (input == nullptr)
    {
        return 0;
    }
    switch (input->kind)
    {
    case CALC_CHANCE_PITY:
        return DefaultPityChance(rules, input);
    case CALC_CHANCE_LEARN:
        return DefaultLearnChance(rules, input);
    case CALC_CHANCE_ESCAPE:
        return DefaultEscapeChance(rules, input);
    default:
        return 0;
    }
}

int32_t DefaultEconomy(void* context, const CalcRules* rules, const CalcEconomyRequest* request)
{
    (void)context;
    if (request == nullptr)
    {
        return 0;
    }
    switch (request->op)
    {
    case CALC_ECONOMY_AP_COST:
        return rules != nullptr ? ApCostApply(request->base, rules->economy.ap_cost_percent,
                                              rules->economy.ap_cost_cap)
                                : 0;
    case CALC_ECONOMY_DRAGON_AP_COST:
        return rules != nullptr ? ApCostApply(request->base, rules->economy.dragon_ap_percent,
                                              rules->economy.ap_cost_cap)
                                : 0;
    case CALC_ECONOMY_SHOP_BUY:
        return rules != nullptr
                   ? ShopPriceApply(request->base, rules->economy.shop_buy_percent,
                                    rules->economy.shop_min_price, rules->economy.shop_max_price)
                   : 0;
    case CALC_ECONOMY_SHOP_SELL:
        return rules != nullptr ? ShopSellPriceApply(request->base, rules->economy.shop_buy_percent,
                                                     rules->economy.shop_sell_percent,
                                                     rules->economy.enforce_no_arbitrage,
                                                     rules->economy.shop_min_price,
                                                     rules->economy.shop_max_price)
                                : 0;
    case CALC_ECONOMY_ENCOUNTER_STEPS:
        return rules != nullptr
                   ? EncounterThresholdApply(request->base, rules->economy.encounter_rate_percent)
                   : 0;
    case CALC_ECONOMY_SCALE_REWARD:
        return RewardScaleApply(request->base, request->extra, request->cap);
    case CALC_ECONOMY_SCALE_CHANCE:
        return ChanceScaleApply(request->base, request->extra, request->cap);
    default:
        return 0;
    }
}

constexpr CalcOps kDefaultOps = {
    .version = CALC_OPS_VERSION,
    .struct_size = sizeof(CalcOps),
    .context = nullptr,
    .scale_value = &DefaultScaleValue,
    .level_calc = &DefaultLevelCalc,
    .field_regen = &DefaultFieldRegen,
    .chance = &DefaultChance,
    .economy = &DefaultEconomy,
};

} // namespace

const CalcOps* CalcDefaultOps(void)
{
    return &kDefaultOps;
}

int CalcOpsValid(const CalcOps* ops)
{
    return ops != nullptr && ops->version == CALC_OPS_VERSION &&
           ops->struct_size >= sizeof(CalcOps) && ops->scale_value != nullptr &&
           ops->level_calc != nullptr && ops->field_regen != nullptr && ops->chance != nullptr &&
           ops->economy != nullptr;
}

int32_t CalcScaleValue(const CalcOps* ops, const CalcRules* rules, CalcValue value, int32_t base,
                       const CalcSources* sources, int32_t cap)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr || value < 0 || value >= CALC_VALUE_COUNT)
    {
        return base;
    }
    return active->scale_value(active->context, rules, static_cast<uint8_t>(value), base, sources,
                               cap);
}

uint32_t CalcLevelUpExp(const CalcOps* ops, const CalcRules* rules, int character, int target_level)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0U;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_EXP_COST;
    request.character = character;
    request.level = target_level;
    CalcLevelResult result{};
    if (!active->level_calc(active->context, rules, &request, &result))
    {
        return 0U;
    }
    return result.exp;
}

void CalcLevelUpGains(const CalcOps* ops, const CalcRules* rules, int character, int target_level,
                      CalcLevelGains* out)
{
    if (out == nullptr)
    {
        return;
    }
    *out = CalcLevelGains{};
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_GAINS;
    request.character = character;
    request.level = target_level;
    CalcLevelResult result{};
    if (active->level_calc(active->context, rules, &request, &result))
    {
        *out = result.gains;
    }
}

uint32_t CalcTotalExpForLevel(const CalcOps* ops, const CalcRules* rules, int character, int level)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0U;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_TOTAL_EXP;
    request.character = character;
    request.level = level;
    CalcLevelResult result{};
    if (!active->level_calc(active->context, rules, &request, &result))
    {
        return 0U;
    }
    return result.exp;
}

uint32_t CalcNextLevelExp(const CalcOps* ops, const CalcRules* rules, int character,
                          int current_level)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0U;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_NEXT_EXP;
    request.character = character;
    request.level = current_level;
    CalcLevelResult result{};
    if (!active->level_calc(active->context, rules, &request, &result))
    {
        return 0U;
    }
    return result.exp;
}

int CalcLevelForExp(const CalcOps* ops, const CalcRules* rules, int character, uint32_t exp)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 1;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_FOR_EXP;
    request.character = character;
    request.exp = exp;
    CalcLevelResult result{};
    if (!active->level_calc(active->context, rules, &request, &result))
    {
        return 1;
    }
    return result.level;
}

int32_t CalcCapStat(const CalcOps* ops, const CalcRules* rules, CalcValue stat, int32_t raw)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr || stat < 0 || stat >= CALC_VALUE_COUNT)
    {
        return raw;
    }
    CalcLevelRequest request{};
    request.op = CALC_LEVEL_CAP_STAT;
    request.value = static_cast<uint8_t>(stat);
    request.raw = raw;
    CalcLevelResult result{};
    if (!active->level_calc(active->context, rules, &request, &result))
    {
        return raw;
    }
    return result.value;
}

void CalcAdvanceFieldRegen(const CalcOps* ops, const CalcRules* rules, CalcRegenState* state,
                           const CalcRegenInput* input, CalcRegenDelta* out)
{
    if (out == nullptr)
    {
        return;
    }
    *out = CalcRegenDelta{};
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr || state == nullptr || input == nullptr)
    {
        return;
    }
    active->field_regen(active->context, rules, state, input, out);
}

int32_t CalcChance(const CalcOps* ops, const CalcRules* rules, const CalcChanceInput* input)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || input == nullptr)
    {
        return 0;
    }
    return active->chance(active->context, rules, input);
}

int32_t CalcApCost(const CalcOps* ops, const CalcRules* rules, int dragon, int32_t base)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0;
    }
    CalcEconomyRequest request{};
    request.op = dragon != 0 ? CALC_ECONOMY_DRAGON_AP_COST : CALC_ECONOMY_AP_COST;
    request.base = base;
    return active->economy(active->context, rules, &request);
}

int32_t CalcShopPrice(const CalcOps* ops, const CalcRules* rules, int sell, int32_t base)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0;
    }
    CalcEconomyRequest request{};
    request.op = sell != 0 ? CALC_ECONOMY_SHOP_SELL : CALC_ECONOMY_SHOP_BUY;
    request.base = base;
    return active->economy(active->context, rules, &request);
}

int32_t CalcEncounterSteps(const CalcOps* ops, const CalcRules* rules, int32_t base)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr || rules == nullptr)
    {
        return 0;
    }
    CalcEconomyRequest request{};
    request.op = CALC_ECONOMY_ENCOUNTER_STEPS;
    request.base = base;
    return active->economy(active->context, rules, &request);
}

int32_t CalcScaleReward(const CalcOps* ops, int32_t value, int32_t multiplier, int32_t cap)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr)
    {
        return 0;
    }
    CalcEconomyRequest request{};
    request.op = CALC_ECONOMY_SCALE_REWARD;
    request.base = value;
    request.extra = multiplier;
    request.cap = cap;
    return active->economy(active->context, nullptr, &request);
}

int32_t CalcScaleChance(const CalcOps* ops, int32_t base, int32_t multiplier, int32_t cap)
{
    const CalcOps* active = ActiveOps(ops);
    if (active == nullptr)
    {
        return 0;
    }
    CalcEconomyRequest request{};
    request.op = CALC_ECONOMY_SCALE_CHANCE;
    request.base = base;
    request.extra = multiplier;
    request.cap = cap;
    return active->economy(active->context, nullptr, &request);
}
