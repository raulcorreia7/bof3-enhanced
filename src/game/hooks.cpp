#include "game/hooks.h"

#include "game/camera_history.h"
#include "game/emi.h"
#include "game/field_camera.h"
#include "game/text/text_provider.h"

#ifdef PORT_TEXT_HOOKS
#include <hooks/mods.h>
#endif
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"

#include "base/log.h"
#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/machine.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
constexpr std::size_t kHookSlotCount = static_cast<std::size_t>(game::HookSlot::Count);
constexpr std::array<std::size_t, kHookSlotCount> kDispatchOrder{
    static_cast<std::size_t>(game::HookSlot::Mod),
    static_cast<std::size_t>(game::HookSlot::Gameplay),
    static_cast<std::size_t>(game::HookSlot::Observer),
};

struct ValueSlot
{
    game::HookValueFn fn = nullptr;
};

struct EventSlot
{
    game::HookEventFn fn = nullptr;
};

struct FuncSlot
{
    game::HookFuncFn fn = nullptr;
};

struct ToggleMaskState
{
    std::uint64_t user_mask = 0U;
    std::uint64_t mod_set_mask = 0U;
    std::uint64_t mod_val_mask = 0U;

    void SetUser(int id, int max_id, bool enabled) noexcept
    {
        if (id < 0 || id >= max_id)
        {
            BOF3_LOG_WARN("hooks", "ignoring out-of-range user toggle id={}", id);
            return;
        }
        const std::uint64_t bit = std::uint64_t{1U} << static_cast<unsigned>(id);
        user_mask = enabled ? (user_mask | bit) : (user_mask & ~bit);
    }

    void SetMod(int id, int max_id, bool enabled) noexcept
    {
        if (id < 0 || id >= max_id)
        {
            BOF3_LOG_WARN("hooks", "ignoring out-of-range mod toggle id={}", id);
            return;
        }
        const std::uint64_t bit = std::uint64_t{1U} << static_cast<unsigned>(id);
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
        if (id < 0 || id >= max_id)
        {
            return false;
        }
        const std::uint64_t bit = std::uint64_t{1U} << static_cast<unsigned>(id);
        const std::uint64_t effective = (user_mask & ~mod_set_mask) | (mod_val_mask & mod_set_mask);
        return (effective & bit) != 0U;
    }
};

struct OverlayReplacement
{
    int overlay_id = -1;
    game::HookOverlayFn target = nullptr;
    game::HookOverlayFn replacement = nullptr;
};

struct NamedTableOverride
{
    std::string name;
    void* base = nullptr;
};

struct NamedCapOverride
{
    std::string name;
    std::int64_t value = 0;
};

constexpr std::array<std::string_view, 12> kKnownTableNames{
    "accessories",   "armors",  "enemies", "items",  "level_growth", "master_modifiers",
    "master_skills", "masters", "shops",   "spells", "vital_items",  "weapons",
};

constexpr std::array<std::string_view, 9> kKnownCapNames{
    "ap", "damage", "enemy_level", "exp", "hp", "level", "stack", "stat", "zenny",
};

