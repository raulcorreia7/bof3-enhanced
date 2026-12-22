#include "game/hooks.h"

#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"
#include "console/psyq/libgte.h"
#include "game/camera_history.h"
#include "game/emi.h"
#include "game/extended_state.h"
#include "game/field_camera.h"
#include "game/listener.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"
#include "game/text/text_service.h"

#include "api/hooks/bof3_hook_abi.h"
#include "base/log.h"
#include "base/os.h"
#include "hooks/mods.h"
#include "mod/mod_api.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/machine.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
constexpr std::size_t kHookSlotCount = static_cast<std::size_t>(bof3::HookSlot::Count);
constexpr std::array<std::size_t, kHookSlotCount> kDispatchOrder{
    static_cast<std::size_t>(bof3::HookSlot::Mod),
    static_cast<std::size_t>(bof3::HookSlot::Gameplay),
    static_cast<std::size_t>(bof3::HookSlot::Observer),
};

struct ValueSlot
{
    bof3::HookValueFn fn = nullptr;
};

struct EventSlot
{
    bof3::HookEventFn fn = nullptr;
};

struct FuncSlot
{
    bof3::HookFuncFn fn = nullptr;
};

constexpr int kToggleBitMaskBits = 64;
static_assert(bof3::kMaxHookFixID <= kToggleBitMaskBits &&
                  bof3::kMaxHookFeatureID <= kToggleBitMaskBits,
              "ToggleMaskState stores fix and feature flags in uint64_t bitmasks");

struct ToggleMaskState
{
    std::uint64_t user_mask = 0U;
    std::uint64_t mod_set_mask = 0U;
    std::uint64_t mod_val_mask = 0U;

    [[nodiscard]] static constexpr std::uint64_t TryBit(int id, int max_id) noexcept
    {
        return (id >= 0 && id < max_id) ? (std::uint64_t{1U} << static_cast<unsigned>(id)) : 0U;
    }

    void SetUser(int id, int max_id, bool enabled) noexcept
    {
        const std::uint64_t bit = TryBit(id, max_id);
        if (bit == 0U)
        {
            core::Log::Warn("hooks", "ignoring out-of-range user toggle id={}", id);
            return;
        }
        user_mask = enabled ? (user_mask | bit) : (user_mask & ~bit);
    }

    void SetMod(int id, int max_id, bool enabled) noexcept
    {
        const std::uint64_t bit = TryBit(id, max_id);
        if (bit == 0U)
        {
            core::Log::Warn("hooks", "ignoring out-of-range mod toggle id={}", id);
            return;
        }
        mod_set_mask |= bit;
        mod_val_mask = enabled ? (mod_val_mask | bit) : (mod_val_mask & ~bit);
    }

    void ClearAll() noexcept
    {
        user_mask = 0U;
        mod_set_mask = 0U;
        mod_val_mask = 0U;
    }

    void ClearMod() noexcept
    {
        mod_set_mask = 0U;
        mod_val_mask = 0U;
    }

    [[nodiscard]] bool Test(int id, int max_id) const noexcept
    {
        const std::uint64_t bit = TryBit(id, max_id);
        if (bit == 0U)
        {
            return false;
        }
        const std::uint64_t effective = (user_mask & ~mod_set_mask) | (mod_val_mask & mod_set_mask);
        return (effective & bit) != 0U;
    }
};

struct OverlayReplacement
{
    int overlay_id = -1;
    bof3::HookOverlayFn target = nullptr;
    bof3::HookOverlayFn replacement = nullptr;
};

struct GenericHookEntry
{
    std::uint64_t handle = BOF3_HOOK_INVALID_HANDLE;
    std::string runtime_name;
    std::uint32_t primitive = BOF3_HOOK_PRIMITIVE_ANY;
    std::uint32_t domain = BOF3_HOOK_DOMAIN_GENERIC;
    std::int32_t priority = BOF3_HOOK_PRIORITY_BEHAVIOR_MOD;
    Bof3HookCallbackFn callback = nullptr;
    void* userdata = nullptr;
};

constexpr std::array<std::string_view, 9> kKnownCapNames{
    "ap", "damage", "enemy_level", "exp", "hp", "level", "stack", "stat", "zenny",
};

