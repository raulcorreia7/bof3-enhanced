#include "game/runtime_lifecycle.h"

#include <doctest.h>

namespace
{

int g_loaded_calls = 0;
int g_reset_calls = 0;
int g_battle_start_calls = 0;
int g_battle_end_calls = 0;
int g_alt_reset_calls = 0;

void OnLoaded()
{
    ++g_loaded_calls;
}

void OnReset()
{
    ++g_reset_calls;
}

void OnBattleStart()
{
    ++g_battle_start_calls;
}

void OnBattleEnd()
{
    ++g_battle_end_calls;
}

void OnAltReset()
{
    ++g_alt_reset_calls;
}

void ZeroCounters()
{
    g_loaded_calls = 0;
    g_reset_calls = 0;
    g_battle_start_calls = 0;
    g_battle_end_calls = 0;
    g_alt_reset_calls = 0;
}

TEST_CASE("RuntimeLifecycleRegistry dispatches, deduplicates, and unregisters cleanly")
{
    ZeroCounters();
    bof3::RuntimeLifecycleRegistry reg;
    CHECK(reg.Count() == 0U);
    CHECK_FALSE(reg.Register("", {.on_game_loaded = &OnLoaded}));

    CHECK(reg.Register("alpha", {
                                    .on_game_loaded = &OnLoaded,
                                    .on_session_reset = &OnReset,
                                    .on_battle_start = &OnBattleStart,
                                    .on_battle_end = &OnBattleEnd,
                                }));
    CHECK(reg.Count() == 1U);

    // Re-registering the same name updates callbacks without creating duplicates.
    CHECK(reg.Register("alpha", {
                                    .on_game_loaded = &OnLoaded,
                                    .on_session_reset = &OnAltReset,
                                    .on_battle_start = &OnBattleStart,
                                    .on_battle_end = &OnBattleEnd,
                                }));
    CHECK(reg.Count() == 1U);

    reg.Dispatch(bof3::LifecycleEvent::GameLoaded);
    reg.Dispatch(bof3::LifecycleEvent::SessionReset);
    reg.Dispatch(bof3::LifecycleEvent::BattleStart);
    reg.Dispatch(bof3::LifecycleEvent::BattleEnd);
    CHECK(g_loaded_calls == 1);
    CHECK(g_reset_calls == 0);
    CHECK(g_alt_reset_calls == 1);
    CHECK(g_battle_start_calls == 1);
    CHECK(g_battle_end_calls == 1);

    reg.Unregister("alpha");
    CHECK(reg.Count() == 0U);
    reg.Dispatch(bof3::LifecycleEvent::GameLoaded);
    CHECK(g_loaded_calls == 1);
}

TEST_CASE("RuntimeLifecycleRegistry enforces fixed capacity and Clear()")
{
    bof3::RuntimeLifecycleRegistry reg;
    constexpr const char* kNames[bof3::RuntimeLifecycleRegistry::kMaxEntries] = {
        "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p",
    };
    for (const char* name : kNames)
    {
        CHECK(reg.Register(name, {}));
    }
    CHECK(reg.Count() == bof3::RuntimeLifecycleRegistry::kMaxEntries);
    CHECK_FALSE(reg.Register("overflow", {}));
    reg.Clear();
    CHECK(reg.Count() == 0U);
}

} // namespace
