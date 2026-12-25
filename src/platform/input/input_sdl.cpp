#include "platform/input/input_sdl.h"

#include "console/pad_bits.h"

#include "base/text/strings.h"
#include "platform/api/events.h"
#include "platform/api/handles.h"
#include "platform/input/pad_input.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace platform::input
{
namespace
{

constexpr int kRumbleActivityThreshold = static_cast<int>(SDL_JOYSTICK_AXIS_MAX * 0.3F);

class SdlInputEventListener final : public IEventListener
{
public:
    SdlInputEventListener(IInputEventSink& sink, TouchInput& touch) noexcept
        : m_sink(sink), m_touch(touch)
    {
    }

    void OnEvent(const HostEvent& host_event) override
    {
        if (host_event.native == nullptr)
        {
            return;
        }
        const auto& event = *static_cast<const SDL_Event*>(host_event.native);
        switch (event.type)
        {
        case SDL_EVENT_GAMEPAD_ADDED:
            m_sink.OnGamepadHotplug(static_cast<std::uint32_t>(event.gdevice.which), true);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            m_sink.OnGamepadHotplug(static_cast<std::uint32_t>(event.gdevice.which), false);
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            m_sink.OnGamepadButton(static_cast<std::uint32_t>(event.gbutton.which),
                                   event.gbutton.button, true);
            m_sink.OnGamepadActivity(static_cast<std::uint32_t>(event.gbutton.which));
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            m_sink.OnGamepadButton(static_cast<std::uint32_t>(event.gbutton.which),
                                   event.gbutton.button, false);
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            m_sink.OnGamepadAxis(static_cast<std::uint32_t>(event.gaxis.which), event.gaxis.axis,
                                 event.gaxis.value);
            if (std::abs(static_cast<int>(event.gaxis.value)) > kRumbleActivityThreshold)
            {
                m_sink.OnGamepadActivity(static_cast<std::uint32_t>(event.gaxis.which));
            }
            break;
        case SDL_EVENT_GAMEPAD_REMAPPED:
            m_sink.OnGamepadRemapped(static_cast<std::uint32_t>(event.gdevice.which));
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            m_sink.OnInputFocusLost();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            m_sink.OnInputFocusGained();
            break;
        default:
            break;
        }
        m_touch.Events().OnEvent(host_event);
    }

private:
    IInputEventSink& m_sink;
    TouchInput& m_touch;
};

} // namespace

int ResolveKeyScancode(std::string_view name)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(name));
    if (lower.empty() || lower == "none" || lower == "unbound")
    {
        return static_cast<int>(SDL_SCANCODE_UNKNOWN);
    }

    static constexpr struct
    {
        std::string_view alias;
        SDL_Scancode code;
    } kAliases[] = {
        {"enter", SDL_SCANCODE_RETURN},   {"esc", SDL_SCANCODE_ESCAPE},
        {"spacebar", SDL_SCANCODE_SPACE}, {"shift", SDL_SCANCODE_LSHIFT},
        {"lshift", SDL_SCANCODE_LSHIFT},  {"rshift", SDL_SCANCODE_RSHIFT},
        {"ctrl", SDL_SCANCODE_LCTRL},     {"lctrl", SDL_SCANCODE_LCTRL},
        {"rctrl", SDL_SCANCODE_RCTRL},    {"alt", SDL_SCANCODE_LALT},
        {"lalt", SDL_SCANCODE_LALT},      {"ralt", SDL_SCANCODE_RALT},
        {"arrowup", SDL_SCANCODE_UP},     {"arrowdown", SDL_SCANCODE_DOWN},
        {"arrowleft", SDL_SCANCODE_LEFT}, {"arrowright", SDL_SCANCODE_RIGHT},
        {"back", SDL_SCANCODE_BACKSPACE}, {"del", SDL_SCANCODE_DELETE},
    };

    for (const auto& entry : kAliases)
    {
        if (entry.alias == lower)
        {
            return static_cast<int>(entry.code);
        }
    }
    const std::string owned(core::TrimAscii(name));
    return static_cast<int>(SDL_GetScancodeFromName(owned.c_str()));
}

std::span<const bool> KeyboardState() noexcept
{
    int key_count = 0;
    const bool* state = SDL_GetKeyboardState(&key_count);
    if (state == nullptr || key_count <= 0)
    {
        return {};
    }
    return {state, static_cast<std::size_t>(key_count)};
}

bool IsKeyScancodeDown(int scancode, std::span<const bool> state) noexcept
{
    const auto check = [state](SDL_Scancode sc) noexcept
    {
        const auto idx = static_cast<int>(sc);
        return idx >= 0 && static_cast<std::size_t>(idx) < state.size() &&
               state[static_cast<std::size_t>(idx)];
    };
    const auto code = static_cast<SDL_Scancode>(scancode);
    if (check(code))
    {
        return true;
    }
    if (code == SDL_SCANCODE_LCTRL)
    {
        return check(SDL_SCANCODE_RCTRL);
    }
    if (code == SDL_SCANCODE_LALT)
    {
        return check(SDL_SCANCODE_RALT);
    }
    if (code == SDL_SCANCODE_LSHIFT)
    {
        return check(SDL_SCANCODE_RSHIFT);
    }
    return false;
}

std::uint64_t InputTicksNs() noexcept
{
    return SDL_GetTicksNS();
}

bool AddGamepadAndMerge(GamepadPool& pool, std::uint32_t id, bool log_events,
                        psx::PadDeviceState& out)
{
    if (const GamepadHandle pad = pool.Add(id, log_events))
    {
        MergeGamepadState(pad, out);
        return true;
    }
    return false;
}

std::unique_ptr<IEventListener> CreateSdlInputEventListener(IInputEventSink& sink,
                                                            TouchInput& touch)
{
    return std::make_unique<SdlInputEventListener>(sink, touch);
}

} // namespace platform::input
