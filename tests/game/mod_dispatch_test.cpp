#include "game/hooks.h"
#include "game/listener.h"
#include "game/mod_dispatch.h"

#include "../suite.h"
#include "mod/mod_api.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>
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
}

namespace bof3
{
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
void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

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
    Check(Value(10, 100, 3, 7, 2) == 250);
    Check(r.calls == 1 && r.value == 100);
    Check(r.hook->arg_types[0] == MOD_ARG_BATTLER && r.hook->arg_types[2] == MOD_ARG_ELEMENT);
    Check(r.args[0] == 3 && r.args[1] == 7 && r.args[2] == 2);
}

void TestOutOfRangeIsRejected(Recorder& r)
{
    r = {};
    r.answer = 10000;
    Check(Value(10, 100, 3, 7, 2) == 100);
    Check(r.rejects == 1);
}

void TestDynamicRangeFromArg(Recorder& r)
{
    r = {};
    r.answer = 3;
    Check(Value(230, 0, 3) == 3);
    Check(r.low == 0 && r.high == 3);
    r.answer = 4;
    Check(Value(230, 0, 3) == 0 && r.rejects == 1);
    r.answer = 255;
    Check(Value(230, 255, 3) == 255 && r.rejects == 1);
    Check(Value(230, 0, 3) == 0 && r.rejects == 2);
}

void TestCancelOnlyWhereAllowed(Recorder& r)
{
    r = {};
    r.answer = 1;
    Check(Event(192, 5) == 1 && r.args[0] == 5);
    Check(Event(22) == 0 && r.rejects == 1);
}

void TestFuncAndToggleDispatch(Recorder& r)
{
    r = {};
    r.answer = 777;
    std::int32_t ret = 0;
    Check(s_mod_funcs[0].callback == &bof3::ModHookFuncCall);
    Check(Func(0, &ret, 1, 4, 2) == 1 && ret == 777);
    Check(r.calls == 1 && r.args[0] == 1 && r.args[1] == 4 && r.args[2] == 2);
    r.answer = 0;
    Check(Func(0, &ret, 1, 4, 2) == 0);
    Check(s_mod_fixes[0]);
    r.toggle_answer = 0;
    bof3::ApplyModToggles();
    Check(!s_mod_fixes[0]);
}

void TestUnboundHooksAreIdentity(Recorder& r)
{
    r = {};
    r.answer = 1;
    Check(Event(20, nullptr) == 0);
    Check(Event(224, nullptr, 4) == 0);
    Check(Value(999, 42) == 42);
    Check(r.calls == 0);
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
    Check(damage != nullptr);
    if (damage != nullptr)
    {
        std::array<std::int64_t, 2> too_small{};
        Check(!UnpackProbe(*damage, too_small, nullptr, 1, 2, 3));
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> buf{};
        std::uint8_t count = 0U;
        Check(UnpackProbe(*damage, buf, &count, -42, 22, -1));
        Check(count == 3U && buf[0] == -42 && buf[1] == 22 && buf[2] == -1);
    }
    const ModHook* flags = bof3::FindModHook(224);
    Check(flags != nullptr);
    if (flags != nullptr)
    {
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> buf{};
        Check(!UnpackProbe(*flags, buf, nullptr, 0, 4));
    }
    Check(bof3::FindModFix(0) != nullptr && bof3::FindModFix(99) == nullptr);
    Check(bof3::FindModFeature(99) == nullptr);

    ModHook synthetic{};
    synthetic.has_range = 1U;
    synthetic.range_min = 10;
    synthetic.range_max = 500;
    synthetic.range_max_arg = 2;
    const std::array<std::int64_t, 2> short_args{99, 100};
    const bof3::ModHookRange short_range = bof3::ResolveModHookRange(synthetic, short_args);
    Check(short_range.low == 10 && short_range.high == 500);
    synthetic.range_max_arg = MOD_HOOK_MAX_ARGS + 1;
    const bof3::ModHookRange oob_range = bof3::ResolveModHookRange(synthetic, short_args);
    Check(oob_range.low == 10 && oob_range.high == 500);
    synthetic.range_max_arg = 1;
    const bof3::ModHookRange capped_range = bof3::ResolveModHookRange(synthetic, short_args);
    Check(capped_range.low == 10 && capped_range.high == 100);
    synthetic.has_range = 0U;
    const bof3::ModHookRange unbounded = bof3::ResolveModHookRange(synthetic, short_args);
    Check(unbounded.low == std::numeric_limits<std::int64_t>::min() &&
          unbounded.high == std::numeric_limits<std::int64_t>::max());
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
    Check(ModApiValidate(nullptr, MOD_EDITION_ENHANCED) == MOD_STATUS_NULL_ARGUMENT);
    Check(ModApiValidate(&valid_api, MOD_EDITION_ENHANCED) == MOD_STATUS_OK);
    ModApi bad_api = valid_api;
    bad_api.magic = 0U;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_MAGIC_MISMATCH);
    bad_api = valid_api;
    bad_api.version = MOD_API_VERSION + 1U;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.min_abi_version = 0U;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.min_abi_version = bad_api.version + 1U;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    bad_api = valid_api;
    bad_api.edition = MOD_EDITION_UNKNOWN;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    bad_api = valid_api;
    bad_api.edition = MOD_EDITION_CLASSIC;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    bad_api = valid_api;
    bad_api.size = sizeof(ModApi) - 1U;
    Check(ModApiValidate(&bad_api, MOD_EDITION_ENHANCED) == MOD_STATUS_SIZE_MISMATCH);
}

