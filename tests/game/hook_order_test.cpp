#include "game/field_camera.h"
#include "game/hooks.h"
#include "game/listener.h"

#include "../suite.h"
#include "api/hooks/bof3_hook_abi.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <utility>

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
constexpr int kHookIDBattleStart = 22;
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

class ListenerProbe final : public bof3::IListener
{
public:
    std::int64_t OnHookValue([[maybe_unused]] int id, std::int64_t value,
                             [[maybe_unused]] std::va_list context) noexcept override
    {
        s_observed = value;
        return value;
    }

    int OnHookEvent([[maybe_unused]] int id,
                    [[maybe_unused]] std::va_list context) noexcept override
    {
        s_observer_event_seq = ++s_event_order;
        return 0;
    }
};

void TestHookToggleIsolation()
{
    // Verify fix IDs 0..7 remain isolated under user toggles, mod overrides, and clears.
    for (int id = 0; id < 8; ++id)
    {
        bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::User, id,
                                    (id % 2) == 0);
    }
    for (int id = 0; id < 8; ++id)
    {
        Check(Port_HookFix(id) == ((id % 2) == 0 ? 1 : 0));
    }
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::Mod, 0, false);
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::Mod, 3, true);
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::Mod, 7, true);
    Check(Port_HookFix(0) == 0 && Port_HookFix(1) == 0 && Port_HookFix(2) == 1 &&
          Port_HookFix(3) == 1 && Port_HookFix(7) == 1);
    bof3::HookSystem::ClearModToggles();
    for (int id = 0; id < 8; ++id)
    {
        Check(Port_HookFix(id) == ((id % 2) == 0 ? 1 : 0));
    }
    for (int id = 0; id < 8; ++id)
    {
        bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::User, id,
                                    false);
        Check(Port_HookFix(id) == 0);
    }

    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Feature, bof3::HookToggleLayer::User, 0,
                                false);
    Check(Port_HookFeature(0) == 0);
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Feature, bof3::HookToggleLayer::Mod, 0,
                                true);
    Check(Port_HookFeature(0) == 1);
    bof3::HookSystem::ClearModToggles();
    Check(Port_HookFeature(0) == 0);
}

void TestGenericHookDomains()
{
    Check(Bof3HookDomainFromName(BOF3_HOOK_BATTLE_DAMAGE) == BOF3_HOOK_DOMAIN_BATTLE);
    Check(Bof3HookDomainFromName(BOF3_HOOK_FIELD_STEP) == BOF3_HOOK_DOMAIN_FIELD);
    Check(Bof3HookDomainFromName(BOF3_HOOK_SHOP_OPEN) == BOF3_HOOK_DOMAIN_SHOP);
    Check(Bof3HookDomainFromName(BOF3_HOOK_MENU_OPENED) == BOF3_HOOK_DOMAIN_MENU);
    Check(Bof3HookDomainFromName(BOF3_HOOK_DRAGON_FORM) == BOF3_HOOK_DOMAIN_DRAGON);
    Check(Bof3HookDomainFromName(BOF3_HOOK_MASTER_LEVELS) == BOF3_HOOK_DOMAIN_MASTER);
    Check(Bof3HookDomainFromName(BOF3_HOOK_FISHING_CATCH) == BOF3_HOOK_DOMAIN_FISHING);
    Check(Bof3HookDomainFromName(BOF3_HOOK_FAIRY_TICK) == BOF3_HOOK_DOMAIN_FAIRY);
    Check(Bof3HookDomainFromName(BOF3_HOOK_AUDIO_BGM_TRACK) == BOF3_HOOK_DOMAIN_AUDIO);
    Check(Bof3HookDomainFromName(BOF3_HOOK_INPUT_STATE) == BOF3_HOOK_DOMAIN_INPUT);
    const auto surface = Bof3HookMakeTableSurface("items", 16U, 64U, nullptr, 1U);
    Check(surface.abi_version == BOF3_HOOK_ABI_VERSION && surface.read_only == 1U);
}

