#pragma once

#include "engine/core/log/log.h"
#include "games/bof3/hooks.h"
#include "games/bof3/mod_hook_table.h"
#include "mod/mod_api.h"
#include "sdk/hooks/bof3_hook_abi.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bof3::detail
{

inline constexpr std::size_t kHookSlotCount = static_cast<std::size_t>(bof3::HookSlot::Count);
inline constexpr std::array<std::size_t, kHookSlotCount> kDispatchOrder{
    static_cast<std::size_t>(bof3::HookSlot::Mod),
    static_cast<std::size_t>(bof3::HookSlot::Gameplay),
    static_cast<std::size_t>(bof3::HookSlot::Sandbox),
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

inline constexpr int kToggleBitMaskBits = 64;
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

    void Set(bof3::HookToggleLayer layer, int id, int max_id, bool enabled) noexcept
    {
        const std::uint64_t bit = TryBit(id, max_id);
        if (bit == 0U)
        {
            core::Log::Warn("hooks", "ignoring out-of-range toggle id={}", id);
            return;
        }
        if (layer == bof3::HookToggleLayer::User)
        {
            user_mask = enabled ? (user_mask | bit) : (user_mask & ~bit);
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

inline constexpr std::array<std::string_view, 9> kKnownCapNames{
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

// Self-maintaining named override channel: owns its resolver and active flag so callers can never
// desync shadow booleans.
template <typename Value, std::size_t N, typename ResolverFn = std::nullptr_t>
struct NamedOverrideChannel
{
    struct CustomEntry
    {
        std::string name;
        Value value{};
    };

    const std::array<std::string_view, N>* known_names = nullptr;
    std::array<std::optional<Value>, N> known{};
    std::vector<CustomEntry> custom;
    ResolverFn resolver{};
    bool active = false;

    explicit NamedOverrideChannel(const std::array<std::string_view, N>& names) noexcept
        : known_names(&names)
    {
    }

    void RefreshActive() noexcept
    {
        bool has_resolver = false;
        if constexpr (!std::is_same_v<ResolverFn, std::nullptr_t>)
        {
            has_resolver = resolver != nullptr;
        }
        active = has_resolver || !custom.empty() ||
                 std::ranges::any_of(known, [](const auto& v) { return v.has_value(); });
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
            active = true;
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
        active = true;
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
        }
        else
        {
            std::erase_if(custom, [name](const CustomEntry& entry) { return entry.name == name; });
        }
        RefreshActive();
    }

    void ClearAll() noexcept
    {
        known.fill(std::nullopt);
        custom.clear();
        if constexpr (!std::is_same_v<ResolverFn, std::nullptr_t>)
        {
            resolver = nullptr;
        }
        active = false;
    }

    void BindResolver(ResolverFn fn) noexcept
        requires(!std::is_same_v<ResolverFn, std::nullptr_t>)
    {
        resolver = fn;
        RefreshActive();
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

    [[nodiscard]] bool HasAny() const noexcept { return active; }
};

using BattleInitEnemyFn = void (*)(std::uint8_t enemy_slot, std::uint16_t enemy_index,
                                   std::int32_t x, std::int32_t y);

struct BattleSpawnBinding
{
    BattleInitEnemyFn spawn_enemy = nullptr;
    std::uint8_t* enemy_count = nullptr;
    std::uint8_t* living_count = nullptr;
    std::uint32_t max_slots = 0U;
};

struct OverlayChannel
{
    bof3::HookOverlayDispatchFn dispatch_fn = nullptr;
    std::vector<OverlayReplacement> replacements;
    bool active = false;

    void Refresh() noexcept { active = dispatch_fn != nullptr || !replacements.empty(); }

    void Clear() noexcept
    {
        replacements.clear();
        dispatch_fn = nullptr;
        active = false;
    }
};

struct ScriptOpcodeChannel
{
    bof3::HookScriptOpcodeFn fallback_fn = nullptr;
    std::array<bof3::HookScriptOpcodeFn, static_cast<std::size_t>(bof3::kMaxScriptOpcode)>
        opcodes{};
    bool active = false;

    void Refresh() noexcept
    {
        active = fallback_fn != nullptr ||
                 std::ranges::any_of(opcodes, [](auto fn) { return fn != nullptr; });
    }

    void Clear() noexcept
    {
        opcodes.fill(nullptr);
        fallback_fn = nullptr;
        active = false;
    }
};

struct HookRegistry
{
    bof3::HookEmiLoadEntryFn emi_load_entry_fn = nullptr;
    BattleSpawnBinding battle_spawn{};
    ToggleMaskState fixes{};
    ToggleMaskState features{};
    std::array<ValueSlot, kHookSlotCount> values{};
    std::array<EventSlot, kHookSlotCount> events{};
    std::array<bof3::IListener*, kHookSlotCount> listeners{};
    NamedOverrideChannel<void*, bof3::kModBaseKeys.size(), bof3::HookTableBaseFn> table_bases{
        bof3::kModBaseKeys};
    NamedOverrideChannel<std::uint32_t, bof3::kModBaseKeys.size()> table_counts{bof3::kModBaseKeys};
    NamedOverrideChannel<std::int64_t, kKnownCapNames.size(), bof3::HookCapFn> caps{kKnownCapNames};
    OverlayChannel overlays{};
    ScriptOpcodeChannel script_opcodes{};
    std::shared_ptr<const std::vector<GenericHookEntry>> generic_hooks;
    std::uint64_t next_generic_handle = 1U;
    std::array<FuncSlot, static_cast<std::size_t>(bof3::kMaxHookFuncID)> funcs{};
    std::array<bool, static_cast<std::size_t>(bof3::kMaxHookFuncID)> in_func{};
    bool vanilla = false;
    std::uint8_t active_value_mask = 0U;
    std::uint8_t active_event_mask = 0U;

    [[nodiscard]] ToggleMaskState& ToggleState(bof3::HookToggleDomain domain) noexcept
    {
        return domain == bof3::HookToggleDomain::Fix ? fixes : features;
    }

    [[nodiscard]] const ToggleMaskState& ToggleState(bof3::HookToggleDomain domain) const noexcept
    {
        return domain == bof3::HookToggleDomain::Fix ? fixes : features;
    }

    [[nodiscard]] bool HasGeneric() const noexcept
    {
        return generic_hooks != nullptr && !generic_hooks->empty();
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

[[nodiscard]] HookRegistry& ActiveHookRegistry() noexcept;
[[nodiscard]] bof3::TextPresentation*& ActiveTextPresentation() noexcept;
[[nodiscard]] runtime::FieldCameraHost& ActiveFieldCameraHost() noexcept;

[[nodiscard]] std::int64_t DispatchGenericValue(int id, std::int64_t value,
                                                std::va_list args) noexcept;
[[nodiscard]] int DispatchGenericEvent(int id, std::va_list args) noexcept;

} // namespace bof3::detail
