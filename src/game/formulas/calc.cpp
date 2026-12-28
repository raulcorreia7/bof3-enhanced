#include "calc.h"

#include "calc_detail.h"
#include "calc_rules.h"

#include <cstdint>

namespace
{

const CalcOps* ActiveOps(const CalcOps* ops)
{
    const CalcOps* active = ops != nullptr ? ops : CalcDefaultOps();
    return CalcOpsValid(active) ? active : nullptr;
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

constexpr CalcOps kDefaultOps = {
    .version = CALC_OPS_VERSION,
    .struct_size = sizeof(CalcOps),
    .context = nullptr,
    .level_calc = &DefaultLevelCalc,
};

} // namespace

const CalcOps* CalcDefaultOps(void)
{
    return &kDefaultOps;
}

int CalcOpsValid(const CalcOps* ops)
{
    return ops != nullptr && ops->version == CALC_OPS_VERSION &&
           ops->struct_size >= sizeof(CalcOps) && ops->level_calc != nullptr;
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
