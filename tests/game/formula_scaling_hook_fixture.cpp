#include "game/hooks.h"

extern "C" int FormulaTestSetHookCap(const char* name, int value)
{
    if (name == nullptr)
    {
        return 0;
    }
    game::SetHookCap(name, value);
    return 1;
}

extern "C" int FormulaTestClearHookCap(const char* name)
{
    if (name == nullptr)
    {
        return 0;
    }
    game::ClearHookCap(name);
    return 1;
}
