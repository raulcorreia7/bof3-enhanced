#include "game/hooks.h"
#include "game/hooks/hook_internal.h"
#include "game/listener.h"
#include "game/mods/mod_dispatch.h"
#include "game/text_presentation.h"

#include "engine/core/log/log.h"
#include "mod/mod_api.h"
#include "sdk/hooks/bof3_hook_abi.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using bof3::detail::GenericHookEntry;
using bof3::detail::HookRegistry;
using bof3::detail::kHookSlotCount;
using bof3::detail::kKnownCapNames;
using bof3::detail::OverlayReplacement;

HookRegistry s_hooks{};
bof3::TextPresentation* s_text = nullptr;
runtime::FieldCameraHost s_field_camera_host{};
void* s_aura_host = nullptr;
EngineSubmitAuras s_aura_submit = nullptr;
EngineAuraControls s_aura_controls = nullptr;

template <bof3::HookSlot Slot>
std::int64_t ListenerValueThunk(int id, std::int64_t value, std::va_list context) noexcept
{
    bof3::IListener* listener = s_hooks.listeners[static_cast<std::size_t>(Slot)];
    return listener != nullptr ? listener->OnHookValue(id, value, context) : value;
}

template <bof3::HookSlot Slot> int ListenerEventThunk(int id, std::va_list context) noexcept
{
    bof3::IListener* listener = s_hooks.listeners[static_cast<std::size_t>(Slot)];
    return listener != nullptr ? listener->OnHookEvent(id, context) : 0;
}

struct ListenerThunkPair
{
    bof3::HookValueFn value = nullptr;
    bof3::HookEventFn event = nullptr;
};

constexpr std::array<ListenerThunkPair, kHookSlotCount> kListenerThunks{{
    {&ListenerValueThunk<bof3::HookSlot::Gameplay>, &ListenerEventThunk<bof3::HookSlot::Gameplay>},
    {&ListenerValueThunk<bof3::HookSlot::Observer>, &ListenerEventThunk<bof3::HookSlot::Observer>},
    {&ListenerValueThunk<bof3::HookSlot::Mod>, &ListenerEventThunk<bof3::HookSlot::Mod>},
    {&ListenerValueThunk<bof3::HookSlot::Sandbox>, &ListenerEventThunk<bof3::HookSlot::Sandbox>},
}};

[[nodiscard]] bool GenericEntryMatches(const GenericHookEntry& entry, const Bof3HookEvent& event,
                                       std::string_view canonical_name) noexcept
{
    if (entry.callback == nullptr)
    {
        return false;
    }
    if (entry.primitive != BOF3_HOOK_PRIMITIVE_ANY && event.primitive != BOF3_HOOK_PRIMITIVE_ANY &&
        entry.primitive != event.primitive)
    {
        return false;
    }
    if (entry.domain != BOF3_HOOK_DOMAIN_GENERIC && entry.domain != event.domain)
    {
        return false;
    }
    return entry.runtime_name.empty() || entry.runtime_name == canonical_name;
}

[[nodiscard]] Bof3HookResult InvokeGenericEntry(const GenericHookEntry& entry,
                                                const Bof3HookEvent& event,
                                                Bof3HookPayload& payload,
                                                bool event_read_only) noexcept
{
    if (event_read_only || Bof3HookIsObserver(entry.priority) != 0)
    {
        Bof3HookPayload copy = payload;
        (void)entry.callback(&event, &copy, entry.userdata);
        return BOF3_HOOK_CONTINUE;
    }
    return entry.callback(&event, &payload, entry.userdata);
}

