#include "game_limits.h"

#include "game/mod_hook_table.h"

#include "game_canonical.h"

#include <cstdint>
#include <limits>
#include <string_view>

namespace
{
/* Decomp config/hooks.toml publishes every cap key and default; gen_hook_table.py emits the
 * generated table read here. Decomp count macros remain the oracle when a build omits caps. */
constexpr const char* kLimitKeys[GAME_LIMIT_COUNT] = {
    "hp", "ap", "stat", "level", "damage", "zenny", "exp", "stack", "enemy_level",
};

const bof3::ModCap* FindCap(const char* key)
{
    for (const bof3::ModCap& cap : bof3::kModCaps)
    {
        if (cap.key != nullptr && std::string_view(cap.key) == key)
        {
            return &cap;
        }
    }
    return nullptr;
}

int64_t ClampCapWide(int64_t value)
{
    return value <= 0 ? 0 : value;
}

int32_t ClampCap(int64_t value)
{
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

int64_t ClampLevelRowsWide(GameLimit limit, int64_t value)
{
    const int64_t growth_rows = GameCanonicalCountsGet()->growth_level_count;
    if (limit == GAME_LIMIT_LEVEL && growth_rows > 0 && value > growth_rows)
    {
        return growth_rows;
    }
    return value;
}
} // namespace

const char* GameLimitKey(GameLimit limit)
{
    if (limit < GAME_LIMIT_HP || limit >= GAME_LIMIT_COUNT)
    {
        return nullptr;
    }
    return kLimitKeys[limit];
}

int64_t GameLimitDefaultWide(GameLimit limit)
{
    const char* key = GameLimitKey(limit);
    if (key == nullptr)
    {
        return 0;
    }
    if (const bof3::ModCap* cap = FindCap(key))
    {
        const int64_t value = ClampLevelRowsWide(limit, ClampCapWide(cap->default_value));
        if (value > 0)
        {
            return value;
        }
    }
    const GameCanonicalCounts* counts = GameCanonicalCountsGet();
    switch (limit)
    {
    case GAME_LIMIT_LEVEL:
        return counts->growth_level_count;
    case GAME_LIMIT_STACK:
        return counts->item_stack_max;
    default:
        return 0;
    }
}

int32_t GameLimitDefault(GameLimit limit)
{
    return ClampCap(GameLimitDefaultWide(limit));
}

int64_t GameLimitHookWide(GameLimit limit)
{
    const char* key = GameLimitKey(limit);
    if (key == nullptr)
    {
        return 0;
    }
    const int64_t default_value = GameLimitDefaultWide(limit);
    if (default_value <= 0)
    {
        return 0;
    }
    const int64_t value = GameCanonicalHookCap(key, default_value);
    return ClampCapWide(value);
}

int32_t GameLimitHook(GameLimit limit)
{
    return ClampCap(GameLimitHookWide(limit));
}

void GameLimitDefaultsGet(GameLimitValues* out)
{
    if (out == nullptr)
    {
        return;
    }
    for (int i = 0; i < GAME_LIMIT_COUNT; ++i)
    {
        out->values[i] = GameLimitDefault(static_cast<GameLimit>(i));
    }
}

void GameLimitHooksGet(GameLimitValues* out)
{
    if (out == nullptr)
    {
        return;
    }
    for (int i = 0; i < GAME_LIMIT_COUNT; ++i)
    {
        out->values[i] = GameLimitHook(static_cast<GameLimit>(i));
    }
}
