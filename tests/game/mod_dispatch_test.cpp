#include "games/bof3/hooks.h"
#include "games/bof3/listener.h"
#include "games/bof3/mods/mod_dispatch.h"
#include "mod/mod_api.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <limits>
#include <span>

namespace
{
bof3::HookValueFn s_mod_value = nullptr;
bof3::HookEventFn s_mod_event = nullptr;
bof3::IListener* s_mod_listener = nullptr;

std::int64_t ModListenerValueThunk(int id, std::int64_t value, std::va_list context)
{
    return s_mod_listener != nullptr ? s_mod_listener->OnHookValue(id, value, context) : value;
}

int ModListenerEventThunk(int id, std::va_list context)
{
    return s_mod_listener != nullptr ? s_mod_listener->OnHookEvent(id, context) : 0;
}

// Keep MinGW's va_list calling convention on the member, as in game/hooks/hook_internal.h.
struct FunctionHandler
{
    bof3::HookFuncFn callback;
};

std::array<FunctionHandler, static_cast<std::size_t>(bof3::kMaxHookFuncID)> s_mod_funcs{};
std::array<bool, static_cast<std::size_t>(bof3::kMaxHookFixID)> s_mod_fixes{};
std::array<bool, static_cast<std::size_t>(bof3::kMaxHookFeatureID)> s_mod_features{};
bool s_vanilla_mode = false;
}

namespace bof3
{
void HookSystem::SetVanillaMode(bool vanilla) noexcept
{
    s_vanilla_mode = vanilla;
}

bool HookSystem::IsVanillaMode() noexcept
{
    return s_vanilla_mode;
}

void HookSystem::BindSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    if (slot == HookSlot::Mod)
    {
        s_mod_listener = nullptr;
        s_mod_value = value;
        s_mod_event = event;
    }
}

void HookSystem::BindListener(HookSlot slot, IListener* listener) noexcept
{
    if (slot == HookSlot::Mod)
    {
        s_mod_listener = listener;
        s_mod_value = listener != nullptr ? &ModListenerValueThunk : nullptr;
        s_mod_event = listener != nullptr ? &ModListenerEventThunk : nullptr;
    }
}

void HookSystem::UnbindSlot(HookSlot slot) noexcept
{
    BindSlot(slot, nullptr, nullptr);
}

void HookSystem::BindFunc(int func_id, HookFuncFn fn) noexcept
{
    if (func_id >= 0 && func_id < kMaxHookFuncID)
    {
        s_mod_funcs[static_cast<std::size_t>(func_id)].callback = fn;
    }
}

void HookSystem::SetToggle(HookToggleDomain domain, [[maybe_unused]] HookToggleLayer layer, int id,
                           bool enabled) noexcept
{
    if (domain == HookToggleDomain::Fix && id >= 0 && id < kMaxHookFixID)
    {
        s_mod_fixes[static_cast<std::size_t>(id)] = enabled;
    }
    else if (domain == HookToggleDomain::Feature && id >= 0 && id < kMaxHookFeatureID)
    {
        s_mod_features[static_cast<std::size_t>(id)] = enabled;
    }
}

void HookSystem::ClearModToggles() noexcept
{
    s_mod_fixes.fill(false);
    s_mod_features.fill(false);
}

void HookSystem::TableBases::BindResolver([[maybe_unused]] HookTableBaseFn fn) noexcept {}

void HookSystem::Caps::BindResolver([[maybe_unused]] HookCapFn fn) noexcept {}

void HookSystem::BindOverlayDispatch([[maybe_unused]] HookOverlayDispatchFn fn) noexcept {}

void HookSystem::BindScriptOpcodeFallback([[maybe_unused]] HookScriptOpcodeFn fn) noexcept {}

void HookSystem::BindEmiLoadEntry([[maybe_unused]] HookEmiLoadEntryFn fn) noexcept {}
} // namespace bof3