[[nodiscard]] Bof3HookResult DispatchGenericSnapshot(const std::vector<GenericHookEntry>& snapshot,
                                                     const Bof3HookEvent& event,
                                                     std::string_view canonical,
                                                     Bof3HookPayload& payload) noexcept
{
    const bool event_read_only = event.primitive == BOF3_HOOK_PRIMITIVE_EVENT;
    const bool cancelable = (event.flags & BOF3_HOOK_FLAG_CANCELABLE) != 0U;
    Bof3HookResult outcome = BOF3_HOOK_CONTINUE;
    for (const GenericHookEntry& entry : snapshot)
    {
        if (!GenericEntryMatches(entry, event, canonical))
        {
            continue;
        }
        const Bof3HookResult res = InvokeGenericEntry(entry, event, payload, event_read_only);
        if (res == BOF3_HOOK_CANCEL && cancelable)
        {
            return BOF3_HOOK_CANCEL;
        }
        if (res == BOF3_HOOK_MODIFY)
        {
            outcome = BOF3_HOOK_MODIFY;
        }
    }
    return outcome;
}

std::uint64_t GenericRegisterThunk(void* /*registry*/,
                                   const Bof3HookRegistration* registration) noexcept
{
    return registration != nullptr ? bof3::HookSystem::RegisterRaw(*registration)
                                   : BOF3_HOOK_INVALID_HANDLE;
}

int GenericUnregisterThunk(void* /*registry*/, std::uint64_t handle) noexcept
{
    return bof3::HookSystem::Unregister(handle) ? 1 : 0;
}

Bof3HookResult GenericDispatchThunk(void* /*registry*/, const Bof3HookEvent* event,
                                    Bof3HookPayload* payload) noexcept
{
    if (event == nullptr || payload == nullptr)
    {
        return BOF3_HOOK_ERROR;
    }
    return bof3::HookSystem::DispatchGeneric(*event, *payload);
}

[[nodiscard]] int MaxToggleID(bof3::HookToggleDomain domain) noexcept
{
    return domain == bof3::HookToggleDomain::Fix ? bof3::kMaxHookFixID : bof3::kMaxHookFeatureID;
}
} // namespace

namespace bof3::detail
{

HookRegistry& ActiveHookRegistry() noexcept
{
    return s_hooks;
}

runtime::FieldCameraHost& ActiveFieldCameraHost() noexcept
{
    return s_field_camera_host;
}

std::int64_t DispatchGenericValue(int id, std::int64_t value, std::va_list args) noexcept
{
    const ModHook* hook = bof3::FindModHook(id);
    if (hook == nullptr || hook->kind != MOD_HOOK_VALUE || hook->api == nullptr)
    {
        return value;
    }
    Bof3HookPayload payload = Bof3HookMakePayload(value, hook->argc);
    if (!bof3::UnpackModHookArgs(*hook, args, payload.args, &payload.argc))
    {
        return value;
    }
    if (hook->has_range != 0U)
    {
        const bof3::ModHookRange range =
            bof3::ResolveModHookRange(*hook, std::span(payload.args).first(payload.argc));
        payload.has_range = 1U;
        payload.min_value = range.low;
        payload.max_value = range.high;
    }
    const Bof3HookEvent event =
        Bof3HookMakeEvent(hook->api, static_cast<std::uint32_t>(id), BOF3_HOOK_FLAG_INTERCEPTOR);
    const Bof3HookResult res = bof3::HookSystem::DispatchGeneric(event, payload);
    if (res != BOF3_HOOK_MODIFY)
    {
        return value;
    }
    if (payload.has_range != 0U &&
        (payload.value < payload.min_value || payload.value > payload.max_value))
    {
        return value;
    }
    return payload.value;
}

int DispatchGenericEvent(int id, std::va_list args) noexcept
{
    const ModHook* hook = bof3::FindModHook(id);
    if (hook == nullptr || hook->kind != MOD_HOOK_EVENT || hook->api == nullptr)
    {
        return 0;
    }
    Bof3HookPayload payload = Bof3HookMakePayload(0, hook->argc);
    if (!bof3::UnpackModHookArgs(*hook, args, payload.args, &payload.argc))
    {
        return 0;
    }
    const std::uint32_t flags = hook->cancel != 0U
                                    ? (BOF3_HOOK_FLAG_INTERCEPTOR | BOF3_HOOK_FLAG_CANCELABLE)
                                    : BOF3_HOOK_FLAG_EVENT;
    const Bof3HookEvent event = Bof3HookMakeEvent(hook->api, static_cast<std::uint32_t>(id), flags);
    const Bof3HookResult res = bof3::HookSystem::DispatchGeneric(event, payload);
    return (hook->cancel != 0U && res == BOF3_HOOK_CANCEL) ? 1 : 0;
}

} // namespace bof3::detail

