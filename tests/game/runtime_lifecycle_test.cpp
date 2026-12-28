#include "games/bof3/emi.h"
#include "games/bof3/extended_state.h"
#include "games/bof3/qol/party_swap.h"
#include "games/bof3/runtime_lifecycle.h"

#include <doctest.h>

namespace
{

int s_loaded_calls = 0;
int s_reset_calls = 0;
int s_battle_start_calls = 0;
int s_battle_end_calls = 0;
int s_state_restored_calls = 0;
int s_alt_reset_calls = 0;

void OnLoaded()
{
    ++s_loaded_calls;
}

void OnReset()
{
    ++s_reset_calls;
}

void OnBattleStart()
{
    ++s_battle_start_calls;
}

void OnBattleEnd()
{
    ++s_battle_end_calls;
}

void OnStateRestored()
{
    ++s_state_restored_calls;
}

void OnAltReset()
{
    ++s_alt_reset_calls;
}

void ZeroCounters()
{
    s_loaded_calls = 0;
    s_reset_calls = 0;
    s_battle_start_calls = 0;
    s_battle_end_calls = 0;
    s_state_restored_calls = 0;
    s_alt_reset_calls = 0;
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
                                    .on_state_restored = &OnStateRestored,
                                }));
    CHECK(reg.Count() == 1U);

    // Re-registering the same name updates callbacks without creating duplicates.
    CHECK(reg.Register("alpha", {
                                    .on_game_loaded = &OnLoaded,
                                    .on_session_reset = &OnAltReset,
                                    .on_battle_start = &OnBattleStart,
                                    .on_battle_end = &OnBattleEnd,
                                    .on_state_restored = &OnStateRestored,
                                }));
    CHECK(reg.Count() == 1U);

    reg.Dispatch(bof3::LifecycleEvent::GameLoaded);
    reg.Dispatch(bof3::LifecycleEvent::SessionReset);
    reg.Dispatch(bof3::LifecycleEvent::BattleStart);
    reg.Dispatch(bof3::LifecycleEvent::BattleEnd);
    reg.Dispatch(bof3::LifecycleEvent::StateRestored);
    CHECK(s_loaded_calls == 1);
    CHECK(s_reset_calls == 0);
    CHECK(s_alt_reset_calls == 1);
    CHECK(s_battle_start_calls == 1);
    CHECK(s_battle_end_calls == 1);
    CHECK(s_state_restored_calls == 1);

    reg.Unregister("alpha");
    CHECK(reg.Count() == 0U);
    reg.Dispatch(bof3::LifecycleEvent::GameLoaded);
    CHECK(s_loaded_calls == 1);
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

TEST_CASE("ResetEmiPending dispatches StateRestored to clear registered state")
{
    ZeroCounters();
    bof3::RuntimeLifecycleRegistry& reg = bof3::ActiveLifecycleRegistry();
    reg.Register("test_restore_hook", {.on_state_restored = &OnStateRestored});
    reg.Register("test_ext_restore", {.on_state_restored = &bof3::ResetExtendedState});
    reg.Register("test_party_restore", {.on_state_restored = &bof3::ResetPartySwapState});

    bof3::ActiveExtendedState().SetGlobalEnemyScale(bof3::EnemyScaleSpec{});
    bof3::ActiveExtendedState().UpsertEntity("npc_42", "npc");
    CHECK(bof3::ActiveExtendedState().Entities().size() == 1U);
    CHECK(bof3::EvaluatePartyComposeHook(bof3::kPartyChangeModeJoined, 0U, 2U, 8U) >= 0);
    CHECK(bof3::ActiveComposedPartyArchive().active);

    bof3::ResetEmiPending();

    CHECK(s_state_restored_calls == 1);
    CHECK(bof3::ActiveExtendedState().Entities().empty());
    CHECK_FALSE(bof3::ActiveComposedPartyArchive().active);

    reg.Unregister("test_restore_hook");
    reg.Unregister("test_ext_restore");
    reg.Unregister("test_party_restore");
}

} // namespace