template <std::size_t N>
[[nodiscard]] int FindKnownNameIndex(const std::array<std::string_view, N>& names,
                                     std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < N; ++i)
    {
        if (names[i] == name)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

template <typename Value, std::size_t N> struct NamedOverrideStore
{
    struct CustomEntry
    {
        std::string name;
        Value value{};
    };

    const std::array<std::string_view, N>* known_names = nullptr;
    std::array<std::optional<Value>, N> known{};
    std::vector<CustomEntry> custom;

    explicit NamedOverrideStore(const std::array<std::string_view, N>& names) noexcept
        : known_names(&names)
    {
    }

    void Set(std::string_view name, Value value) noexcept
    {
        if (name.empty())
        {
            return;
        }
        if (const int idx = FindKnownNameIndex(*known_names, name); idx >= 0)
        {
            known[static_cast<std::size_t>(idx)] = value;
            return;
        }
        const auto it = std::ranges::find(custom, name, &CustomEntry::name);
        if (it != custom.end())
        {
            it->value = value;
        }
        else
        {
            custom.push_back({std::string(name), value});
        }
    }

    void Clear(std::string_view name) noexcept
    {
        if (name.empty())
        {
            return;
        }
        if (const int idx = FindKnownNameIndex(*known_names, name); idx >= 0)
        {
            known[static_cast<std::size_t>(idx)].reset();
            return;
        }
        std::erase_if(custom, [name](const CustomEntry& entry) { return entry.name == name; });
    }

    void ClearAll() noexcept
    {
        known.fill(std::nullopt);
        custom.clear();
    }

    [[nodiscard]] std::optional<Value> Find(std::string_view name) const noexcept
    {
        if (const int idx = FindKnownNameIndex(*known_names, name); idx >= 0)
        {
            return known[static_cast<std::size_t>(idx)];
        }
        if (custom.empty())
        {
            return std::nullopt;
        }
        const auto it = std::ranges::find(custom, name, &CustomEntry::name);
        return it != custom.end() ? std::optional<Value>(it->value) : std::nullopt;
    }

    [[nodiscard]] bool AnyActive() const noexcept
    {
        return !custom.empty() ||
               std::ranges::any_of(known, [](const auto& v) { return v.has_value(); });
    }
};

// Decomp tables are declared const/volatile in headers; host callers treat redirected bases as
// void*.
[[nodiscard]] void* ToMutableTableBase(const volatile void* ptr) noexcept
{
    return const_cast<void*>(ptr);
}

using BattleInitEnemyFn = void (*)(std::uint8_t enemy_slot, std::uint16_t enemy_index,
                                   std::int32_t x, std::int32_t y);

struct BattleSpawnBinding
{
    BattleInitEnemyFn spawn_enemy = nullptr;
    std::uint8_t* enemy_count = nullptr;
    std::uint8_t* living_count = nullptr;
    std::uint32_t max_slots = 0U;
};

struct HookRegistry
{
    bof3::HookTableBaseFn table_base_fn = nullptr;
    bof3::HookCapFn cap_fn = nullptr;
    bof3::HookOverlayDispatchFn overlay_dispatch_fn = nullptr;
    bof3::HookScriptOpcodeFn script_opcode_fn = nullptr;
    bof3::HookEmiLoadEntryFn emi_load_entry_fn = nullptr;
    BattleSpawnBinding battle_spawn{};
    ToggleMaskState fixes{};
    ToggleMaskState features{};
    std::array<ValueSlot, kHookSlotCount> values{};
    std::array<EventSlot, kHookSlotCount> events{};
    std::array<bof3::IListener*, kHookSlotCount> listeners{};
    NamedOverrideStore<void*, bof3::kModBaseKeys.size()> table_bases{bof3::kModBaseKeys};
    NamedOverrideStore<std::uint32_t, bof3::kModBaseKeys.size()> table_counts{bof3::kModBaseKeys};
    NamedOverrideStore<std::int64_t, kKnownCapNames.size()> caps{kKnownCapNames};
    std::vector<OverlayReplacement> overlay_replacements;
    std::shared_ptr<const std::vector<GenericHookEntry>> generic_hooks;
    std::uint64_t next_generic_handle = 1U;
    std::array<FuncSlot, static_cast<std::size_t>(bof3::kMaxHookFuncID)> funcs{};
    std::array<bof3::HookScriptOpcodeFn, static_cast<std::size_t>(bof3::kMaxScriptOpcode)>
        script_opcodes{};
    std::array<bool, static_cast<std::size_t>(bof3::kMaxHookFuncID)> in_func{};
    bool vanilla = false;
    std::uint8_t active_value_mask = 0U;
    std::uint8_t active_event_mask = 0U;
    bool has_table_base_hooks = false;
    bool has_table_count_hooks = false;
    bool has_cap_hooks = false;
    bool has_overlay_hooks = false;
    bool has_script_opcode_hooks = false;
    bool has_generic_hooks = false;

    void RefreshTableBaseFlag() noexcept
    {
        has_table_base_hooks = table_base_fn != nullptr || table_bases.AnyActive();
    }

    void RefreshTableCountFlag() noexcept { has_table_count_hooks = table_counts.AnyActive(); }

    void RefreshCapFlag() noexcept { has_cap_hooks = cap_fn != nullptr || caps.AnyActive(); }

    void RefreshOverlayFlag() noexcept
    {
        has_overlay_hooks = overlay_dispatch_fn != nullptr || !overlay_replacements.empty();
    }

    void RefreshScriptOpcodeFlag() noexcept
    {
        has_script_opcode_hooks =
            script_opcode_fn != nullptr ||
            std::ranges::any_of(script_opcodes, [](auto fn) { return fn != nullptr; });
    }

    void SetSlot(bof3::HookSlot slot, bof3::HookValueFn value, bof3::HookEventFn event) noexcept
    {
        const auto index = static_cast<std::size_t>(slot);
        if (index >= kHookSlotCount)
        {
            core::Log::Warn("hooks", "ignoring out-of-range hook slot={}", index);
            return;
        }
        const auto bit = static_cast<std::uint8_t>(1U << index);
        values[index].fn = value;
        events[index].fn = event;
        active_value_mask = value != nullptr ? static_cast<std::uint8_t>(active_value_mask | bit)
                                             : static_cast<std::uint8_t>(active_value_mask & ~bit);
        active_event_mask = event != nullptr ? static_cast<std::uint8_t>(active_event_mask | bit)
                                             : static_cast<std::uint8_t>(active_event_mask & ~bit);
        core::Log::Debug("hooks", "slot={} value={} event={}", index, value != nullptr,
                         event != nullptr);
    }

    void SetFunc(int func_id, bof3::HookFuncFn fn) noexcept
    {
        if (func_id < 0 || func_id >= bof3::kMaxHookFuncID)
        {
            core::Log::Warn("hooks", "ignoring out-of-range func hook id={}", func_id);
            return;
        }
        funcs[static_cast<std::size_t>(func_id)].fn = fn;
        core::Log::Debug("hooks", "func_id={} bound={}", func_id, fn != nullptr);
    }

    void ClearFuncs() noexcept
    {
        funcs.fill(FuncSlot{});
        in_func.fill(false);
    }
};

HookRegistry s_hooks{};
bof3::TextPresentation* s_text = nullptr;
bof3::CameraHistory s_camera;
runtime::FieldCameraHost s_field_camera_host{};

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
}};

