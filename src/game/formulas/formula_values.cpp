#include "formula_values.h"

#include "formula_canonical.h"

#include <limits>

namespace
{
/* Decomp config/hooks.toml publishes these cap defaults; the hooks ABI only exposes their
 * names/keys. Keep the single C++ copy here and let all formula code ask for them by meaning
 * rather than repeating literal game limits. Level and stack are read from decomp headers. */
constexpr int32_t kHookCapHpDefault = 999; // cap.hp, vanilla HOOK_LIMIT_HP
constexpr int32_t kHookCapApDefault = 999; // cap.ap, vanilla HOOK_LIMIT_AP
constexpr int32_t kHookCapStatDefault = 999; // cap.stat, vanilla HOOK_LIMIT_STAT
constexpr int32_t kHookCapDamageDefault = 9999; // cap.damage, vanilla BATTLE_DAMAGE_CAP
constexpr int32_t kHookCapZennyDefault = 9999999; // cap.zenny, seven-digit wallet cap
constexpr int32_t kHookCapExpDefault = 9999999; // cap.exp, seven-digit EXP cap

constexpr const char* kLimitKeys[FORMULA_LIMIT_COUNT] = {
    "hp", "ap", "stat", "level", "damage", "zenny", "exp", "stack",
};
}

const char* FormulaLimitKey(FormulaLimit limit)
{
    if (limit < FORMULA_LIMIT_HP || limit >= FORMULA_LIMIT_COUNT)
    {
        return nullptr;
    }
    return kLimitKeys[limit];
}

int32_t FormulaLimitDefault(FormulaLimit limit)
{
    const FormulaCanonicalCounts* counts = FormulaCanonicalCountsGet();
    switch (limit)
    {
    case FORMULA_LIMIT_HP:
        return kHookCapHpDefault;
    case FORMULA_LIMIT_AP:
        return kHookCapApDefault;
    case FORMULA_LIMIT_STAT:
        return kHookCapStatDefault;
    case FORMULA_LIMIT_LEVEL:
        return counts->growth_level_count;
    case FORMULA_LIMIT_DAMAGE:
        return kHookCapDamageDefault;
    case FORMULA_LIMIT_ZENNY:
        return kHookCapZennyDefault;
    case FORMULA_LIMIT_EXP:
        return kHookCapExpDefault;
    case FORMULA_LIMIT_STACK:
        return counts->item_stack_max;
    default:
        return 0;
    }
}

int32_t FormulaLimitHook(FormulaLimit limit)
{
    const char* key = FormulaLimitKey(limit);
    if (key == nullptr)
    {
        return 0;
    }
    const int64_t value = FormulaCanonicalHookCap(key, FormulaLimitDefault(limit));
    if (value <= 0)
    {
        return 0;
    }
    if (value > std::numeric_limits<int32_t>::max())
    {
        return std::numeric_limits<int32_t>::max();
    }
    return static_cast<int32_t>(value);
}

void FormulaLimitDefaultsGet(FormulaLimitValues* out)
{
    if (out == nullptr)
    {
        return;
    }
    for (int i = 0; i < FORMULA_LIMIT_COUNT; ++i)
    {
        out->values[i] = FormulaLimitDefault(static_cast<FormulaLimit>(i));
    }
}

void FormulaLimitHooksGet(FormulaLimitValues* out)
{
    if (out == nullptr)
    {
        return;
    }
    for (int i = 0; i < FORMULA_LIMIT_COUNT; ++i)
    {
        out->values[i] = FormulaLimitHook(static_cast<FormulaLimit>(i));
    }
}
