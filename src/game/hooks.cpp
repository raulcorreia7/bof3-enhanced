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
#include "runtime/game_module.h"
#include "runtime/machine.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string_view>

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

std::uint64_t s_fix_mask = 0U;
std::array<ValueSlot, kHookSlotCount> s_hook_values{};
std::array<EventSlot, kHookSlotCount> s_hook_events{};
std::array<FuncSlot, static_cast<std::size_t>(game::kMaxHookFuncId)> s_hook_funcs{};
std::array<bool, static_cast<std::size_t>(game::kMaxHookFuncId)> s_in_hook_func{};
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

void SetTextPresentation(TextPresentation* presentation) noexcept
{
    s_text = presentation;
}

void SetHookFix(int fix_id, bool enabled) noexcept
{
    if (fix_id < 0 || fix_id >= kMaxHookFixId)
    {
        return;
    }
    const std::uint64_t bit = std::uint64_t{1U} << static_cast<unsigned>(fix_id);
    if (enabled)
    {
        s_fix_mask |= bit;
    }
    else
    {
        s_fix_mask &= ~bit;
    }
}

void ClearAllHookFixes() noexcept
{
    s_fix_mask = 0U;
}

void SetItemRollbackFix(bool enabled) noexcept
{
    SetHookFix(HOOK_FIX_ITEM_ROLLBACK, enabled);
}

void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    const auto index = static_cast<std::size_t>(slot);
    if (index >= kHookSlotCount)
    {
        return;
    }
    s_hook_values[index].fn = value;
    s_hook_events[index].fn = event;
}

void SetHookHandlers(HookValueFn value, HookEventFn event) noexcept
{
    SetHookSlot(HookSlot::Gameplay, value, event);
}

void SetHookFuncHandler(int func_id, HookFuncFn fn) noexcept
{
    if (func_id < 0 || func_id >= kMaxHookFuncId)
    {
        return;
    }
    s_hook_funcs[static_cast<std::size_t>(func_id)].fn = fn;
}

void ClearAllHookFuncs() noexcept
{
    s_hook_funcs.fill(FuncSlot{});
    s_in_hook_func.fill(false);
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
        if (id < 0 || id >= game::kMaxHookFixId)
        {
            return 0;
        }
        return (s_fix_mask & (std::uint64_t{1U} << static_cast<unsigned>(id))) != 0U ? 1 : 0;
    }

    std::int64_t Port_HookValue(int id, std::int64_t value, ...)
    {
        std::va_list context;
        va_start(context, value);
#ifdef PORT_TEXT_HOOKS
        if (IsTextValueHook(id))
        {
            const std::int64_t result = TextValue(id, value, context);
            va_end(context);
            return result;
        }
#endif
        std::int64_t current = value;
        for (const std::size_t slot : kDispatchOrder)
        {
            const game::HookValueFn handler = s_hook_values[slot].fn;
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
        return current;
    }

    int Port_HookEvent(int id, ...)
    {
        std::va_list context;
        va_start(context, id);
#ifdef PORT_TEXT_HOOKS
        if (IsTextEventHook(id))
        {
            const int result = TextEvent(id, context);
            va_end(context);
            return result;
        }
#endif
        int combined = 0;
        for (const std::size_t slot : kDispatchOrder)
        {
            const game::HookEventFn handler = s_hook_events[slot].fn;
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
        return combined;
    }

    int Port_HookFuncCall(int id, std::int32_t* out_ret, ...)
    {
        if (id < 0 || id >= game::kMaxHookFuncId)
        {
            return 0;
        }
        const auto index = static_cast<std::size_t>(id);
        const game::HookFuncFn handler = s_hook_funcs[index].fn;
        if (handler == nullptr || s_in_hook_func[index])
        {
            return 0;
        }
        s_in_hook_func[index] = true;
        std::va_list args;
        va_start(args, out_ret);
        const int handled = handler(id, out_ret, args);
        va_end(args);
        s_in_hook_func[index] = false;
        return handled;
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
        static const bool s_enabled = TraceCamera();
        const bool motion_enabled = s_field_camera_host.motion_interpolation_enabled != nullptr &&
                                    s_field_camera_host.motion_interpolation_enabled();
        if (!s_enabled && !motion_enabled)
        {
            return;
        }
        s_camera.Record({pose, tick});
        if (s_field_camera_host.queue_field_motion != nullptr)
        {
            s_field_camera_host.queue_field_motion(tick, s_camera.HasPair());
        }
        if (!s_enabled)
        {
            return;
        }
        const auto preview = s_camera.At(tick == 0U ? 0U : tick - 1U).value_or(pose);
        core::Log::Info("camera",
                        "vblank={} frame={} area={} scene={} position={},{},{} angle={},{},{} "
                        "offset={},{},{} pair={} previous_tick={},{},{},{}",
                        tick, pose.frame, pose.area, pose.scene, pose.x, pose.y, pose.height,
                        pose.pitch, pose.roll, pose.yaw, pose.offset_x, pose.offset_y,
                        pose.offset_z, s_camera.HasPair(), preview.x, preview.y, preview.height,
                        preview.yaw);
    }
}
// NOLINTEND(readability-identifier-naming)
