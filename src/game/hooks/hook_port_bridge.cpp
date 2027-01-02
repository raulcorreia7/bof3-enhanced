#include "game/emi.h"
#include "game/extended_state.h"
#include "game/hooks.h"
#include "game/hooks/hook_internal.h"
#include "game/text/text_service.h"

#include "engine/core/log/log.h"
#include "engine/runtime/machine.h"
#include "hooks/mods.h"
#include "psx/kernel/kernel.h"

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace
{
using bof3::detail::ActiveHookRegistry;
using bof3::detail::BattleInitEnemyFn;
using bof3::detail::DispatchGenericEvent;
using bof3::detail::DispatchGenericValue;
using bof3::detail::HookRegistry;
using bof3::detail::kDispatchOrder;
using bof3::detail::OverlayReplacement;

// Decomp tables are declared const/volatile in headers; host callers treat redirected bases as
// void*.
[[nodiscard]] void* ToMutableTableBase(const volatile void* ptr) noexcept
{
    return const_cast<void*>(ptr);
}

[[nodiscard]] bool CanPollBattleSpawns(const HookRegistry& hooks) noexcept
{
    return !hooks.vanilla && hooks.battle_spawn.spawn_enemy != nullptr &&
           hooks.battle_spawn.enemy_count != nullptr && hooks.battle_spawn.living_count != nullptr;
}

void ExecuteBattleSpawn(const HookRegistry& hooks, bof3::ExtendedState& ext,
                        const bof3::EnemySpawnRequest& req, std::uint32_t current) noexcept
{
    constexpr std::uint32_t kInvalidEnemyId = 0xFFFFU;
    if (req.enemy_id >= kInvalidEnemyId)
    {
        core::Log::Warn("hooks", "Skipped invalid battle spawn enemy_id={}", req.enemy_id);
        return;
    }
    std::uint32_t slot = current;
    if (req.slot >= 0 && std::cmp_less(req.slot, hooks.battle_spawn.max_slots))
    {
        slot = static_cast<std::uint32_t>(req.slot);
    }
    if (slot >= hooks.battle_spawn.max_slots)
    {
        return;
    }
    if (req.has_scale)
    {
        ext.SetEnemyScale(req.enemy_id, req.scale);
    }
    const std::uint8_t prev_count = *hooks.battle_spawn.enemy_count;
    hooks.battle_spawn.spawn_enemy(static_cast<std::uint8_t>(slot),
                                   static_cast<std::uint16_t>(req.enemy_id), req.x, req.y);
    if (*hooks.battle_spawn.enemy_count > prev_count)
    {
        *hooks.battle_spawn.living_count = static_cast<std::uint8_t>(
            *hooks.battle_spawn.living_count + (*hooks.battle_spawn.enemy_count - prev_count));
    }
}

void PollPendingBattleSpawns() noexcept
{
    const HookRegistry& hooks = ActiveHookRegistry();
    if (!CanPollBattleSpawns(hooks))
    {
        return;
    }
    auto& ext = bof3::ActiveExtendedState();
    bof3::EnemySpawnRequest req{};
    while (!ext.PendingSpawns().empty())
    {
        const std::uint32_t current = *hooks.battle_spawn.enemy_count;
        if (current >= hooks.battle_spawn.max_slots || !ext.PopEnemySpawn(req))
        {
            break;
        }
        ExecuteBattleSpawn(hooks, ext, req, current);
    }
}

[[nodiscard]] std::int64_t
ApplyScaledEnemyStat(std::int64_t value, const bof3::EnemyScaleSpec& spec, int stat_kind) noexcept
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

[[nodiscard]] std::int64_t ApplyExtendedEnemyValueScale(int id, std::int64_t value,
                                                        std::va_list context) noexcept
{
    if (ActiveHookRegistry().vanilla ||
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

[[nodiscard]] std::int64_t DispatchValueSlots(const HookRegistry& hooks, int id,
                                              std::int64_t current, std::va_list context,
                                              bool run_generic) noexcept
{
    for (const std::size_t slot : kDispatchOrder)
    {
        const bof3::HookValueFn handler = hooks.values[slot].fn;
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
    return current;
}

[[nodiscard]] int DispatchEventSlots(const HookRegistry& hooks, int id, std::va_list context,
                                     bool run_generic) noexcept
{
    int combined = 0;
    for (const std::size_t slot : kDispatchOrder)
    {
        const bof3::HookEventFn handler = hooks.events[slot].fn;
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
    return combined;
}

[[nodiscard]] bof3::HookOverlayFn ApplyOverlayReplacements(const HookRegistry& hooks,
                                                           int overlay_id,
                                                           bof3::HookOverlayFn current) noexcept
{
    for (const OverlayReplacement& entry : hooks.overlays.replacements)
    {
        if ((entry.overlay_id < 0 || entry.overlay_id == overlay_id) &&
            (entry.target == nullptr || entry.target == current) && entry.replacement != nullptr)
        {
            return entry.replacement;
        }
    }
    return current;
}
} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_HookFix(int id)
    {
        return ActiveHookRegistry().fixes.Test(id, bof3::kMaxHookFixID) ? 1 : 0;
    }

    int Port_HookFeature(int id)
    {
        return ActiveHookRegistry().features.Test(id, bof3::kMaxHookFeatureID) ? 1 : 0;
    }

    void Port_BattlePollSpawn(BattleInitEnemyFn spawn_enemy, std::uint8_t* enemy_count,
                              std::uint8_t* living_count, std::uint32_t max_slots)
    {
        ActiveHookRegistry().battle_spawn = {spawn_enemy, enemy_count, living_count, max_slots};
        PollPendingBattleSpawns();
    }

    void Port_HookTextOcclude(int x, int y, int width, int height, std::uint8_t flags)
    {
        if (auto* text = bof3::HookSystem::ActiveTextPresentation())
        {
            text->CoverWindow(
                {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), width, height}, flags);
        }
    }

    std::int64_t Port_HookValue(int id, std::int64_t value, ...)
    {
        const HookRegistry& hooks = ActiveHookRegistry();
        std::va_list context;
        va_start(context, value);
        std::int64_t text_result = value;
        if (bof3::TryDispatchTextValue(bof3::HookSystem::ActiveTextPresentation(), id, value,
                                       context, text_result))
        {
            if (!hooks.vanilla && hooks.HasGeneric())
            {
                std::va_list copy;
                va_copy(copy, context);
                text_result = DispatchGenericValue(id, text_result, copy);
                va_end(copy);
            }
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
        const bool run_generic = !hooks.vanilla && hooks.HasGeneric();
        if (hooks.active_value_mask != 0U || run_generic)
        {
            current = DispatchValueSlots(hooks, id, current, context, run_generic);
            core::Log::Trace("hooks", "value id={} in={} out={}", id, value, current);
        }
        va_end(context);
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
            bof3::HookSystem::ClearBattleSpawn();
            bof3::ActiveExtendedState().ClearPendingSpawns();
        }
        const HookRegistry& hooks = ActiveHookRegistry();
        std::va_list context;
        va_start(context, id);
        int text_result = 0;
        if (bof3::TryDispatchTextEvent(bof3::HookSystem::ActiveTextPresentation(), id, context,
                                       text_result))
        {
            if (!hooks.vanilla && hooks.HasGeneric())
            {
                std::va_list copy;
                va_copy(copy, context);
                text_result |= DispatchGenericEvent(id, copy);
                va_end(copy);
            }
            va_end(context);
            return text_result;
        }
        const bool run_generic = !hooks.vanilla && hooks.HasGeneric();
        if (hooks.active_event_mask == 0U && !run_generic)
        {
            va_end(context);
            return 0;
        }
        const int combined = DispatchEventSlots(hooks, id, context, run_generic);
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
        HookRegistry& hooks = ActiveHookRegistry();
        const auto index = static_cast<std::size_t>(id);
        const bof3::HookFuncFn handler = hooks.funcs[index].fn;
        if (handler == nullptr || hooks.in_func[index])
        {
            return 0;
        }
        hooks.in_func[index] = true;
        std::va_list args;
        va_start(args, out_ret);
        const int handled = handler(id, out_ret, args);
        va_end(args);
        hooks.in_func[index] = false;
        core::Log::Trace("hooks", "func id={} handled={} ret={}", id, handled,
                         out_ret != nullptr ? *out_ret : 0);
        return handled;
    }

    void* Port_HookTableBase(const char* name, const volatile void* default_base)
    {
        void* fallback = ToMutableTableBase(default_base);
        const HookRegistry& hooks = ActiveHookRegistry();
        if (hooks.vanilla || !hooks.table_bases.HasAny() || name == nullptr)
        {
            return fallback;
        }
        if (const auto override_ptr = hooks.table_bases.Find(name);
            override_ptr.has_value() && *override_ptr != nullptr)
        {
            return *override_ptr;
        }
        if (hooks.table_bases.resolver != nullptr)
        {
            if (void* redirected = hooks.table_bases.resolver(name, default_base);
                redirected != nullptr)
            {
                return redirected;
            }
        }
        return fallback;
    }

    std::uint32_t Port_HookTableCount(const char* name, std::uint32_t default_count)
    {
        return name != nullptr ? bof3::HookSystem::TableCounts::Get(name, default_count)
                               : default_count;
    }

    std::int64_t Port_HookCap(const char* name, std::int64_t default_val)
    {
        const HookRegistry& hooks = ActiveHookRegistry();
        if (hooks.vanilla || !hooks.caps.HasAny() || name == nullptr)
        {
            return default_val;
        }
        std::int64_t current = hooks.caps.Find(name).value_or(default_val);
        if (hooks.caps.resolver != nullptr)
        {
            current = hooks.caps.resolver(name, current);
        }
        return current;
    }

    bof3::HookOverlayFn Port_HookOverlayDispatch(int overlay_id, bof3::HookOverlayFn fn)
    {
        const HookRegistry& hooks = ActiveHookRegistry();
        if (hooks.vanilla || !hooks.overlays.active)
        {
            return fn;
        }
        bof3::HookOverlayFn current = ApplyOverlayReplacements(hooks, overlay_id, fn);
        if (hooks.overlays.dispatch_fn != nullptr)
        {
            if (bof3::HookOverlayFn next = hooks.overlays.dispatch_fn(overlay_id, current);
                next != nullptr)
            {
                current = next;
            }
        }
        return current;
    }

    int Port_HookScriptOpcode(void* ctx, int op)
    {
        const HookRegistry& hooks = ActiveHookRegistry();
        if (hooks.vanilla || !hooks.script_opcodes.active)
        {
            return 0;
        }
        if (op >= 0 && op < bof3::kMaxScriptOpcode)
        {
            if (const bof3::HookScriptOpcodeFn fn =
                    hooks.script_opcodes.opcodes[static_cast<std::size_t>(op)];
                fn != nullptr)
            {
                if (const int handled = fn(ctx, op); handled != 0)
                {
                    return handled;
                }
            }
        }
        if (hooks.script_opcodes.fallback_fn != nullptr)
        {
            return hooks.script_opcodes.fallback_fn(ctx, op);
        }
        return 0;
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

    void Port_OnEmiNextEntry(std::uint32_t emi_slot, std::uint8_t entry_slot,
                             [[maybe_unused]] std::uint16_t type,
                             [[maybe_unused]] std::uint32_t load_arg,
                             [[maybe_unused]] std::uint32_t first_word,
                             [[maybe_unused]] std::uint32_t size)
    {
        if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
        {
            loader->OnNextEntry(emi_slot, entry_slot);
        }
    }

    int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                             std::uint32_t bytes_left)
    {
        const HookRegistry& hooks = ActiveHookRegistry();
        if (!hooks.vanilla && hooks.emi_load_entry_fn != nullptr)
        {
            if (const int handled = hooks.emi_load_entry_fn(load_arg, first_word, bytes_left);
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
}
// NOLINTEND(readability-identifier-naming)