void TestHostVersionAndAbsence(Recorder& r, const ModHost& host)
{
    ModHost wrong = host;
    wrong.version = MOD_HOST_VERSION + 1U;
    Check(!bof3::SetModHost(&wrong));
    ModHost bad_magic = host;
    bad_magic.magic = MOD_ABI_MAGIC ^ 1U;
    Check(ModHostValidate(&bad_magic, MOD_EDITION_ENHANCED) == MOD_STATUS_MAGIC_MISMATCH);
    Check(!bof3::SetModHost(&bad_magic));
    ModHost zero_min = host;
    zero_min.min_abi_version = 0U;
    Check(ModHostValidate(&zero_min, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    Check(!bof3::SetModHost(&zero_min));
    ModHost min_gt_ver = host;
    min_gt_ver.min_abi_version = min_gt_ver.version + 1U;
    Check(ModHostValidate(&min_gt_ver, MOD_EDITION_ENHANCED) == MOD_STATUS_ABI_MISMATCH);
    Check(!bof3::SetModHost(&min_gt_ver));
    ModHost unknown_edition = host;
    unknown_edition.edition = MOD_EDITION_UNKNOWN;
    Check(ModHostValidate(&unknown_edition, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    Check(!bof3::SetModHost(&unknown_edition));
    ModHost wrong_edition = host;
    wrong_edition.edition = MOD_EDITION_CLASSIC;
    Check(ModHostValidate(&wrong_edition, MOD_EDITION_ENHANCED) == MOD_STATUS_EDITION_MISMATCH);
    Check(!bof3::SetModHost(&wrong_edition));
    ModHost truncated = host;
    truncated.size = sizeof(ModHost) - 1U;
    Check(ModHostValidate(&truncated, MOD_EDITION_ENHANCED) == MOD_STATUS_SIZE_MISMATCH);
    Check(!bof3::SetModHost(&truncated));
    Check(ModHostValidate(nullptr, MOD_EDITION_ENHANCED) == MOD_STATUS_NULL_ARGUMENT);
    TestModAPIValidation();
    Check(bof3::SetModHost(nullptr));
    Check(s_mod_value == nullptr && s_mod_event == nullptr && s_mod_funcs[0].callback == nullptr);
    r = {};
    r.answer = 5;
    Check(Value(10, 100, 3, 7, 2) == 100 && r.calls == 0);
}
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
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
    Check(bof3::SetModHost(&host));
    Check(s_mod_value != nullptr && s_mod_event != nullptr && s_mod_listener != nullptr);
    Check(bof3::FindModHook(10) != nullptr && bof3::FindModHook(0) == nullptr);
    Check(bof3::FindModFunc(0) != nullptr && bof3::FindModFix(0) != nullptr);
    TestFilterReceivesTypedArgs(recorder);
    TestOutOfRangeIsRejected(recorder);
    TestDynamicRangeFromArg(recorder);
    TestCancelOnlyWhereAllowed(recorder);
    TestFuncAndToggleDispatch(recorder);
    TestUnboundHooksAreIdentity(recorder);
    TestUnpackHelperAndFinders();
    TestHostVersionAndAbsence(recorder, host);
    return 0;
}

const test_suite::Entry kEntry{"mod_dispatch_test", RunTest};

} // namespace