void TestGenericHookCancelAndReadOnly(const Bof3HookRegistryApi& api)
{
    const auto cancel_cb = +[](const Bof3HookEvent*, Bof3HookPayload*, void*) -> Bof3HookResult
    { return BOF3_HOOK_CANCEL; };
    const auto r_cancel = Bof3HookMakeRegistration(
        BOF3_HOOK_FIELD_CHEST_OPEN, BOF3_HOOK_PRIORITY_BEHAVIOR_MOD, cancel_cb, nullptr);
    const std::uint64_t h_cancel = api.register_hook(api.registry, &r_cancel);
    Bof3HookEvent cev = Bof3HookMakeEvent(BOF3_HOOK_FIELD_CHEST_OPEN, 0U,
                                          BOF3_HOOK_FLAG_INTERCEPTOR | BOF3_HOOK_FLAG_CANCELABLE);
    Bof3HookPayload cpay = Bof3HookMakePayload(0, 0U);
    Check(api.dispatch(api.registry, &cev, &cpay) == BOF3_HOOK_CANCEL);
    Bof3HookEvent ro_ev = Bof3HookMakeEvent(BOF3_HOOK_FIELD_CHEST_OPEN, 0U, BOF3_HOOK_FLAG_EVENT);
    Bof3HookPayload ro_pay = Bof3HookMakePayload(7, 0U);
    Check(api.dispatch(api.registry, &ro_ev, &ro_pay) == BOF3_HOOK_CONTINUE && ro_pay.value == 7);
    Check(api.unregister_hook(api.registry, h_cancel) == 1);
}

Bof3HookResult GenericFixCb(const Bof3HookEvent* /*event*/, Bof3HookPayload* p, void* u)
{
    *static_cast<int*>(u) = (*static_cast<int*>(u) * 10) + 1;
    p->value += 5;
    return BOF3_HOOK_MODIFY;
}

Bof3HookResult GenericQolCb(const Bof3HookEvent* /*event*/, Bof3HookPayload* p, void* u)
{
    *static_cast<int*>(u) = (*static_cast<int*>(u) * 10) + 2;
    p->value *= 2;
    return BOF3_HOOK_MODIFY;
}

Bof3HookResult GenericObsCb(const Bof3HookEvent* /*event*/, Bof3HookPayload* p, void* u)
{
    *static_cast<std::int64_t*>(u) = p->value;
    p->value = 9999;
    return BOF3_HOOK_MODIFY;
}

void TestGenericHookReentrancy(const Bof3HookRegistryApi& api)
{
    struct ReentrancyState
    {
        const Bof3HookRegistryApi* api = nullptr;
        std::uint64_t self_handle = BOF3_HOOK_INVALID_HANDLE;
        std::uint64_t added_handle = BOF3_HOOK_INVALID_HANDLE;
        int self_calls = 0;
        int added_calls = 0;
    } state{.api = &api};

    const auto self_cb = +[](const Bof3HookEvent*, Bof3HookPayload*, void* u) -> Bof3HookResult
    {
        auto* s = static_cast<ReentrancyState*>(u);
        ++s->self_calls;
        (void)s->api->unregister_hook(s->api->registry, s->self_handle);
        const auto next_reg = Bof3HookMakeRegistration(
            BOF3_HOOK_DRAGON_FORM, BOF3_HOOK_PRIORITY_PLAYER_QOL,
            +[](const Bof3HookEvent*, Bof3HookPayload*, void* inner) -> Bof3HookResult
            {
                ++static_cast<ReentrancyState*>(inner)->added_calls;
                return BOF3_HOOK_CONTINUE;
            },
            s);
        s->added_handle = s->api->register_hook(s->api->registry, &next_reg);
        return BOF3_HOOK_MODIFY;
    };
    const auto r_self = Bof3HookMakeRegistration(BOF3_HOOK_DRAGON_FORM,
                                                 BOF3_HOOK_PRIORITY_VANILLA_FIX, self_cb, &state);
    state.self_handle = api.register_hook(api.registry, &r_self);
    Bof3HookEvent ev = Bof3HookMakeEvent(BOF3_HOOK_DRAGON_FORM, 0U, BOF3_HOOK_FLAG_INTERCEPTOR);
    Bof3HookPayload re_payload = Bof3HookMakePayload(1, 0U);
    Check(api.dispatch(api.registry, &ev, &re_payload) == BOF3_HOOK_MODIFY);
    Check(state.self_calls == 1 && state.added_calls == 0);
    Check(api.dispatch(api.registry, &ev, &re_payload) == BOF3_HOOK_CONTINUE);
    Check(state.self_calls == 1 && state.added_calls == 1);
    Check(api.unregister_hook(api.registry, state.added_handle) == 1 &&
          !bof3::HookSystem::HasGeneric());
}