bool TraceCamera()
{
    const char* value = core::GetEnv("ENHANCED_CAMERA_TRACE");
    return value != nullptr && std::string_view(value) == "1";
}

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

[[nodiscard]] std::int64_t DispatchGenericValue(int id, std::int64_t value,
                                                std::va_list args) noexcept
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
    const Bof3HookResult res = bof3::DispatchGenericHook(event, payload);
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

[[nodiscard]] int DispatchGenericEvent(int id, std::va_list args) noexcept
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
    const Bof3HookResult res = bof3::DispatchGenericHook(event, payload);
    return (hook->cancel != 0U && res == BOF3_HOOK_CANCEL) ? 1 : 0;
}

std::uint64_t GenericRegisterThunk(void* /*registry*/,
                                   const Bof3HookRegistration* registration) noexcept
{
    return registration != nullptr ? bof3::RegisterGenericHook(*registration)
                                   : BOF3_HOOK_INVALID_HANDLE;
}

int GenericUnregisterThunk(void* /*registry*/, std::uint64_t handle) noexcept
{
    return bof3::UnregisterGenericHook(handle) ? 1 : 0;
}

Bof3HookResult GenericDispatchThunk(void* /*registry*/, const Bof3HookEvent* event,
                                    Bof3HookPayload* payload) noexcept
{
    if (event == nullptr || payload == nullptr)
    {
        return BOF3_HOOK_ERROR;
    }
    return bof3::DispatchGenericHook(*event, *payload);
}
}

namespace bof3
{

void SetVanillaMode(bool vanilla) noexcept
{
    s_hooks.vanilla = vanilla;
    core::Log::Debug("hooks", "vanilla_mode={}", vanilla);
}

bool IsVanillaMode() noexcept
{
    return s_hooks.vanilla;
}

void SetTextPresentation(TextPresentation* presentation) noexcept
{
    s_text = presentation;
}

void SetHookFix(int fix_id, bool enabled) noexcept
{
    s_hooks.fixes.SetUser(fix_id, kMaxHookFixID, enabled);
    core::Log::Debug("hooks", "fix id={} user_enabled={}", fix_id, enabled);
}

void SetModHookFix(int fix_id, bool enabled) noexcept
{
    s_hooks.fixes.SetMod(fix_id, kMaxHookFixID, enabled);
    core::Log::Debug("hooks", "fix id={} mod_enabled={}", fix_id, enabled);
}

void ClearAllHookFixes() noexcept
{
    s_hooks.fixes.ClearAll();
}

void SetHookFeature(int feature_id, bool enabled) noexcept
{
    s_hooks.features.SetUser(feature_id, kMaxHookFeatureID, enabled);
    core::Log::Debug("hooks", "feature id={} user_enabled={}", feature_id, enabled);
}

void SetModHookFeature(int feature_id, bool enabled) noexcept
{
    s_hooks.features.SetMod(feature_id, kMaxHookFeatureID, enabled);
    core::Log::Debug("hooks", "feature id={} mod_enabled={}", feature_id, enabled);
}

void ClearAllHookFeatures() noexcept
{
    s_hooks.features.ClearAll();
}

void ClearModHookOverrides() noexcept
{
    s_hooks.fixes.ClearMod();
    s_hooks.features.ClearMod();
    core::Log::Debug("hooks", "cleared mod fix/feature overrides");
}

void SetItemRollbackFix(bool enabled) noexcept
{
    SetHookFix(kHookFixItemRollback, enabled);
}

void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    const auto index = static_cast<std::size_t>(slot);
    if (index < kHookSlotCount)
    {
        s_hooks.listeners[index] = nullptr;
    }
    s_hooks.SetSlot(slot, value, event);
}

