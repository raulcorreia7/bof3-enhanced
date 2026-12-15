#include "game/field_camera.h"
#include "game/hooks.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int64_t Port_HookValue(int id, std::int64_t value, ...);
    int Port_HookEvent(int id, ...);
    int Port_HookFix(int fix_id);
    int Port_HookFeature(int feature_id);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr int kHookIdBattleStart = 22;
constexpr std::int64_t kStartValue = 10;
constexpr std::int64_t kTripleFactor = 3;
constexpr std::int64_t kExpectedWithMod = 33;
constexpr std::int64_t kExpectedWithoutMod = 30;
constexpr int kThirdSeq = 3;
std::int64_t s_observed = 0;
int s_reset_calls = 0;
int s_wide_world_calls = 0;
int s_event_order = 0;
int s_mod_event_seq = 0;
int s_gameplay_event_seq = 0;
int s_observer_event_seq = 0;

void ResetMotion()
{
    ++s_reset_calls;
}

void MarkWideWorld([[maybe_unused]] std::uint64_t tick)
{
    ++s_wide_world_calls;
}

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

std::int64_t AddOne([[maybe_unused]] int id, std::int64_t value,
                    [[maybe_unused]] std::va_list context)
{
    return value + 1;
}

std::int64_t Triple([[maybe_unused]] int id, std::int64_t value,
                    [[maybe_unused]] std::va_list context)
{
    return value * kTripleFactor;
}

std::int64_t Observe([[maybe_unused]] int id, std::int64_t value,
                     [[maybe_unused]] std::va_list context)
{
    s_observed = value;
    return value;
}

int OnModEvent([[maybe_unused]] int id, [[maybe_unused]] std::va_list context)
{
    s_mod_event_seq = ++s_event_order;
    return 0;
}

int OnGameplayEvent([[maybe_unused]] int id, [[maybe_unused]] std::va_list context)
{
    s_gameplay_event_seq = ++s_event_order;
    return 0;
}

int OnObserverEvent([[maybe_unused]] int id, [[maybe_unused]] std::va_list context)
{
    s_observer_event_seq = ++s_event_order;
    return 0;
}

void TestHookToggleIsolation()
{
    game::SetHookFix(0, true);
    Check(Port_HookFix(0) == 1);
    game::SetModHookFix(0, false);
    Check(Port_HookFix(0) == 0);
    game::ClearModHookOverrides();
    Check(Port_HookFix(0) == 1);
    game::SetHookFix(0, false);
    Check(Port_HookFix(0) == 0);

    game::SetHookFeature(0, false);
    Check(Port_HookFeature(0) == 0);
    game::SetModHookFeature(0, true);
    Check(Port_HookFeature(0) == 1);
    game::ClearModHookOverrides();
    Check(Port_HookFeature(0) == 0);
}
}

int main()
{
    game::SetHookSlot(game::HookSlot::Observer, &Observe, &OnObserverEvent);
    game::SetHookSlot(game::HookSlot::Gameplay, &Triple, &OnGameplayEvent);
    game::SetHookSlot(game::HookSlot::Mod, &AddOne, &OnModEvent);
    Check(Port_HookValue(0, kStartValue) == kExpectedWithMod);
    Check(s_observed == kExpectedWithMod);
    Check(Port_HookEvent(kHookIdBattleStart) == 0);
    Check(s_mod_event_seq == 1 && s_gameplay_event_seq == 2 && s_observer_event_seq == kThirdSeq);
    game::SetFieldCameraHost({
        .reset_field_motion = &ResetMotion,
        .mark_widescreen_world = &MarkWideWorld,
    });
    Port_ResetFieldCamera();
    Check(s_reset_calls == 1);
    Check(s_wide_world_calls == 1);
    game::SetFieldCameraHost({});

    game::SetHookSlot(game::HookSlot::Mod, nullptr, nullptr);
    s_observed = 0;
    s_event_order = 0;
    s_observer_event_seq = 0;
    Check(Port_HookValue(0, kStartValue) == kExpectedWithoutMod &&
          s_observed == kExpectedWithoutMod);
    Check(Port_HookEvent(kHookIdBattleStart) == 0 && s_observer_event_seq == 2);
    TestHookToggleIsolation();
    return 0;
}