namespace bof3
{

void HookSystem::SetVanillaMode(bool vanilla) noexcept
{
    s_hooks.vanilla = vanilla;
    core::Log::Debug("hooks", "vanilla_mode={}", vanilla);
}

bool HookSystem::IsVanillaMode() noexcept
{
    return s_hooks.vanilla;
}

void HookSystem::ResetAll() noexcept
{
    TableBases::ClearAll();
    TableCounts::ClearAll();
    Caps::ClearAll();
    ClearOverlays();
    ClearScriptOpcodes();
    ClearEmiLoadEntry();
    ClearBattleSpawn();
    ClearAllGeneric();
}

void HookSystem::SetToggle(HookToggleDomain domain, HookToggleLayer layer, int id,
                           bool enabled) noexcept
{
    s_hooks.ToggleState(domain).Set(layer, id, MaxToggleID(domain), enabled);
}

bool HookSystem::IsToggleEnabled(HookToggleDomain domain, int id) noexcept
{
    return s_hooks.ToggleState(domain).Test(id, MaxToggleID(domain));
}

void HookSystem::ClearToggles(HookToggleDomain domain) noexcept
{
    s_hooks.ToggleState(domain).ClearAll();
}

void HookSystem::ClearModToggles() noexcept
{
    s_hooks.fixes.ClearMod();
    s_hooks.features.ClearMod();
    core::Log::Debug("hooks", "cleared mod fix/feature overrides");
}

void HookSystem::BindSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    const auto index = static_cast<std::size_t>(slot);
    if (index < kHookSlotCount)
    {
        s_hooks.listeners[index] = nullptr;
    }
    s_hooks.SetSlot(slot, value, event);
}

void HookSystem::BindListener(HookSlot slot, IListener* listener) noexcept
{
    const auto index = static_cast<std::size_t>(slot);
    if (index >= kHookSlotCount)
    {
        core::Log::Warn("hooks", "ignoring out-of-range listener slot={}", index);
        return;
    }
    s_hooks.listeners[index] = nullptr;
    const auto [value_thunk, event_thunk] = kListenerThunks[index];
    s_hooks.SetSlot(slot, listener != nullptr ? value_thunk : nullptr,
                    listener != nullptr ? event_thunk : nullptr);
    s_hooks.listeners[index] = listener;
}

void HookSystem::UnbindSlot(HookSlot slot) noexcept
{
    BindSlot(slot, nullptr, nullptr);
}

void HookSystem::TableBases::Set(std::string_view name, void* base) noexcept
{
    if (base == nullptr)
    {
        s_hooks.table_bases.Clear(name);
    }
    else
    {
        s_hooks.table_bases.Set(name, base);
    }
}

void HookSystem::TableBases::Clear(std::string_view name) noexcept
{
    s_hooks.table_bases.Clear(name);
}

void HookSystem::TableBases::ClearAll() noexcept
{
    s_hooks.table_bases.ClearAll();
}

void HookSystem::TableBases::BindResolver(HookTableBaseFn fn) noexcept
{
    s_hooks.table_bases.BindResolver(fn);
}

bool HookSystem::TableBases::HasAny() noexcept
{
    return s_hooks.table_bases.HasAny();
}