namespace
{

struct Recorder
{
    const ModHook* hook = nullptr;
    std::array<std::int64_t, MOD_HOOK_MAX_ARGS> args{};
    std::int64_t value = 0;
    std::int64_t answer = 0;
    std::int64_t low = 0;
    std::int64_t high = 0;
    int toggle_answer = -1;
    int calls = 0;
    int rejects = 0;
};

std::int64_t Filter(void* context, const ModHook* hook, std::int64_t value,
                    const std::int64_t* args, std::int64_t low, std::int64_t high)
{
    auto& r = *static_cast<Recorder*>(context);
    r.low = low;
    r.high = high;
    r.hook = hook;
    r.value = value;
    for (std::size_t i = 0; i < hook->argc; ++i)
    {
        r.args[i] = args[i];
    }
    ++r.calls;
    return r.answer;
}

int Notify(void* context, const ModHook* hook, const std::int64_t* args)
{
    auto& r = *static_cast<Recorder*>(context);
    r.hook = hook;
    r.args[0] = hook->argc > 0 ? args[0] : 0;
    ++r.calls;
    return static_cast<int>(r.answer);
}

void Reject(void* context, [[maybe_unused]] const ModHook* hook,
            [[maybe_unused]] std::int64_t result)
{
    ++static_cast<Recorder*>(context)->rejects;
}

int FuncCall(void* context, const ModHook* hook, std::int32_t* out_ret, const std::int64_t* args)
{
    auto& r = *static_cast<Recorder*>(context);
    r.hook = hook;
    for (std::size_t i = 0; i < hook->argc; ++i)
    {
        r.args[i] = args[i];
    }
    ++r.calls;
    if (r.answer != 0)
    {
        if (out_ret != nullptr)
        {
            *out_ret = static_cast<std::int32_t>(r.answer);
        }
        return 1;
    }
    return 0;
}

int Toggle(void* context, const ModHook* hook)
{
    auto& r = *static_cast<Recorder*>(context);
    r.hook = hook;
    return r.toggle_answer;
}

// NOLINTNEXTLINE(cert-dcl50-cpp)
std::int64_t Value(int id, std::int64_t value, ...)
{
    std::va_list context;
    va_start(context, value);
    const std::int64_t result = bof3::ModHookValue(id, value, context);
    va_end(context);
    return result;
}

// NOLINTNEXTLINE(cert-dcl50-cpp)
int Event(int id, ...)
{
    std::va_list context;
    va_start(context, id);
    const int result = bof3::ModHookEvent(id, context);
    va_end(context);
    return result;
}

// NOLINTNEXTLINE(cert-dcl50-cpp)
int Func(int id, std::int32_t* out_ret, ...)
{
    std::va_list context;
    va_start(context, out_ret);
    const int result = bof3::ModHookFuncCall(id, out_ret, context);
    va_end(context);
    return result;
}

void TestFilterReceivesTypedArgs(Recorder& r)
{
    r = {};
    r.answer = 250;
    CHECK(Value(10, 100, 3, 7, 2) == 250);
    CHECK((r.calls == 1 && r.value == 100));
    CHECK((r.hook->arg_types[0] == MOD_ARG_BATTLER && r.hook->arg_types[2] == MOD_ARG_ELEMENT));
    CHECK((r.args[0] == 3 && r.args[1] == 7 && r.args[2] == 2));
}

void TestOutOfRangeIsRejected(Recorder& r)
{
    r = {};
    r.answer = 10000;
    CHECK(Value(10, 100, 3, 7, 2) == 100);
    CHECK(r.rejects == 1);
}

void TestDynamicRangeFromArg(Recorder& r)
{
    r = {};
    r.answer = 3;
    CHECK(Value(230, 0, 3) == 3);
    CHECK((r.low == 0 && r.high == 3));
    r.answer = 4;
    CHECK((Value(230, 0, 3) == 0 && r.rejects == 1));
    r.answer = 255;
    CHECK((Value(230, 255, 3) == 255 && r.rejects == 1));
    CHECK((Value(230, 0, 3) == 0 && r.rejects == 2));
}

void TestCancelOnlyWhereAllowed(Recorder& r)
{
    r = {};
    r.answer = 1;
    CHECK((Event(192, 5) == 1 && r.args[0] == 5));
    CHECK((Event(22) == 0 && r.rejects == 1));
}

void TestFuncAndToggleDispatch(Recorder& r)
{
    r = {};
    r.answer = 777;
    std::int32_t ret = 0;
    CHECK(s_mod_funcs[0].callback == &bof3::ModHookFuncCall);
    CHECK((Func(0, &ret, 1, 4, 2) == 1 && ret == 777));
    CHECK((r.calls == 1 && r.args[0] == 1 && r.args[1] == 4 && r.args[2] == 2));
    r.answer = 0;
    CHECK(Func(0, &ret, 1, 4, 2) == 0);
    CHECK(s_mod_fixes[0]);
    r.toggle_answer = 0;
    bof3::ApplyModToggles();
    CHECK(!s_mod_fixes[0]);
}

void TestUnboundHooksAreIdentity(Recorder& r)
{
    r = {};
    r.answer = 1;
    CHECK(Event(20, nullptr) == 0);
    CHECK(Event(224, nullptr, 4) == 0);
    CHECK(Value(999, 42) == 42);
    CHECK(r.calls == 0);
}

// NOLINTNEXTLINE(cert-dcl50-cpp)
bool UnpackProbe(const ModHook& hook, std::span<std::int64_t> out, std::uint8_t* out_count, ...)
{
    std::va_list context;
    va_start(context, out_count);
    const bool ok = bof3::UnpackModHookArgs(hook, context, out, out_count);
    va_end(context);
    return ok;
}

void TestUnpackHelperAndFinders()
{
    const ModHook* damage = bof3::FindModHook(10);
    CHECK(damage != nullptr);
    if (damage != nullptr)
    {
        std::array<std::int64_t, 2> too_small{};
        CHECK(!UnpackProbe(*damage, too_small, nullptr, 1, 2, 3));
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> buf{};
        std::uint8_t count = 0U;
        CHECK(UnpackProbe(*damage, buf, &count, -42, 22, -1));
        CHECK((count == 3U && buf[0] == -42 && buf[1] == 22 && buf[2] == -1));
    }
    const ModHook* flags = bof3::FindModHook(224);
    CHECK(flags != nullptr);
    if (flags != nullptr)
    {
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> buf{};
        CHECK(!UnpackProbe(*flags, buf, nullptr, 0, 4));
    }
    CHECK((bof3::FindModFix(0) != nullptr && bof3::FindModFix(99) == nullptr));
    CHECK(bof3::FindModFeature(99) == nullptr);

    ModHook synthetic{};
    synthetic.has_range = 1U;
    synthetic.range_min = 10;
    synthetic.range_max = 500;
    synthetic.range_max_arg = 2;
    const std::array<std::int64_t, 2> short_args{99, 100};
    const bof3::ModHookRange short_range = bof3::ResolveModHookRange(synthetic, short_args);
    CHECK((short_range.low == 10 && short_range.high == 500));
    synthetic.range_max_arg = MOD_HOOK_MAX_ARGS + 1;
    const bof3::ModHookRange oob_range = bof3::ResolveModHookRange(synthetic, short_args);
    CHECK((oob_range.low == 10 && oob_range.high == 500));
    synthetic.range_max_arg = 1;
    const bof3::ModHookRange capped_range = bof3::ResolveModHookRange(synthetic, short_args);
    CHECK((capped_range.low == 10 && capped_range.high == 100));
    synthetic.has_range = 0U;
    const bof3::ModHookRange unbounded = bof3::ResolveModHookRange(synthetic, short_args);
    CHECK((unbounded.low == std::numeric_limits<std::int64_t>::min() &&
           unbounded.high == std::numeric_limits<std::int64_t>::max()));
}

void TestModAPIValidation()
{
    const ModApi valid_api{
        .magic = MOD_ABI_MAGIC,
        .version = MOD_API_VERSION,
        .min_abi_version = MOD_API_MIN_ABI_VERSION,
        .edition = MOD_EDITION_ENHANCED,
        .size = sizeof(ModApi),
    };
    CHECK(ModApiValidate(nullptr, MOD_EDITION_ENHANCED) == MOD_STATUS_NULL_ARGUMENT);
    CHECK(ModApiValidate(&valid_api, MOD_EDITION_ENHANCED) == MOD_STATUS_OK);
    ModApi bad_api = valid_api;
    bad_api.magic = 0U;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_MAGIC_MISMATCH);
    bad_api = valid_api;
    bad_api.version = MOD_API_VERSION + 1U;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.min_abi_version = 0U;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.min_abi_version = bad_api.version + 1U;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.edition = MOD_EDITION_UNKNOWN;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    bad_api = valid_api;
    bad_api.edition = MOD_EDITION_CLASSIC;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    bad_api = valid_api;
    bad_api.size = sizeof(ModApi) - 1U;
    CHECK(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_SIZE_MISMATCH);
}