void SetHookListener(HookSlot slot, IListener* listener) noexcept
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

void SetHookHandlers(HookValueFn value, HookEventFn event) noexcept
{
    SetHookSlot(HookSlot::Gameplay, value, event);
}

void SetHookFuncHandler(int func_id, HookFuncFn fn) noexcept
{
    s_hooks.SetFunc(func_id, fn);
}

void ClearAllHookFuncs() noexcept
{
    s_hooks.ClearFuncs();
}

void SetHookTableBase(std::string_view name, void* base) noexcept
{
    if (base == nullptr)
    {
        s_hooks.table_bases.Clear(name);
    }
    else
    {
        s_hooks.table_bases.Set(name, base);
    }
    s_hooks.RefreshTableBaseFlag();
}

void ClearHookTableBase(std::string_view name) noexcept
{
    SetHookTableBase(name, nullptr);
}

void ClearAllHookTableBases() noexcept
{
    s_hooks.table_bases.ClearAll();
    s_hooks.table_base_fn = nullptr;
    s_hooks.has_table_base_hooks = false;
}

void SetHookTableBaseHandler(HookTableBaseFn fn) noexcept
{
    s_hooks.table_base_fn = fn;
    s_hooks.RefreshTableBaseFlag();
}

void SetHookTableCount(std::string_view name, std::uint32_t count) noexcept
{
    s_hooks.table_counts.Set(name, count);
    s_hooks.RefreshTableCountFlag();
}

void ClearHookTableCount(std::string_view name) noexcept
{
    s_hooks.table_counts.Clear(name);
    s_hooks.RefreshTableCountFlag();
}

void ClearAllHookTableCounts() noexcept
{
    s_hooks.table_counts.ClearAll();
    s_hooks.has_table_count_hooks = false;
}

std::uint32_t GetHookTableCount(std::string_view name, std::uint32_t default_count) noexcept
{
    if (s_hooks.vanilla || !s_hooks.has_table_count_hooks || name.empty())
    {
        return default_count;
    }
    return s_hooks.table_counts.Find(name).value_or(default_count);
}

bool HasHookTableCount(std::string_view name) noexcept
{
    if (s_hooks.vanilla || !s_hooks.has_table_count_hooks || name.empty())
    {
        return false;
    }
    return s_hooks.table_counts.Find(name).has_value();
}

void SetHookCap(std::string_view name, std::int64_t value) noexcept
{
    s_hooks.caps.Set(name, value);
    s_hooks.RefreshCapFlag();
}

void ClearHookCap(std::string_view name) noexcept
{
    s_hooks.caps.Clear(name);
    s_hooks.RefreshCapFlag();
}

void ClearAllHookCaps() noexcept
{
    s_hooks.caps.ClearAll();
    s_hooks.cap_fn = nullptr;
    s_hooks.has_cap_hooks = false;
}

std::int64_t GetHookCap(std::string_view name, std::int64_t default_val) noexcept
{
    if (s_hooks.vanilla || !s_hooks.has_cap_hooks || name.empty())
    {
        return default_val;
    }
    if (const auto val = s_hooks.caps.Find(name); val.has_value())
    {
        return *val;
    }
    if (s_hooks.cap_fn != nullptr)
    {
        constexpr std::size_t kCapStackNameLimit = 128U;
        if (name.size() < kCapStackNameLimit)
        {
            std::array<char, kCapStackNameLimit> buf{};
            std::copy_n(name.data(), name.size(), buf.data());
            return s_hooks.cap_fn(buf.data(), default_val);
        }
        return s_hooks.cap_fn(std::string(name).c_str(), default_val);
    }
    return default_val;
}

