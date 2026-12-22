#include "game/mod_dispatch.h"

#include "game/hooks.h"
#include "game/listener.h"
#include "game/mod_hook_table.h"

#include "base/log.h"
#include "mod/mod_api.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

namespace
{
const ModHost* s_host = nullptr;

constexpr bool AllIdsBelow(std::span<const ModHook> entries, int limit) noexcept
{
    return std::ranges::all_of(entries, [limit](const ModHook& entry)
                               { return entry.id < static_cast<std::uint16_t>(limit); });
}

constexpr int kToggleBitMaskBits = 64;
static_assert(game::kMaxHookFixId <= kToggleBitMaskBits &&
                  game::kMaxHookFeatureId <= kToggleBitMaskBits,
              "ToggleMaskState stores fix and feature flags in uint64_t bitmasks");
static_assert(AllIdsBelow(game::kModFixes, game::kMaxHookFixId),
              "generated fix id exceeds game::kMaxHookFixId");
static_assert(AllIdsBelow(game::kModFeatures, game::kMaxHookFeatureId),
              "generated feature id exceeds game::kMaxHookFeatureId");
static_assert(AllIdsBelow(game::kModFuncs, game::kMaxHookFuncId),
              "generated func id exceeds game::kMaxHookFuncId");

const ModHook* FindModEntryById(std::span<const ModHook> entries, int id) noexcept
{
    for (const ModHook& entry : entries)
    {
        if (std::cmp_equal(entry.id, id))
        {
            return &entry;
        }
    }
    return nullptr;
}

const ModHook* FindIndexedModEntry(std::span<const std::int16_t> index,
                                   std::span<const ModHook> entries, int id) noexcept
{
    if (id < 0 || static_cast<std::size_t>(id) >= index.size())
    {
        return nullptr;
    }
    const int position = index[static_cast<std::size_t>(id)];
    return position < 0 ? nullptr : &entries[static_cast<std::size_t>(position)];
}

void ApplyToggleList(const ModHost& host, std::span<const ModHook> hooks,
                     void (*setter)(int, bool) noexcept, std::string_view kind) noexcept
{
    for (const ModHook& hook : hooks)
    {
        const int state = host.toggle(host.context, &hook);
        if (state >= 0)
        {
            setter(hook.id, state != 0);
            core::Log::Debug("hooks", "mod toggle {}={} enabled={}", kind, hook.api, state != 0);
        }
    }
}
} // namespace

namespace game
{

class ModListener final : public IListener
{
public:
    std::int64_t OnHookValue(int id, std::int64_t value, std::va_list context) noexcept override
    {
        const ModHook* hook = FindModHook(id);
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> args{};
        std::uint8_t argc = 0U;
        if (s_host == nullptr || s_host->filter == nullptr || hook == nullptr ||
            hook->kind != MOD_HOOK_VALUE || !UnpackModHookArgs(*hook, context, args, &argc))
        {
            return value;
        }
        const ModHookRange range = ResolveModHookRange(*hook, std::span(args).first(argc));
        const std::int64_t result =
            s_host->filter(s_host->context, hook, value, args.data(), range.low, range.high);
        // Retail sentinels such as 0xff (no dragon form) can lie outside the writable range.
        if (result != value && (result < range.low || result > range.high))
        {
            if (s_host->reject != nullptr)
            {
                s_host->reject(s_host->context, hook, result);
            }
            return value;
        }
        return result;
    }