void HookSystem::TableCounts::Set(std::string_view name, std::uint32_t count) noexcept
{
    s_hooks.table_counts.Set(name, count);
}

void HookSystem::TableCounts::Clear(std::string_view name) noexcept
{
    s_hooks.table_counts.Clear(name);
}

void HookSystem::TableCounts::ClearAll() noexcept
{
    s_hooks.table_counts.ClearAll();
}

std::uint32_t HookSystem::TableCounts::Get(std::string_view name,
                                           std::uint32_t default_count) noexcept
{
    if (s_hooks.vanilla || !s_hooks.table_counts.HasAny() || name.empty())
    {
        return default_count;
    }
    return s_hooks.table_counts.Find(name).value_or(default_count);
}

bool HookSystem::TableCounts::Has(std::string_view name) noexcept
{
    if (s_hooks.vanilla || !s_hooks.table_counts.HasAny() || name.empty())
    {
        return false;
    }
    return s_hooks.table_counts.Find(name).has_value();
}

bool HookSystem::TableCounts::HasAny() noexcept
{
    return s_hooks.table_counts.HasAny();
}

void HookSystem::Caps::Set(std::string_view name, std::int64_t value) noexcept
{
    s_hooks.caps.Set(name, value);
}

void HookSystem::Caps::Clear(std::string_view name) noexcept
{
    s_hooks.caps.Clear(name);
}

void HookSystem::Caps::ClearAll() noexcept
{
    s_hooks.caps.ClearAll();
}

std::int64_t HookSystem::Caps::Get(std::string_view name, std::int64_t default_val) noexcept
{
    if (s_hooks.vanilla || !s_hooks.caps.HasAny() || name.empty())
    {
        return default_val;
    }
    if (const auto val = s_hooks.caps.Find(name); val.has_value())
    {
        return *val;
    }
    if (s_hooks.caps.resolver != nullptr)
    {
        constexpr std::size_t kCapStackNameLimit = 128U;
        if (name.size() < kCapStackNameLimit)
        {
            std::array<char, kCapStackNameLimit> buf{};
            std::copy_n(name.data(), name.size(), buf.data());
            return s_hooks.caps.resolver(buf.data(), default_val);
        }
        return s_hooks.caps.resolver(std::string(name).c_str(), default_val);
    }
    return default_val;
}

void HookSystem::Caps::Visit(void* ctx, void (*cb)(void* ctx, std::string_view name,
                                                   std::int64_t value)) noexcept
{
    if (s_hooks.vanilla || !s_hooks.caps.HasAny() || cb == nullptr)
    {
        return;
    }
    for (std::size_t i = 0U; i < kKnownCapNames.size(); ++i)
    {
        if (const auto value = s_hooks.caps.known[i])
        {
            cb(ctx, kKnownCapNames[i], *value);
        }
    }
    for (const auto& entry : s_hooks.caps.custom)
    {
        cb(ctx, entry.name, entry.value);
    }
}

void HookSystem::Caps::BindResolver(HookCapFn fn) noexcept
{
    s_hooks.caps.BindResolver(fn);
}

bool HookSystem::Caps::HasAny() noexcept
{
    return s_hooks.caps.HasAny();
}

void HookSystem::BindFunc(int func_id, HookFuncFn fn) noexcept
{
    s_hooks.SetFunc(func_id, fn);
}

void HookSystem::ClearFuncs() noexcept
{
    s_hooks.ClearFuncs();
}

void HookSystem::BindOverlayDispatch(HookOverlayDispatchFn fn) noexcept
{
    s_hooks.overlays.dispatch_fn = fn;
    s_hooks.overlays.Refresh();
}