void TestGenericHookABIAndDomains()
{
    TestGenericHookDomains();
    bof3::HookSystem::ClearAllGeneric();
    auto api = bof3::HookSystem::RegistryApi();
    int trace = 0;
    std::int64_t observed_final = -1;
    const auto r_obs = Bof3HookMakeRegistration(BOF3_HOOK_DRAGON_FORM, BOF3_HOOK_PRIORITY_OBSERVER,
                                                &GenericObsCb, &observed_final);
    const auto r_qol = Bof3HookMakeRegistration(
        BOF3_HOOK_DRAGON_FORM, BOF3_HOOK_PRIORITY_PLAYER_QOL, &GenericQolCb, &trace);
    const auto r_fix = Bof3HookMakeRegistration(
        "battle.dragon_form", BOF3_HOOK_PRIORITY_VANILLA_FIX, &GenericFixCb, &trace);
    const std::uint64_t h_obs = api.register_hook(api.registry, &r_obs);
    const std::uint64_t h_qol = api.register_hook(api.registry, &r_qol);
    const std::uint64_t h_fix = api.register_hook(api.registry, &r_fix);
    Check(h_obs != BOF3_HOOK_INVALID_HANDLE && h_qol != BOF3_HOOK_INVALID_HANDLE &&
          h_fix != BOF3_HOOK_INVALID_HANDLE);
    Bof3HookEvent ev = Bof3HookMakeEvent(BOF3_HOOK_DRAGON_FORM, 0U, BOF3_HOOK_FLAG_INTERCEPTOR);
    Bof3HookPayload payload = Bof3HookMakePayload(10, 0U);
    Check(api.dispatch(api.registry, &ev, &payload) == BOF3_HOOK_MODIFY);
    Check(trace == 12 && payload.value == 30 && observed_final == 30);
    bof3::HookSystem::SetVanillaMode(true);
    Bof3HookPayload vanilla_payload = Bof3HookMakePayload(10, 0U);
    Check(api.dispatch(api.registry, &ev, &vanilla_payload) == BOF3_HOOK_CONTINUE &&
          vanilla_payload.value == 10);
    bof3::HookSystem::SetVanillaMode(false);
    TestGenericHookCancelAndReadOnly(api);
    Check(api.unregister_hook(api.registry, h_obs) == 1 &&
          api.unregister_hook(api.registry, h_qol) == 1 &&
          api.unregister_hook(api.registry, h_fix) == 1 && !bof3::HookSystem::HasGeneric());
    TestGenericHookReentrancy(api);
}
}

void TestHookBindingAndFieldCamera()
{
    bof3::HookSystem::BindSlot(bof3::HookSlot::Observer, &Observe, &OnObserverEvent);
    bof3::HookSystem::BindSlot(bof3::HookSlot::Gameplay, &Triple, &OnGameplayEvent);
    bof3::HookSystem::BindSlot(bof3::HookSlot::Mod, &AddOne, &OnModEvent);
    Check(Port_HookValue(0, kStartValue) == kExpectedWithMod);
    Check(s_observed == kExpectedWithMod);
    Check(Port_HookEvent(kHookIDBattleStart) == 0);
    Check(s_mod_event_seq == 1 && s_gameplay_event_seq == 2 && s_observer_event_seq == kThirdSeq);
    bof3::HookSystem::SetFieldCameraHost({
        .reset_field_motion = &ResetMotion,
        .mark_widescreen_world = &MarkWideWorld,
    });
    Port_ResetFieldCamera();
    Check(s_reset_calls == 1);
    Check(s_wide_world_calls == 1);
    bof3::HookSystem::SetFieldCameraHost({});

    bof3::HookSystem::BindSlot(bof3::HookSlot::Mod, nullptr, nullptr);
    s_observed = 0;
    s_event_order = 0;
    s_observer_event_seq = 0;
    Check(Port_HookValue(0, kStartValue) == kExpectedWithoutMod &&
          s_observed == kExpectedWithoutMod);
    Check(Port_HookEvent(kHookIDBattleStart) == 0 && s_observer_event_seq == 2);
}