void VisitHookCaps(void* ctx,
                   void (*cb)(void* ctx, std::string_view name, std::int64_t value)) noexcept
{
    if (s_hooks.vanilla || !s_hooks.has_cap_hooks || cb == nullptr)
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

void SetHookCapHandler(HookCapFn fn) noexcept
{
    s_hooks.cap_fn = fn;
    s_hooks.RefreshCapFlag();
}

void SetHookOverlayDispatchHandler(HookOverlayDispatchFn fn) noexcept
{
    s_hooks.overlay_dispatch_fn = fn;
    s_hooks.RefreshOverlayFlag();
}

void RegisterOverlayReplacement(int overlay_id, HookOverlayFn target,
                                HookOverlayFn replacement) noexcept
{
    const auto it = std::ranges::find_if(
        s_hooks.overlay_replacements, [overlay_id, target](const OverlayReplacement& entry)
        { return entry.overlay_id == overlay_id && entry.target == target; });
    if (replacement == nullptr)
    {
        if (it != s_hooks.overlay_replacements.end())
        {
            s_hooks.overlay_replacements.erase(it);
        }
    }
    else if (it != s_hooks.overlay_replacements.end())
    {
        it->replacement = replacement;
    }
    else
    {
        s_hooks.overlay_replacements.push_back({overlay_id, target, replacement});
    }
    s_hooks.RefreshOverlayFlag();
}

void ClearAllOverlayHooks() noexcept
{
    s_hooks.overlay_replacements.clear();
    s_hooks.overlay_dispatch_fn = nullptr;
    s_hooks.has_overlay_hooks = false;
}

void RegisterScriptOpcode(int op, HookScriptOpcodeFn fn) noexcept
{
    if (op < 0 || op >= kMaxScriptOpcode)
    {
        core::Log::Warn("hooks", "ignoring out-of-range script opcode={}", op);
        return;
    }
    s_hooks.script_opcodes[static_cast<std::size_t>(op)] = fn;
    s_hooks.RefreshScriptOpcodeFlag();
}

void SetHookScriptOpcodeHandler(HookScriptOpcodeFn fn) noexcept
{
    s_hooks.script_opcode_fn = fn;
    s_hooks.RefreshScriptOpcodeFlag();
}

void ClearAllScriptOpcodeHooks() noexcept
{
    s_hooks.script_opcodes.fill(nullptr);
    s_hooks.script_opcode_fn = nullptr;
    s_hooks.has_script_opcode_hooks = false;
}

void SetHookEmiLoadEntryHandler(HookEmiLoadEntryFn fn) noexcept
{
    s_hooks.emi_load_entry_fn = fn;
}

void ClearHookEmiLoadEntryHandler() noexcept
{
    s_hooks.emi_load_entry_fn = nullptr;
}

void ClearBattleSpawnBinding() noexcept
{
    s_hooks.battle_spawn = {};
}

void ClearAllUnblockHooks() noexcept
{
    ClearAllHookTableBases();
    ClearAllHookTableCounts();
    ClearAllHookCaps();
    ClearAllOverlayHooks();
    ClearAllScriptOpcodeHooks();
    ClearHookEmiLoadEntryHandler();
    ClearBattleSpawnBinding();
    ClearAllGenericHooks();
}

std::uint64_t RegisterGenericHook(const Bof3HookRegistration& registration) noexcept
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
    s_hooks.has_generic_hooks = true;
    return handle;
}

bool UnregisterGenericHook(std::uint64_t handle) noexcept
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
    s_hooks.has_generic_hooks = !next->empty();
    s_hooks.generic_hooks = next->empty() ? nullptr : std::move(next);
    return true;
}

void ClearAllGenericHooks() noexcept
{
    s_hooks.generic_hooks.reset();
    s_hooks.has_generic_hooks = false;
}

