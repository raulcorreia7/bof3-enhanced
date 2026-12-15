#include "platform/input/input_sdl.h"

#include "console/pad_bits.h"

#include "base/strings.h"
#include "platform/input/pad_input.h"
#include "platform/window/host_events.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace frontend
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

    void OnEvent(const SDL_Event& event) override
    {
        switch (event.type)
        {
        case SDL_EVENT_GAMEPAD_ADDED:
            m_sink.OnGamepadHotplug(static_cast<std::uint32_t>(event.gdevice.which), true);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            m_sink.OnGamepadHotplug(static_cast<std::uint32_t>(event.gdevice.which), false);
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            m_sink.OnGamepadActivity(static_cast<std::uint32_t>(event.gbutton.which));
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (std::abs(static_cast<int>(event.gaxis.value)) > kRumbleActivityThreshold)
            {
                m_sink.OnGamepadActivity(static_cast<std::uint32_t>(event.gaxis.which));
            }
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            m_sink.OnInputFocusLost();
            break;
        default:
            break;
        }
        m_touch.Events().OnEvent(event);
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
    const auto code = static_cast<SDL_Scancode>(scancode);
    const auto check = [state](SDL_Scancode sc) noexcept
    {
        const auto idx = static_cast<int>(sc);
        return idx >= 0 && static_cast<std::size_t>(idx) < state.size() &&
               state[static_cast<std::size_t>(idx)];
    };
    static constexpr std::array<std::pair<SDL_Scancode, SDL_Scancode>, 3> kModPairs = {{
        {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL},
        {SDL_SCANCODE_LALT, SDL_SCANCODE_RALT},
        {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT},
    }};
    for (const auto& [left, right] : kModPairs)
    {
        if (code == left)
        {
            return check(left) || check(right);
        }
    }
    return check(code);
}

std::uint64_t InputTicksNs() noexcept
{
    return SDL_GetTicksNS();
}

bool AddGamepadAndMerge(GamepadPool& pool, std::uint32_t id, bool log_events,
                        psx::PadDeviceState& out)
{
    if (SDL_Gamepad* pad = pool.Add(id, log_events))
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

} // namespace frontend