void HookSystem::RegisterOverlayReplacement(int overlay_id, HookOverlayFn target,
                                            HookOverlayFn replacement) noexcept
{
    auto& list = s_hooks.overlays.replacements;
    const auto it =
        std::ranges::find_if(list, [overlay_id, target](const OverlayReplacement& entry)
                             { return entry.overlay_id == overlay_id && entry.target == target; });
    if (replacement == nullptr)
    {
        if (it != list.end())
        {
            list.erase(it);
        }
    }
    else if (it != list.end())
    {
        it->replacement = replacement;
    }
    else
    {
        list.push_back({overlay_id, target, replacement});
    }
    s_hooks.overlays.Refresh();
}

void HookSystem::ClearOverlays() noexcept
{
    s_hooks.overlays.Clear();
}

void HookSystem::BindScriptOpcode(int op, HookScriptOpcodeFn fn) noexcept
{
    if (op < 0 || op >= kMaxScriptOpcode)
    {
        core::Log::Warn("hooks", "ignoring out-of-range script opcode={}", op);
        return;
    }
    s_hooks.script_opcodes.opcodes[static_cast<std::size_t>(op)] = fn;
    s_hooks.script_opcodes.Refresh();
}

void HookSystem::BindScriptOpcodeFallback(HookScriptOpcodeFn fn) noexcept
{
    s_hooks.script_opcodes.fallback_fn = fn;
    s_hooks.script_opcodes.Refresh();
}

void HookSystem::ClearScriptOpcodes() noexcept
{
    s_hooks.script_opcodes.Clear();
}

void HookSystem::BindEmiLoadEntry(HookEmiLoadEntryFn fn) noexcept
{
    s_hooks.emi_load_entry_fn = fn;
}

void HookSystem::ClearEmiLoadEntry() noexcept
{
    s_hooks.emi_load_entry_fn = nullptr;
}

void HookSystem::ClearBattleSpawn() noexcept
{
    s_hooks.battle_spawn = {};
}

ScopedHook HookSystem::Register(const Bof3HookRegistration& registration) noexcept
{
    return ScopedHook(RegisterRaw(registration));
}

std::uint64_t HookSystem::RegisterRaw(const Bof3HookRegistration& registration) noexcept
{
    if (registration.abi_version != BOF3_HOOK_ABI_VERSION ||
        registration.struct_size < sizeof(Bof3HookRegistration) || registration.callback == nullptr)
    {
        return BOF3_HOOK_INVALID_HANDLE;
    }
    const char* raw_name = registration.event_name != nullptr ? registration.event_name : "";
    const char* canonical = Bof3HookToRuntimeName(raw_name);
    const std::uint64_t handle = s_hooks.next_generic_handle++;
    const std::uint32_t domain = registration.domain != BOF3_HOOK_DOMAIN_GENERIC
                                     ? registration.domain
                                     : Bof3HookDomainFromName(raw_name);
    auto next = s_hooks.generic_hooks
                    ? std::make_shared<std::vector<GenericHookEntry>>(*s_hooks.generic_hooks)
                    : std::make_shared<std::vector<GenericHookEntry>>();
    next->push_back(GenericHookEntry{
        .handle = handle,
        .runtime_name = canonical != nullptr ? std::string(canonical) : std::string{},
        .primitive = registration.primitive,
        .domain = domain,
        .priority = registration.priority,
        .callback = registration.callback,
        .userdata = registration.userdata,
    });
    std::ranges::stable_sort(*next,
                             [](const GenericHookEntry& lhs, const GenericHookEntry& rhs) noexcept
                             {
                                 return lhs.priority != rhs.priority ? lhs.priority < rhs.priority
                                                                     : lhs.handle < rhs.handle;
                             });
    s_hooks.generic_hooks = std::move(next);
    return handle;
}

bool HookSystem::Unregister(std::uint64_t handle) noexcept
{
    if (handle == BOF3_HOOK_INVALID_HANDLE || !s_hooks.generic_hooks)
    {
        return false;
    }
    auto next = std::make_shared<std::vector<GenericHookEntry>>(*s_hooks.generic_hooks);
    const std::size_t removed = std::erase_if(*next, [handle](const GenericHookEntry& entry)
                                              { return entry.handle == handle; });
    if (removed == 0U)
    {
        return false;
    }
    s_hooks.generic_hooks = next->empty() ? nullptr : std::move(next);
    return true;
}

