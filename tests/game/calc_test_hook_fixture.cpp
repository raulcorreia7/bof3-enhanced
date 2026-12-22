#include "game/hooks.h"

extern "C" int CalcTestSetHookCap(const char* name, std::int64_t value)
{
    if (name == nullptr)
    {
        return 0;
    }
    game::SetHookCap(name, value);
    return 1;
}

extern "C" int CalcTestClearHookCap(const char* name)
{
    if (name == nullptr)
    {
        return 0;
    }
    game::ClearHookCap(name);
    return 1;
}