    int OnHookEvent(int id, std::va_list context) noexcept override
    {
        const ModHook* hook = FindModHook(id);
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS> args{};
        if (s_host == nullptr || s_host->notify == nullptr || hook == nullptr ||
            hook->kind != MOD_HOOK_EVENT || !UnpackModHookArgs(*hook, context, args))
        {
            return 0;
        }
        const int result = s_host->notify(s_host->context, hook, args.data());
        if (result != 0 && hook->cancel == 0U)
        {
            if (s_host->reject != nullptr)
            {
                s_host->reject(s_host->context, hook, result);
            }
            return 0;
        }
        return result != 0 ? 1 : 0;
    }
};

namespace
{
IListener& ModListenerInstance() noexcept
{
    static ModListener s_listener;
    return s_listener;
}

void SetAllFuncHandlers(HookFuncFn fn) noexcept
{
    for (const ModHook& func : kModFuncs)
    {
        SetHookFuncHandler(func.id, fn);
    }
}

void BindModHandlers(const ModHost* host) noexcept
{
    if (host == nullptr)
    {
        SetHookListener(HookSlot::Mod, nullptr);
        SetAllFuncHandlers(nullptr);
        SetHookTableBaseHandler(nullptr);
        SetHookCapHandler(nullptr);
        SetHookOverlayDispatchHandler(nullptr);
        SetHookScriptOpcodeHandler(nullptr);
        SetHookEmiLoadEntryHandler(nullptr);
        return;
    }
    SetHookListener(HookSlot::Mod, &ModListenerInstance());
    SetAllFuncHandlers(host->func_call != nullptr ? &ModHookFuncCall : nullptr);
    SetHookTableBaseHandler(host->table_base != nullptr ? &ModHookTableBase : nullptr);
    SetHookCapHandler(host->cap != nullptr ? &ModHookCap : nullptr);
    SetHookOverlayDispatchHandler(host->overlay_dispatch != nullptr ? &ModHookOverlayDispatch
                                                                    : nullptr);
    SetHookScriptOpcodeHandler(host->script_opcode != nullptr ? &ModHookScriptOpcode : nullptr);
    SetHookEmiLoadEntryHandler(host->emi_load_entry != nullptr ? &ModHookEmiLoadEntry : nullptr);
}
} // namespace

bool SetModHost(const ModHost* host) noexcept
{
    if (host != nullptr)
    {
        const enum ModStatus status = ModHostValidate(host, MOD_EDITION_ENHANCED);
        if (status != MOD_STATUS_OK)
        {
            core::Log::Warn(
                "hooks",
                "rejected ModHost status={} magic={:#x} version={} min_abi={} edition={} size={} "
                "(expected magic={:#x} version={} min_abi>={} edition={} size>={})",
                static_cast<int>(status), host->magic, host->version, host->min_abi_version,
                host->edition, host->size, MOD_ABI_MAGIC, MOD_HOST_VERSION,
                MOD_HOST_MIN_ABI_VERSION, static_cast<unsigned>(MOD_EDITION_ENHANCED),
                sizeof(ModHost));
            return false;
        }
    }
    s_host = host;
    if (host == nullptr)
    {
        BindModHandlers(nullptr);
        ClearModHookOverrides();
        core::Log::Debug("hooks", "uninstalled ModHost");
        return true;
    }
    ReapplyModHost();
    core::Log::Debug("hooks", "installed ModHost (hooks={} funcs={} fixes={} features={})",
                     kModHooks.size(), kModFuncs.size(), kModFixes.size(), kModFeatures.size());
    return true;
}

void ReapplyModHost() noexcept
{
    if (s_host == nullptr)
    {
        return;
    }
    BindModHandlers(s_host);
    ApplyModToggles();
}

const ModHost* InstalledModHost() noexcept
{
    return s_host;
}

const ModHook* FindModHook(int id) noexcept
{
    return FindIndexedModEntry(kModHookIndex, kModHooks, id);
}

const ModHook* FindModFunc(int id) noexcept
{
    return FindIndexedModEntry(kModFuncIndex, kModFuncs, id);
}

const ModHook* FindModFix(int id) noexcept
{
    return FindModEntryById(kModFixes, id);
}

const ModHook* FindModFeature(int id) noexcept
{
    return FindModEntryById(kModFeatures, id);
}

ModHookRange ResolveModHookRange(const ModHook& hook, std::span<const std::int64_t> args) noexcept
{
    if (hook.has_range == 0U)
    {
        return {std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()};
    }
    const std::int64_t high = (hook.range_max_arg != MOD_HOOK_NO_ARG &&
                               static_cast<std::size_t>(hook.range_max_arg) < args.size())
                                  ? std::min(hook.range_max, args[hook.range_max_arg])
                                  : hook.range_max;
    return {hook.range_min, high};
}

bool UnpackModHookArgs(const ModHook& hook, std::va_list args, std::span<std::int64_t> out,
                       std::uint8_t* out_count) noexcept
{
    const std::size_t count = hook.argc;
    if (count > out.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (hook.arg_types[i] == MOD_ARG_FLAGS)
        {
            return false;
        }
        out[i] = va_arg(args, int);
    }
    if (out_count != nullptr)
    {
        *out_count = static_cast<std::uint8_t>(count);
    }
    return true;
}

std::int64_t ModHookValue(int id, std::int64_t value, std::va_list context)
{
    return ModListenerInstance().OnHookValue(id, value, context);
}

int ModHookEvent(int id, std::va_list context)
{
    return ModListenerInstance().OnHookEvent(id, context);
}

int ModHookFuncCall(int id, std::int32_t* out_ret, std::va_list args)
{
    const ModHook* hook = FindModFunc(id);
    std::array<std::int64_t, MOD_HOOK_MAX_ARGS> unpacked{};
    if (s_host == nullptr || s_host->func_call == nullptr || hook == nullptr ||
        hook->kind != MOD_HOOK_FUNC || !UnpackModHookArgs(*hook, args, unpacked))
    {
        return 0;
    }
    return s_host->func_call(s_host->context, hook, out_ret, unpacked.data()) != 0 ? 1 : 0;
}

void* ModHookTableBase(const char* name, const volatile void* default_base)
{
    if (s_host == nullptr || s_host->table_base == nullptr || name == nullptr)
    {
        return const_cast<void*>(default_base);
    }
    if (void* redirected = s_host->table_base(s_host->context, name, default_base);
        redirected != nullptr)
    {
        return redirected;
    }
    return const_cast<void*>(default_base);
}

std::int64_t ModHookCap(const char* name, std::int64_t default_val)
{
    if (s_host == nullptr || s_host->cap == nullptr || name == nullptr)
    {
        return default_val;
    }
    return s_host->cap(s_host->context, name, default_val);
}

ModOverlayFn ModHookOverlayDispatch(int overlay_id, ModOverlayFn fn)
{
    if (s_host == nullptr || s_host->overlay_dispatch == nullptr)
    {
        return fn;
    }
    if (ModOverlayFn next = s_host->overlay_dispatch(s_host->context, overlay_id, fn);
        next != nullptr)
    {
        return next;
    }
    return fn;
}

int ModHookScriptOpcode(void* ctx, int op)
{
    if (s_host == nullptr || s_host->script_opcode == nullptr)
    {
        return 0;
    }
    return s_host->script_opcode(s_host->context, ctx, op) != 0 ? 1 : 0;
}

int ModHookEmiLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left)
{
    if (s_host == nullptr || s_host->emi_load_entry == nullptr)
    {
        return 0;
    }
    return s_host->emi_load_entry(s_host->context, load_arg, first_word, bytes_left) != 0 ? 1 : 0;
}

void ApplyModToggles() noexcept
{
    ClearModHookOverrides();
    if (s_host == nullptr || s_host->toggle == nullptr)
    {
        return;
    }
    ApplyToggleList(*s_host, kModFixes, &SetModHookFix, "fix");
    ApplyToggleList(*s_host, kModFeatures, &SetModHookFeature, "feature");
}

}