void HookSystem::ClearAllGeneric() noexcept
{
    s_hooks.generic_hooks.reset();
}

bool HookSystem::HasGeneric() noexcept
{
    return s_hooks.HasGeneric();
}

Bof3HookResult HookSystem::DispatchGeneric(const Bof3HookEvent& event,
                                           Bof3HookPayload& payload) noexcept
{
    if (s_hooks.vanilla || !s_hooks.HasGeneric() || event.abi_version != BOF3_HOOK_ABI_VERSION ||
        event.name == nullptr)
    {
        return BOF3_HOOK_CONTINUE;
    }
    const std::shared_ptr<const std::vector<GenericHookEntry>> snapshot = s_hooks.generic_hooks;
    if (!snapshot || snapshot->empty())
    {
        return BOF3_HOOK_CONTINUE;
    }
    const char* canonical_ptr = Bof3HookToRuntimeName(event.name);
    const std::string_view canonical = canonical_ptr != nullptr ? canonical_ptr : event.name;
    return DispatchGenericSnapshot(*snapshot, event, canonical, payload);
}

Bof3HookRegistryApi HookSystem::RegistryApi() noexcept
{
    return Bof3HookRegistryApi{
        .abi_version = BOF3_HOOK_ABI_VERSION,
        .struct_size = static_cast<std::uint32_t>(sizeof(Bof3HookRegistryApi)),
        .registry = nullptr,
        .register_hook = &GenericRegisterThunk,
        .unregister_hook = &GenericUnregisterThunk,
        .dispatch = &GenericDispatchThunk,
    };
}

const runtime::NativeHookSeamOps& HookSystem::NativeBindings() noexcept
{
    static const runtime::NativeHookSeamOps s_ops{
        .set_table_base =
            [](const char* name, void* base) noexcept
        {
            if (name != nullptr)
            {
                TableBases::Set(name, base);
            }
        },
        .clear_table_base =
            [](const char* name) noexcept
        {
            if (name != nullptr)
            {
                TableBases::Clear(name);
            }
        },
        .set_cap =
            [](const char* name, std::int64_t value) noexcept
        {
            if (name != nullptr)
            {
                Caps::Set(name, value);
            }
        },
        .clear_cap =
            [](const char* name) noexcept
        {
            if (name != nullptr)
            {
                Caps::Clear(name);
            }
        },
        .set_overlay_dispatch = &BindOverlayDispatch,
        .register_overlay_replacement = &RegisterOverlayReplacement,
        .register_script_opcode = &BindScriptOpcode,
        .set_script_opcode_handler = &BindScriptOpcodeFallback,
        .set_emi_load_entry = &BindEmiLoadEntry,
    };
    return s_ops;
}

void HookSystem::SetFieldCameraHost(runtime::FieldCameraHost host) noexcept
{
    s_field_camera_host = host;
}

void HookSystem::SetAuraHost(void* host, EngineSubmitAuras submit,
                             EngineAuraControls controls) noexcept
{
    s_aura_host = host;
    s_aura_submit = submit;
    s_aura_controls = controls;
}

std::uint32_t HookSystem::AuraControls() noexcept
{
    return s_aura_controls ? s_aura_controls(s_aura_host) : 0U;
}

std::pair<void*, EngineSubmitAuras> HookSystem::AuraHost() noexcept
{
    return {s_aura_host, s_aura_submit};
}

void HookSystem::SetTextPresentation(TextPresentation* presentation) noexcept
{
    s_text = presentation;
}

TextPresentation* HookSystem::ActiveTextPresentation() noexcept
{
    return s_hooks.vanilla ? nullptr : s_text;
}

} // namespace bof3
