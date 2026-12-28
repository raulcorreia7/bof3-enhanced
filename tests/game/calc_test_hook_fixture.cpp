#include "games/bof3/hooks.h"

#include <cstdint>

extern "C" int CalcTestSetHookCap(const char* name, std::int64_t value)
{
    if (name == nullptr)
    {
        return 0;
    }
    bof3::HookSystem::Caps::Set(name, value);
    return 1;
}

extern "C" int CalcTestClearHookCap(const char* name)
{
    if (name == nullptr)
    {
        return 0;
    }
    bof3::HookSystem::Caps::Clear(name);
    return 1;
}