void TestListenerAndScopedGuards()
{
    bof3::HookSystem::BindSlot(bof3::HookSlot::Gameplay, &Triple, &OnGameplayEvent);
    ListenerProbe listener;
    bof3::HookSystem::BindListener(bof3::HookSlot::Observer, &listener);
    s_observed = 0;
    s_event_order = 0;
    s_gameplay_event_seq = 0;
    s_observer_event_seq = 0;
    Check(Port_HookValue(0, kStartValue) == kExpectedWithoutMod &&
          s_observed == kExpectedWithoutMod);
    Check(Port_HookEvent(kHookIDBattleStart) == 0 && s_gameplay_event_seq == 1 &&
          s_observer_event_seq == 2);
    bof3::HookSystem::BindListener(bof3::HookSlot::Observer, nullptr);

    // Unified HookToggleDomain / HookToggleLayer precedence and RAII guards.
    bof3::HookSystem::ClearToggles(bof3::HookToggleDomain::Fix);
    bof3::HookSystem::ClearToggles(bof3::HookToggleDomain::Feature);
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::User, 3, true);
    Check(bof3::HookSystem::IsToggleEnabled(bof3::HookToggleDomain::Fix, 3));
    bof3::HookSystem::SetToggle(bof3::HookToggleDomain::Fix, bof3::HookToggleLayer::Mod, 3, false);
    Check(!bof3::HookSystem::IsToggleEnabled(bof3::HookToggleDomain::Fix, 3));
    bof3::HookSystem::ClearModToggles();
    Check(bof3::HookSystem::IsToggleEnabled(bof3::HookToggleDomain::Fix, 3));
    bof3::HookSystem::ClearToggles(bof3::HookToggleDomain::Fix);

    // ScopedHookSlot + ScopedHookListener + ScopedHook move-only RAII cleanup.
    s_observed = 0;
    {
        auto slot_guard = bof3::HookSystem::ScopedSlot(bof3::HookSlot::Mod, &AddOne, &OnModEvent);
        auto moved_slot = std::move(slot_guard);
        (void)moved_slot;
        Check(Port_HookValue(0, kStartValue) == kExpectedWithMod);
        auto listener_guard = bof3::HookSystem::ScopedListener(bof3::HookSlot::Observer, &listener);
        auto moved_listener = std::move(listener_guard);
        (void)moved_listener;
        Check(Port_HookValue(0, kStartValue) == kExpectedWithMod && s_observed == kExpectedWithMod);
        const auto reg = Bof3HookMakeRegistration(
            BOF3_HOOK_DRAGON_FORM, BOF3_HOOK_PRIORITY_OBSERVER, &GenericObsCb, nullptr);
        auto generic_guard = bof3::HookSystem::Register(reg);
        Check(static_cast<bool>(generic_guard) && bof3::HookSystem::HasGeneric());
        auto moved_generic = std::move(generic_guard);
        // NOLINTNEXTLINE(bugprone-use-after-move)
        Check(!static_cast<bool>(generic_guard) && static_cast<bool>(moved_generic));
    }
    Check(!bof3::HookSystem::HasGeneric());
    Check(Port_HookValue(0, kStartValue) == kExpectedWithoutMod);
    bof3::HookSystem::UnbindSlot(bof3::HookSlot::Gameplay);
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    TestHookBindingAndFieldCamera();
    TestListenerAndScopedGuards();
    TestHookToggleIsolation();
    TestGenericHookABIAndDomains();
    return 0;
}

const test_suite::Entry kEntry{"hook_order_test", RunTest};

} // namespace
