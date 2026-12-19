#ifndef GAME_FORMULAS_FORMULA_VALUES_H
#define GAME_FORMULAS_FORMULA_VALUES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* Every numeric limit that the retail game or hook system already owns. Keep this enum in the
     * same order as the cap keys used by the hook and mod ABIs. */
    typedef enum FormulaLimit
    {
        FORMULA_LIMIT_HP = 0,
        FORMULA_LIMIT_AP,
        FORMULA_LIMIT_STAT,
        FORMULA_LIMIT_LEVEL,
        FORMULA_LIMIT_DAMAGE,
        FORMULA_LIMIT_ZENNY,
        FORMULA_LIMIT_EXP,
        FORMULA_LIMIT_STACK,
        FORMULA_LIMIT_COUNT
    } FormulaLimit;

    typedef struct FormulaLimitValues
    {
        int32_t values[FORMULA_LIMIT_COUNT];
    } FormulaLimitValues;

    const char* FormulaLimitKey(FormulaLimit limit);
    int32_t FormulaLimitDefault(FormulaLimit limit);
    int32_t FormulaLimitHook(FormulaLimit limit);
    void FormulaLimitDefaultsGet(FormulaLimitValues* out);
    void FormulaLimitHooksGet(FormulaLimitValues* out);

#ifdef __cplusplus
}
#endif

#endif