bool HasGenericHooks() noexcept
{
    return s_hooks.has_generic_hooks;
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

Bof3HookResult DispatchGenericHook(const Bof3HookEvent& event, Bof3HookPayload& payload) noexcept
{
    if (s_hooks.vanilla || !s_hooks.has_generic_hooks ||
        event.abi_version != BOF3_HOOK_ABI_VERSION || event.name == nullptr)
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

Bof3HookRegistryApi GenericHookRegistryAPI() noexcept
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

const runtime::NativeHookSeamOps& NativeHookBindings() noexcept
{
    static const runtime::NativeHookSeamOps s_ops{
        .set_table_base =
            [](const char* name, void* base) noexcept
        {
            if (name != nullptr)
            {
                SetHookTableBase(name, base);
            }
        },
        .clear_table_base =
            [](const char* name) noexcept
        {
            if (name != nullptr)
            {
                ClearHookTableBase(name);
            }
        },
        .set_cap =
            [](const char* name, std::int64_t value) noexcept
        {
            if (name != nullptr)
            {
                SetHookCap(name, value);
            }
        },
        .clear_cap =
            [](const char* name) noexcept
        {
            if (name != nullptr)
            {
                ClearHookCap(name);
            }
        },
        .set_overlay_dispatch = &SetHookOverlayDispatchHandler,
        .register_overlay_replacement = &RegisterOverlayReplacement,
        .register_script_opcode = &RegisterScriptOpcode,
        .set_script_opcode_handler = &SetHookScriptOpcodeHandler,
        .set_emi_load_entry = &SetHookEmiLoadEntryHandler,
    };
    return s_ops;
}

void SetFieldCameraHost(runtime::FieldCameraHost host) noexcept
{
    s_field_camera_host = host;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_HookFix(int id)
    {
        return s_hooks.fixes.Test(id, bof3::kMaxHookFixID) ? 1 : 0;
    }

    int Port_HookFeature(int id)
    {
        return s_hooks.features.Test(id, bof3::kMaxHookFeatureID) ? 1 : 0;
    }

    static bool CanPollBattleSpawns() noexcept
    {
        return !s_hooks.vanilla && s_hooks.battle_spawn.spawn_enemy != nullptr &&
               s_hooks.battle_spawn.enemy_count != nullptr &&
               s_hooks.battle_spawn.living_count != nullptr;
    }

    static void ExecuteBattleSpawn(bof3::ExtendedState& ext, const bof3::EnemySpawnRequest& req,
                                   std::uint32_t current) noexcept
    {
        std::uint32_t slot = current;
        if (req.slot >= 0 && std::cmp_less(req.slot, s_hooks.battle_spawn.max_slots))
        {
            slot = static_cast<std::uint32_t>(req.slot);
        }
        if (req.has_scale)
        {
            ext.SetEnemyScale(req.enemy_id, req.scale);
        }
        const std::uint8_t prev_count = *s_hooks.battle_spawn.enemy_count;
        s_hooks.battle_spawn.spawn_enemy(static_cast<std::uint8_t>(slot),
                                         static_cast<std::uint16_t>(req.enemy_id), req.x, req.y);
        if (*s_hooks.battle_spawn.enemy_count > prev_count)
        {
            *s_hooks.battle_spawn.living_count =
                static_cast<std::uint8_t>(*s_hooks.battle_spawn.living_count +
                                          (*s_hooks.battle_spawn.enemy_count - prev_count));
        }
    }

    static void PollPendingBattleSpawns() noexcept
    {
        if (!CanPollBattleSpawns())
        {
            return;
        }
        auto& ext = bof3::ActiveExtendedState();
        bof3::EnemySpawnRequest req{};
        while (!ext.PendingSpawns().empty())
        {
            const std::uint32_t current = *s_hooks.battle_spawn.enemy_count;
            if (current >= s_hooks.battle_spawn.max_slots || !ext.PopEnemySpawn(req))
            {
                break;
            }
            ExecuteBattleSpawn(ext, req, current);
        }
    }

    static std::int64_t ApplyScaledEnemyStat(std::int64_t value, const bof3::EnemyScaleSpec& spec,
                                             int stat_kind) noexcept
    {
        switch (stat_kind)
        {
        case STAT_HP:
            return bof3::ApplyStatScale(value, spec.hp);
        case STAT_AP:
            return bof3::ApplyStatScale(value, spec.ap);
        case STAT_POWER:
            return bof3::ApplyStatScale(value, spec.power);
        case STAT_DEFENSE:
            return bof3::ApplyStatScale(value, spec.defense);
        case STAT_AGILITY:
            return bof3::ApplyStatScale(value, spec.agility);
        case STAT_INTELLIGENCE:
            return bof3::ApplyStatScale(value, spec.intelligence);
        default:
            return value;
        }
    }

    static std::int64_t ApplyExtendedEnemyValueScale(int id, std::int64_t value,
                                                     std::va_list context) noexcept
    {
        if (s_hooks.vanilla ||
            (id != HOOK_ENEMY_LEVEL && id != HOOK_ENEMY_STAT && id != HOOK_ENEMY_EXP))
        {
            return value;
        }
        const auto& ext = bof3::ActiveExtendedState();
        if (ext.EnemyScales().empty() && ext.GlobalEnemyScale() == nullptr)
        {
            return value;
        }
        (void)va_arg(context, int); // slot
        const int enemy_index = va_arg(context, int);
        if (enemy_index < 0)
        {
            return value;
        }
        const auto enemy_id = static_cast<std::uint32_t>(enemy_index);
        const bof3::EnemyScaleSpec* spec = ext.FindEnemyScale(enemy_id);
        if (spec == nullptr)
        {
            return value;
        }
        if (id == HOOK_ENEMY_LEVEL)
        {
            return bof3::ApplyStatScale(value, spec->level);
        }
        if (id == HOOK_ENEMY_EXP)
        {
            return ext.ScaleEnemyExp(enemy_id, value);
        }
        return ApplyScaledEnemyStat(value, *spec, va_arg(context, int));
    }

    void Port_BattlePollSpawn(BattleInitEnemyFn spawn_enemy, std::uint8_t* enemy_count,
                              std::uint8_t* living_count, std::uint32_t max_slots)
    {
        s_hooks.battle_spawn = {spawn_enemy, enemy_count, living_count, max_slots};
        PollPendingBattleSpawns();
    }

    std::int64_t Port_HookValue(int id, std::int64_t value, ...)
    {
        std::va_list context;
        va_start(context, value);
        std::int64_t text_result = value;
        if (bof3::TryDispatchTextValue(s_text, id, value, context, text_result))
        {
            va_end(context);
            return text_result;
        }
        std::int64_t current = value;
        {
            std::va_list copy;
            va_copy(copy, context);
            current = ApplyExtendedEnemyValueScale(id, current, copy);
            va_end(copy);
        }
        const bool run_generic = !s_hooks.vanilla && s_hooks.has_generic_hooks;
        if (s_hooks.active_value_mask == 0U && !run_generic)
        {
            va_end(context);
            return current;
        }
        for (const std::size_t slot : kDispatchOrder)
        {
            const bof3::HookValueFn handler = s_hooks.values[slot].fn;
            if (handler == nullptr)
            {
                continue;
            }
            std::va_list copy;
            va_copy(copy, context);
            current = handler(id, current, copy);
            va_end(copy);
        }
        if (run_generic)
        {
            std::va_list copy;
            va_copy(copy, context);
            current = DispatchGenericValue(id, current, copy);
            va_end(copy);
        }
        va_end(context);
        core::Log::Trace("hooks", "value id={} in={} out={}", id, value, current);
        return current;
    }

    int Port_HookEvent(int id, ...)
    {
        if (id == HOOK_ROUND_START)
        {
            PollPendingBattleSpawns();
        }
        else if (id == HOOK_BATTLE_END)
        {
            bof3::ClearBattleSpawnBinding();
        }
        std::va_list context;
        va_start(context, id);
        int text_result = 0;
        if (bof3::TryDispatchTextEvent(s_text, id, context, text_result))
        {
            va_end(context);
            return text_result;
        }
        const bool run_generic = !s_hooks.vanilla && s_hooks.has_generic_hooks;
        if (s_hooks.active_event_mask == 0U && !run_generic)
        {
            va_end(context);
            return 0;
        }
        int combined = 0;
        for (const std::size_t slot : kDispatchOrder)
        {
            const bof3::HookEventFn handler = s_hooks.events[slot].fn;
            if (handler == nullptr)
            {
                continue;
            }
            std::va_list copy;
            va_copy(copy, context);
            combined |= handler(id, copy);
            va_end(copy);
        }
        if (run_generic)
        {
            std::va_list copy;
            va_copy(copy, context);
            combined |= DispatchGenericEvent(id, copy);
            va_end(copy);
        }
        va_end(context);
        core::Log::Trace("hooks", "event id={} result={}", id, combined);
        return combined;
    }

    int Port_HookFuncCall(int id, std::int32_t* out_ret, ...)
    {
        if (id < 0 || id >= bof3::kMaxHookFuncID)
        {
            return 0;
        }
        const auto index = static_cast<std::size_t>(id);
        const bof3::HookFuncFn handler = s_hooks.funcs[index].fn;
        if (handler == nullptr || s_hooks.in_func[index])
        {
            return 0;
        }
        s_hooks.in_func[index] = true;
        std::va_list args;
        va_start(args, out_ret);
        const int handled = handler(id, out_ret, args);
        va_end(args);
        s_hooks.in_func[index] = false;
        core::Log::Trace("hooks", "func id={} handled={} ret={}", id, handled,
                         out_ret != nullptr ? *out_ret : 0);
        return handled;
    }

    void* Port_HookTableBase(const char* name, const volatile void* default_base)
    {
        void* fallback = ToMutableTableBase(default_base);
        if (s_hooks.vanilla || !s_hooks.has_table_base_hooks || name == nullptr)
        {
            return fallback;
        }
        if (const auto override_ptr = s_hooks.table_bases.Find(name);
            override_ptr.has_value() && *override_ptr != nullptr)
        {
            return *override_ptr;
        }
        if (s_hooks.table_base_fn != nullptr)
        {
            if (void* redirected = s_hooks.table_base_fn(name, default_base); redirected != nullptr)
            {
                return redirected;
            }
        }
        return fallback;
    }

    std::uint32_t Port_HookTableCount(const char* name, std::uint32_t default_count)
    {
        return name != nullptr ? bof3::GetHookTableCount(name, default_count) : default_count;
    }

    std::int64_t Port_HookCap(const char* name, std::int64_t default_val)
    {
        if (s_hooks.vanilla || !s_hooks.has_cap_hooks || name == nullptr)
        {
            return default_val;
        }
        std::int64_t current = s_hooks.caps.Find(name).value_or(default_val);
        if (s_hooks.cap_fn != nullptr)
        {
            current = s_hooks.cap_fn(name, current);
        }
        return current;
    }

    bof3::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, bof3::HookOverlayFn fn)
    {
        if (s_hooks.vanilla || !s_hooks.has_overlay_hooks)
        {
            return fn;
        }
        bof3::HookOverlayFn current = fn;
        for (const OverlayReplacement& entry : s_hooks.overlay_replacements)
        {
            if ((entry.overlay_id < 0 || entry.overlay_id == overlay_id) &&
                (entry.target == nullptr || entry.target == current) &&
                entry.replacement != nullptr)
            {
                current = entry.replacement;
                break;
            }
        }
        if (s_hooks.overlay_dispatch_fn != nullptr)
        {
            if (bof3::HookOverlayFn next = s_hooks.overlay_dispatch_fn(overlay_id, current);
                next != nullptr)
            {
                current = next;
            }
        }
        return current;
    }

    int Port_HookScriptOpcode(void* ctx, int op)
    {
        if (s_hooks.vanilla || !s_hooks.has_script_opcode_hooks)
        {
            return 0;
        }
        if (op >= 0 && op < bof3::kMaxScriptOpcode)
        {
            if (const bof3::HookScriptOpcodeFn fn =
                    s_hooks.script_opcodes[static_cast<std::size_t>(op)];
                fn != nullptr)
            {
                if (const int handled = fn(ctx, op); handled != 0)
                {
                    return handled;
                }
            }
        }
        if (s_hooks.script_opcode_fn != nullptr)
        {
            return s_hooks.script_opcode_fn(ctx, op);
        }
        return 0;
    }

    int Port_ViewportLeft(void)
    {
        return -psx::WidescreenHostExtraCols();
    }

    int Port_ViewportRight(void)
    {
        return psx::kRetailViewportWidth + psx::WidescreenHostExtraCols();
    }

    int Port_RingInset(int inset)
    {
        if (s_hooks.vanilla)
        {
            return inset;
        }
        const int margin = psx::WidescreenHostExtraCols();
        if (margin <= 0)
        {
            // Expand the 4:3 terrain ring slightly so diagonal yaw and pitch rotations do not
            // clip corner cells; original g_AreaRingInset still drives plume RNG.
            constexpr int kRotationRingGuardCells = 2;
            return inset > kRotationRingGuardCells ? inset - kRotationRingGuardCells : 0;
        }
        constexpr int kRingOverdrawMarginPx = 128;
        constexpr int kPixelsPerCell = 20;
        const int cells = (margin + kRingOverdrawMarginPx + (kPixelsPerCell - 1)) / kPixelsPerCell;
        return inset > cells ? inset - cells : 0;
    }

    int Port_PlayLogoMovie(void)
    {
        return runtime::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        runtime::Machine::OnFrameBoundary();
    }

    void Port_SetResumeSite(std::uint8_t site)
    {
        psx::SetResumeSite(site);
    }

    int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                             std::uint32_t bytes_left)
    {
        if (!s_hooks.vanilla && s_hooks.emi_load_entry_fn != nullptr)
        {
            if (const int handled = s_hooks.emi_load_entry_fn(load_arg, first_word, bytes_left);
                handled != 0)
            {
                return handled;
            }
        }
        if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
        {
            return loader->OnLoadEntry(load_arg, first_word, bytes_left);
        }
        return 0;
    }

    void Port_OnPanorama(void)
    {
        if (s_field_camera_host.mark_widescreen_world != nullptr)
        {
            s_field_camera_host.mark_widescreen_world(psx::VSyncCount());
        }
    }

    void Port_ResetFieldCamera(void)
    {
        s_camera.Reset();
        if (s_field_camera_host.mark_widescreen_world != nullptr)
        {
            s_field_camera_host.mark_widescreen_world(psx::VSyncCount());
        }
        if (s_field_camera_host.reset_field_motion != nullptr)
        {
            s_field_camera_host.reset_field_motion();
        }
    }

    static std::uint32_t s_last_field_camera_frame = 0U;
    static bool s_last_field_camera_valid = false;

    int Port_HasRecentFieldCameraFrame(std::uint32_t frame)
    {
        return s_last_field_camera_valid && (frame - s_last_field_camera_frame) <= 1U ? 1 : 0;
    }

    void Port_ClearFieldCameraFrame(void)
    {
        s_last_field_camera_valid = false;
    }
}