[[nodiscard]] int FindKnownTableIndex(std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < kKnownTableNames.size(); ++i)
    {
        if (kKnownTableNames[i] == name)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

[[nodiscard]] int FindKnownCapIndex(std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < kKnownCapNames.size(); ++i)
    {
        if (kKnownCapNames[i] == name)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

struct HookRegistry
{
    game::HookTableBaseFn table_base_fn = nullptr;
    game::HookCapFn cap_fn = nullptr;
    game::HookOverlayDispatchFn overlay_dispatch_fn = nullptr;
    game::HookScriptOpcodeFn script_opcode_fn = nullptr;
    game::HookEmiLoadEntryFn emi_load_entry_fn = nullptr;
    ToggleMaskState fixes{};
    ToggleMaskState features{};
    std::array<ValueSlot, kHookSlotCount> values{};
    std::array<EventSlot, kHookSlotCount> events{};
    std::vector<NamedTableOverride> custom_table_bases;
    std::vector<NamedCapOverride> custom_caps;
    std::vector<OverlayReplacement> overlay_replacements;
    std::array<void*, kKnownTableNames.size()> known_table_bases{};
    std::array<std::optional<std::int64_t>, kKnownCapNames.size()> known_caps{};
    std::array<FuncSlot, static_cast<std::size_t>(game::kMaxHookFuncId)> funcs{};
    std::array<game::HookScriptOpcodeFn, static_cast<std::size_t>(game::kMaxScriptOpcode)>
        script_opcodes{};
    std::array<bool, static_cast<std::size_t>(game::kMaxHookFuncId)> in_func{};
    bool vanilla = false;
    std::uint8_t active_value_mask = 0U;
    std::uint8_t active_event_mask = 0U;
    bool has_table_base_hooks = false;
    bool has_cap_hooks = false;
    bool has_overlay_hooks = false;
    bool has_script_opcode_hooks = false;

    void RefreshTableBaseFlag() noexcept
    {
        has_table_base_hooks =
            table_base_fn != nullptr || !custom_table_bases.empty() ||
            std::ranges::any_of(known_table_bases, [](void* p) { return p != nullptr; });
    }

    void RefreshCapFlag() noexcept
    {
        has_cap_hooks =
            cap_fn != nullptr || !custom_caps.empty() ||
            std::ranges::any_of(known_caps, [](const auto& v) { return v.has_value(); });
    }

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

    void SetSlot(game::HookSlot slot, game::HookValueFn value, game::HookEventFn event) noexcept
    {
        const auto index = static_cast<std::size_t>(slot);
        if (index >= kHookSlotCount)
        {
            BOF3_LOG_WARN("hooks", "ignoring out-of-range hook slot={}", index);
            return;
        }
        const auto bit = static_cast<std::uint8_t>(1U << index);
        values[index].fn = value;
        events[index].fn = event;
        active_value_mask = value != nullptr ? static_cast<std::uint8_t>(active_value_mask | bit)
                                             : static_cast<std::uint8_t>(active_value_mask & ~bit);
        active_event_mask = event != nullptr ? static_cast<std::uint8_t>(active_event_mask | bit)
                                             : static_cast<std::uint8_t>(active_event_mask & ~bit);
        BOF3_LOG_DEBUG("hooks", "slot={} value={} event={}", index, value != nullptr,
                       event != nullptr);
    }

    void SetFunc(int func_id, game::HookFuncFn fn) noexcept
    {
        if (func_id < 0 || func_id >= game::kMaxHookFuncId)
        {
            BOF3_LOG_WARN("hooks", "ignoring out-of-range func hook id={}", func_id);
            return;
        }
        funcs[static_cast<std::size_t>(func_id)].fn = fn;
        BOF3_LOG_DEBUG("hooks", "func_id={} bound={}", func_id, fn != nullptr);
    }

    void ClearFuncs() noexcept
    {
        funcs.fill(FuncSlot{});
        in_func.fill(false);
    }
};

HookRegistry s_hooks{};
game::TextPresentation* s_text = nullptr;
bof3::CameraHistory s_camera;
machine::FieldCameraHost s_field_camera_host{};

bool TraceCamera()
{
    const char* value = core::GetEnv("BOF3_CAMERA_TRACE");
    return value != nullptr && std::string_view(value) == "1";
}

#ifdef PORT_TEXT_HOOKS
std::int64_t TextValue(int id, std::int64_t fallback, std::va_list args)
{
    if (s_text == nullptr)
    {
        return fallback;
    }
    if (id == HOOK_TEXT_ADVANCE)
    {
        (void)va_arg(args, int);
        const int style = va_arg(args, int);
        const auto* cell = s_text->Find(va_arg(args, const std::uint8_t*), style);
        return cell != nullptr ? cell->advance : fallback;
    }
    const int x = va_arg(args, int);
    const int y = va_arg(args, int);
    const int left = va_arg(args, int);
    const int style = va_arg(args, int);
    const auto* cell = s_text->Find(va_arg(args, const std::uint8_t*), style);
    return cell != nullptr ? static_cast<int>(cell->Wrap(x, left, s_text->Right(y, style)))
                           : fallback;
}

int TextEvent(int id, std::va_list args)
{
    if (s_text == nullptr)
    {
        return 0;
    }
    if (id == HOOK_TEXT_GET)
    {
        const auto* source = va_arg(args, const std::uint8_t*);
        const game::TextRequest request{va_arg(args, int), va_arg(args, int), va_arg(args, int),
                                        va_arg(args, int)};
        s_text->Observe(source, request);
        return 0;
    }
    const int x = va_arg(args, int);
    const int y = va_arg(args, int);
    const int glyph = va_arg(args, int);
    const int style = va_arg(args, int);
    const int palette = va_arg(args, int);
    const auto* cell = s_text->Find(va_arg(args, const std::uint8_t*), style);
    const int layer = va_arg(args, int);
    if (cell == nullptr)
    {
        return 0;
    }
    return cell->text.empty() || s_text->Draw(*cell, {x, y, glyph, style, palette, layer});
}
#endif

#ifdef PORT_TEXT_HOOKS
bool IsTextValueHook(int id) noexcept
{
    return id == HOOK_TEXT_ADVANCE || id == HOOK_TEXT_WRAP;
}

bool IsTextEventHook(int id) noexcept
{
    return id == HOOK_TEXT_GET || id == HOOK_TEXT_DRAW;
}
#endif
}

namespace game
{

void SetVanillaMode(bool vanilla) noexcept
{
    s_hooks.vanilla = vanilla;
    BOF3_LOG_DEBUG("hooks", "vanilla_mode={}", vanilla);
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
    s_hooks.fixes.SetUser(fix_id, kMaxHookFixId, enabled);
    BOF3_LOG_DEBUG("hooks", "fix id={} user_enabled={}", fix_id, enabled);
}

void SetModHookFix(int fix_id, bool enabled) noexcept
{
    s_hooks.fixes.SetMod(fix_id, kMaxHookFixId, enabled);
    BOF3_LOG_DEBUG("hooks", "fix id={} mod_enabled={}", fix_id, enabled);
}

void ClearAllHookFixes() noexcept
{
    s_hooks.fixes.ClearAll();
}

void SetHookFeature(int feature_id, bool enabled) noexcept
{
    s_hooks.features.SetUser(feature_id, kMaxHookFeatureId, enabled);
    BOF3_LOG_DEBUG("hooks", "feature id={} user_enabled={}", feature_id, enabled);
}

void SetModHookFeature(int feature_id, bool enabled) noexcept
{
    s_hooks.features.SetMod(feature_id, kMaxHookFeatureId, enabled);
    BOF3_LOG_DEBUG("hooks", "feature id={} mod_enabled={}", feature_id, enabled);
}

void ClearAllHookFeatures() noexcept
{
    s_hooks.features.ClearAll();
}

void ClearModHookOverrides() noexcept
{
    s_hooks.fixes.ClearMod();
    s_hooks.features.ClearMod();
    BOF3_LOG_DEBUG("hooks", "cleared mod fix/feature overrides");
}

void SetItemRollbackFix(bool enabled) noexcept
{
    SetHookFix(HOOK_FIX_ITEM_ROLLBACK, enabled);
}

void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    s_hooks.SetSlot(slot, value, event);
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
    if (name.empty())
    {
        return;
    }
    if (const int idx = FindKnownTableIndex(name); idx >= 0)
    {
        s_hooks.known_table_bases[static_cast<std::size_t>(idx)] = base;
    }
    else
    {
        const auto it =
            std::ranges::find(s_hooks.custom_table_bases, name, &NamedTableOverride::name);
        if (base == nullptr)
        {
            if (it != s_hooks.custom_table_bases.end())
            {
                s_hooks.custom_table_bases.erase(it);
            }
        }
        else if (it != s_hooks.custom_table_bases.end())
        {
            it->base = base;
        }
        else
        {
            s_hooks.custom_table_bases.push_back({std::string(name), base});
        }
    }
    s_hooks.RefreshTableBaseFlag();
}

void ClearHookTableBase(std::string_view name) noexcept
{
    SetHookTableBase(name, nullptr);
}

void ClearAllHookTableBases() noexcept
{
    s_hooks.known_table_bases.fill(nullptr);
    s_hooks.custom_table_bases.clear();
    s_hooks.table_base_fn = nullptr;
    s_hooks.has_table_base_hooks = false;
}

void SetHookTableBaseHandler(HookTableBaseFn fn) noexcept
{
    s_hooks.table_base_fn = fn;
    s_hooks.RefreshTableBaseFlag();
}

void SetHookCap(std::string_view name, std::int64_t value) noexcept
{
    if (name.empty())
    {
        return;
    }
    if (const int idx = FindKnownCapIndex(name); idx >= 0)
    {
        s_hooks.known_caps[static_cast<std::size_t>(idx)] = value;
    }
    else
    {
        const auto it = std::ranges::find(s_hooks.custom_caps, name, &NamedCapOverride::name);
        if (it != s_hooks.custom_caps.end())
        {
            it->value = value;
        }
        else
        {
            s_hooks.custom_caps.push_back({std::string(name), value});
        }
    }
    s_hooks.RefreshCapFlag();
}

void ClearHookCap(std::string_view name) noexcept
{
    if (name.empty())
    {
        return;
    }
    if (const int idx = FindKnownCapIndex(name); idx >= 0)
    {
        s_hooks.known_caps[static_cast<std::size_t>(idx)].reset();
    }
    else
    {
        std::erase_if(s_hooks.custom_caps,
                      [name](const NamedCapOverride& entry) { return entry.name == name; });
    }
    s_hooks.RefreshCapFlag();
}

void ClearAllHookCaps() noexcept
{
    s_hooks.known_caps.fill(std::nullopt);
    s_hooks.custom_caps.clear();
    s_hooks.cap_fn = nullptr;
    s_hooks.has_cap_hooks = false;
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
        BOF3_LOG_WARN("hooks", "ignoring out-of-range script opcode={}", op);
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

void ClearAllUnblockHooks() noexcept
{
    ClearAllHookTableBases();
    ClearAllHookCaps();
    ClearAllOverlayHooks();
    ClearAllScriptOpcodeHooks();
    ClearHookEmiLoadEntryHandler();
}

const machine::NativeHookSeamOps& NativeHookBindings() noexcept
{
    static const machine::NativeHookSeamOps s_ops{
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

void SetFieldCameraHost(machine::FieldCameraHost host) noexcept
{
    s_field_camera_host = host;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_HookFix(int id)
    {
        return s_hooks.fixes.Test(id, game::kMaxHookFixId) ? 1 : 0;
    }

    int Port_HookFeature(int id)
    {
        return s_hooks.features.Test(id, game::kMaxHookFeatureId) ? 1 : 0;
    }

    std::int64_t Port_HookValue(int id, std::int64_t value, ...)
    {
#ifdef PORT_TEXT_HOOKS
        if (IsTextValueHook(id))
        {
            std::va_list context;
            va_start(context, value);
            const std::int64_t result = TextValue(id, value, context);
            va_end(context);
            return result;
        }
#endif
        if (s_hooks.active_value_mask == 0U)
        {
            return value;
        }
        std::va_list context;
        va_start(context, value);
        std::int64_t current = value;
        for (const std::size_t slot : kDispatchOrder)
        {
            const game::HookValueFn handler = s_hooks.values[slot].fn;
            if (handler == nullptr)
            {
                continue;
            }
            std::va_list copy;
            va_copy(copy, context);
            current = handler(id, current, copy);
            va_end(copy);
        }
        va_end(context);
        BOF3_LOG_TRACE("hooks", "value id={} in={} out={}", id, value, current);
        return current;
    }

    int Port_HookEvent(int id, ...)
    {
#ifdef PORT_TEXT_HOOKS
        if (IsTextEventHook(id))
        {
            std::va_list context;
            va_start(context, id);
            const int result = TextEvent(id, context);
            va_end(context);
            return result;
        }
#endif
        if (s_hooks.active_event_mask == 0U)
        {
            return 0;
        }
        std::va_list context;
        va_start(context, id);
        int combined = 0;
        for (const std::size_t slot : kDispatchOrder)
        {
            const game::HookEventFn handler = s_hooks.events[slot].fn;
            if (handler == nullptr)
            {
                continue;
            }
            std::va_list copy;
            va_copy(copy, context);
            combined |= handler(id, copy);
            va_end(copy);
        }
        va_end(context);
        BOF3_LOG_TRACE("hooks", "event id={} result={}", id, combined);
        return combined;
    }

    int Port_HookFuncCall(int id, std::int32_t* out_ret, ...)
    {
        if (id < 0 || id >= game::kMaxHookFuncId)
        {
            return 0;
        }
        const auto index = static_cast<std::size_t>(id);
        const game::HookFuncFn handler = s_hooks.funcs[index].fn;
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
        BOF3_LOG_TRACE("hooks", "func id={} handled={} ret={}", id, handled,
                       out_ret != nullptr ? *out_ret : 0);
        return handled;
    }

    void* Port_HookTableBase(const char* name, const volatile void* default_base)
    {
        auto* fallback = const_cast<void*>(default_base);
        if (s_hooks.vanilla || !s_hooks.has_table_base_hooks || name == nullptr)
        {
            return fallback;
        }
        const std::string_view key(name);
        if (const int idx = FindKnownTableIndex(key); idx >= 0)
        {
            if (void* override_ptr = s_hooks.known_table_bases[static_cast<std::size_t>(idx)];
                override_ptr != nullptr)
            {
                return override_ptr;
            }
        }
        else if (!s_hooks.custom_table_bases.empty())
        {
            const auto it =
                std::ranges::find(s_hooks.custom_table_bases, key, &NamedTableOverride::name);
            if (it != s_hooks.custom_table_bases.end() && it->base != nullptr)
            {
                return it->base;
            }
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

    std::int64_t Port_HookCap(const char* name, std::int64_t default_val)
    {
        if (s_hooks.vanilla || !s_hooks.has_cap_hooks || name == nullptr)
        {
            return default_val;
        }
        std::int64_t current = default_val;
        const std::string_view key(name);
        if (const int idx = FindKnownCapIndex(key); idx >= 0)
        {
            if (const auto& override_val = s_hooks.known_caps[static_cast<std::size_t>(idx)];
                override_val.has_value())
            {
                current = *override_val;
            }
        }
        else if (!s_hooks.custom_caps.empty())
        {
            const auto it = std::ranges::find(s_hooks.custom_caps, key, &NamedCapOverride::name);
            if (it != s_hooks.custom_caps.end())
            {
                current = it->value;
            }
        }
        if (s_hooks.cap_fn != nullptr)
        {
            current = s_hooks.cap_fn(name, current);
        }
        return current;
    }

    game::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, game::HookOverlayFn fn)
    {
        if (s_hooks.vanilla || !s_hooks.has_overlay_hooks)
        {
            return fn;
        }
        game::HookOverlayFn current = fn;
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
            if (game::HookOverlayFn next = s_hooks.overlay_dispatch_fn(overlay_id, current);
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
        if (op >= 0 && op < game::kMaxScriptOpcode)
        {
            if (const game::HookScriptOpcodeFn fn =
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

    int Port_PlayLogoMovie(void)
    {
        return machine::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        machine::Machine::OnFrameBoundary();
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
        if (game::EmiLoader* loader = game::EmiLoader::Active())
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

    void Port_OnFieldCamera(Bof3FieldCamera pose)
    {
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
            s_field_camera_host.queue_field_motion(tick, s_camera.HasPair());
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