void TestHostVersionAndAbsence(Recorder& r, const ModHost& host)
{
    ModHost wrong = host;
    wrong.version = MOD_HOST_VERSION + 1U;
    CHECK(!bof3::SetModHost(&wrong));
    ModHost bad_magic = host;
    bad_magic.magic = MOD_ABI_MAGIC ^ 1U;
    CHECK(ModHostValidate(&bad_magic, MOD_EDITION_ENHANCED) == MOD_STATUS_MAGIC_MISMATCH);
    CHECK(!bof3::SetModHost(&bad_magic));
    ModHost zero_min = host;
    zero_min.min_abi_version = 0U;
    CHECK(ModHostValidate(&zero_min, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    CHECK(!bof3::SetModHost(&zero_min));
    ModHost min_gt_ver = host;
    min_gt_ver.min_abi_version = min_gt_ver.version + 1U;
    CHECK(ModHostValidate(&min_gt_ver, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    CHECK(!bof3::SetModHost(&min_gt_ver));
    ModHost unknown_edition = host;
    unknown_edition.edition = MOD_EDITION_UNKNOWN;
    CHECK(ModHostValidate(&unknown_edition, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    CHECK(!bof3::SetModHost(&unknown_edition));
    ModHost wrong_edition = host;
    wrong_edition.edition = MOD_EDITION_CLASSIC;
    CHECK(ModHostValidate(&wrong_edition, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    CHECK(!bof3::SetModHost(&wrong_edition));
    ModHost truncated = host;
    truncated.size = sizeof(ModHost) - 1U;
    CHECK(ModHostValidate(&truncated, MOD_EDITION_ENHANCED) == MOD_STATUS_SIZE_MISMATCH);
    CHECK(!bof3::SetModHost(&truncated));
    CHECK(ModHostValidate(nullptr, MOD_EDITION_ENHANCED) == MOD_STATUS_NULL_ARGUMENT);
    TestModAPIValidation();
    CHECK(bof3::SetModHost(nullptr));
    CHECK((s_mod_value == nullptr && s_mod_event == nullptr && s_mod_funcs[0].callback == nullptr));
    r = {};
    r.answer = 5;
    CHECK((Value(10, 100, 3, 7, 2) == 100 && r.calls == 0));
}
}

TEST_CASE("mod_dispatch_test: typed filter, ranges, cancel, funcs, and ABI validation")
{
    Recorder recorder;
    recorder.toggle_answer = 1;
    const ModHost host{
        .magic = MOD_ABI_MAGIC,
        .version = MOD_HOST_VERSION,
        .min_abi_version = MOD_HOST_MIN_ABI_VERSION,
        .edition = MOD_EDITION_ENHANCED,
        .size = sizeof(ModHost),
        .context = &recorder,
        .filter = &Filter,
        .notify = &Notify,
        .reject = &Reject,
        .rows = nullptr,
        .reject_rows = nullptr,
        .func_call = &FuncCall,
        .toggle = &Toggle,
        .table_base = nullptr,
        .cap = nullptr,
        .overlay_dispatch = nullptr,
        .script_opcode = nullptr,
        .emi_load_entry = nullptr,
    };
    CHECK(bof3::SetModHost(&host));
    CHECK(s_mod_value != nullptr);
    CHECK(s_mod_event != nullptr);
    CHECK(s_mod_listener != nullptr);
    CHECK(bof3::FindModHook(10) != nullptr);
    CHECK(bof3::FindModHook(0) == nullptr);
    CHECK(bof3::FindModFunc(0) != nullptr);
    CHECK(bof3::FindModFix(0) != nullptr);
    TestFilterReceivesTypedArgs(recorder);
    TestOutOfRangeIsRejected(recorder);
    TestDynamicRangeFromArg(recorder);
    TestCancelOnlyWhereAllowed(recorder);
    TestFuncAndToggleDispatch(recorder);
    TestUnboundHooksAreIdentity(recorder);
    TestUnpackHelperAndFinders();

    // --vanilla completely bypasses mod dispatch, funcs, events, and toggles.
    bof3::HookSystem::SetVanillaMode(true);
    recorder = {};
    recorder.answer = 555;
    recorder.toggle_answer = 1;
    CHECK(Value(10, 100, 3, 7, 2) == 100);
    CHECK(Event(192, 5) == 0);
    std::int32_t vanilla_ret = 0;
    CHECK(Func(0, &vanilla_ret, 1, 4, 2) == 0);
    bof3::ApplyModToggles();
    CHECK(!s_mod_fixes[0]);
    CHECK(recorder.calls == 0);
    bof3::HookSystem::SetVanillaMode(false);

    TestHostVersionAndAbsence(recorder, host);
}