namespace
{
psx::FieldCameraSnapshot BuildFieldCameraSnapshot(const Bof3FieldCamera& pose,
                                                  std::uint64_t epoch) noexcept
{
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    ReadGeomOffset(&cx, &cy);
    constexpr float kPixelCenter = 0.5F;
    return psx::FieldCameraSnapshot{
        .x = pose.x,
        .y = pose.y,
        .height = pose.height,
        .pitch = pose.pitch,
        .roll = pose.roll,
        .yaw = pose.yaw,
        .offset_x = pose.offset_x,
        .offset_y = pose.offset_y,
        .offset_z = pose.offset_z,
        .focal = static_cast<float>(ReadGeomScreen()),
        .cx = static_cast<float>(cx) - kPixelCenter,
        .cy = static_cast<float>(cy) - kPixelCenter,
        .epoch = epoch,
        .valid = true,
    };
}
} // namespace

extern "C"
{
    void Port_OnFieldCamera(Bof3FieldCamera pose)
    {
        s_last_field_camera_frame = pose.frame;
        s_last_field_camera_valid = true;
        const auto tick = psx::VSyncCount();
        if (s_field_camera_host.mark_widescreen_world != nullptr)
        {
            s_field_camera_host.mark_widescreen_world(tick);
        }
        static const bool s_env_trace = TraceCamera();
        const bool log_trace = s_env_trace || core::Log::ShouldLog(core::LogLevel::Trace, "camera");
        const bool motion_enabled = s_field_camera_host.motion_interpolation_enabled != nullptr &&
                                    s_field_camera_host.motion_interpolation_enabled();
        if (!log_trace && !motion_enabled)
        {
            return;
        }
        s_camera.Record({pose, tick});
        if (s_field_camera_host.queue_field_motion != nullptr)
        {
            const psx::FieldCameraSnapshot snapshot =
                BuildFieldCameraSnapshot(pose, s_camera.Epoch());
            s_field_camera_host.queue_field_motion(tick, s_camera.HasPair(), &snapshot);
        }
        if (!log_trace)
        {
            return;
        }
        const auto preview = s_camera.At(tick == 0U ? 0U : tick - 1U).value_or(pose);
        const core::LogLevel level = s_env_trace ? core::LogLevel::Info : core::LogLevel::Trace;
        core::Log::Print(level, "camera",
                         "vblank={} frame={} area={} scene={} position={},{},{} angle={},{},{} "
                         "offset={},{},{} pair={} previous_tick={},{},{},{}",
                         tick, pose.frame, pose.area, pose.scene, pose.x, pose.y, pose.height,
                         pose.pitch, pose.roll, pose.yaw, pose.offset_x, pose.offset_y,
                         pose.offset_z, s_camera.HasPair(), preview.x, preview.y, preview.height,
                         preview.yaw);
    }
}
// NOLINTEND(readability-identifier-naming)
