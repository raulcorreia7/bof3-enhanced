#include "engine/platform/window/sdl_convert.h"

#include "engine/platform/api/events.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_touch.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace platform::detail
{
namespace
{

template <typename SdlT, typename DstT, std::size_t N>
[[nodiscard]] constexpr DstT LookupOrDefault(const std::array<std::pair<SdlT, DstT>, N>& table,
                                             SdlT key, DstT fallback) noexcept
{
    for (const auto& [src, dst] : table)
    {
        if (src == key)
        {
            return dst;
        }
    }
    return fallback;
}

constexpr std::array<std::pair<SDL_Keycode, KeyCode>, 28> kKeyCodeTable{{
    {SDLK_RETURN, KeyCode::Return}, {SDLK_KP_ENTER, KeyCode::KpEnter},
    {SDLK_ESCAPE, KeyCode::Escape}, {SDLK_BACKSPACE, KeyCode::Backspace},
    {SDLK_TAB, KeyCode::Tab},       {SDLK_SPACE, KeyCode::Space},
    {SDLK_UP, KeyCode::Up},         {SDLK_DOWN, KeyCode::Down},
    {SDLK_LEFT, KeyCode::Left},     {SDLK_RIGHT, KeyCode::Right},
    {SDLK_PAGEUP, KeyCode::PageUp}, {SDLK_PAGEDOWN, KeyCode::PageDown},
    {SDLK_GRAVE, KeyCode::Grave},   {SDLK_F, KeyCode::F},
    {SDLK_R, KeyCode::R},           {SDLK_S, KeyCode::S},
    {SDLK_W, KeyCode::W},           {SDLK_V, KeyCode::V},
    {SDLK_X, KeyCode::X},           {SDLK_Z, KeyCode::Z},
    {SDLK_1, KeyCode::Num1},        {SDLK_9, KeyCode::Num9},
    {SDLK_F9, KeyCode::F9},         {SDLK_F10, KeyCode::F10},
    {SDLK_F11, KeyCode::F11},       {SDLK_C, KeyCode::C},
    {SDLK_F6, KeyCode::F6},         {SDLK_F7, KeyCode::F7},
}};

constexpr std::array<std::pair<SDL_Scancode, ScanCode>, 15> kScanCodeTable{{
    {SDL_SCANCODE_W, ScanCode::W},
    {SDL_SCANCODE_A, ScanCode::A},
    {SDL_SCANCODE_S, ScanCode::S},
    {SDL_SCANCODE_D, ScanCode::D},
    {SDL_SCANCODE_ESCAPE, ScanCode::Escape},
    {SDL_SCANCODE_TAB, ScanCode::Tab},
    {SDL_SCANCODE_BACKSPACE, ScanCode::Backspace},
    {SDL_SCANCODE_LSHIFT, ScanCode::LeftShift},
    {SDL_SCANCODE_RSHIFT, ScanCode::RightShift},
    {SDL_SCANCODE_LCTRL, ScanCode::LeftCtrl},
    {SDL_SCANCODE_RCTRL, ScanCode::RightCtrl},
    {SDL_SCANCODE_LALT, ScanCode::LeftAlt},
    {SDL_SCANCODE_RALT, ScanCode::RightAlt},
    {SDL_SCANCODE_LGUI, ScanCode::LeftGui},
    {SDL_SCANCODE_RGUI, ScanCode::RightGui},
}};

constexpr std::array<std::pair<int, GamepadButton>, 15> kGamepadButtonTable{{
    {SDL_GAMEPAD_BUTTON_SOUTH, GamepadButton::South},
    {SDL_GAMEPAD_BUTTON_EAST, GamepadButton::East},
    {SDL_GAMEPAD_BUTTON_WEST, GamepadButton::West},
    {SDL_GAMEPAD_BUTTON_NORTH, GamepadButton::North},
    {SDL_GAMEPAD_BUTTON_BACK, GamepadButton::Back},
    {SDL_GAMEPAD_BUTTON_GUIDE, GamepadButton::Guide},
    {SDL_GAMEPAD_BUTTON_START, GamepadButton::Start},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, GamepadButton::LeftStick},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, GamepadButton::RightStick},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, GamepadButton::LeftShoulder},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, GamepadButton::RightShoulder},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, GamepadButton::DpadUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, GamepadButton::DpadDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, GamepadButton::DpadLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, GamepadButton::DpadRight},
}};

void FillKeyEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    out.type = ev.type == SDL_EVENT_KEY_DOWN ? HostEventType::KeyDown : HostEventType::KeyUp;
    out.key.key = LookupOrDefault(kKeyCodeTable, ev.key.key, KeyCode::Other);
    out.key.scancode = LookupOrDefault(kScanCodeTable, ev.key.scancode, ScanCode::Other);
    out.key.raw_key = static_cast<std::uint32_t>(ev.key.key);
    out.key.raw_scancode = static_cast<std::uint16_t>(ev.key.scancode);
    out.key.mod = MapKeyMod(static_cast<std::uint16_t>(ev.key.mod));
    out.key.repeat = ev.key.repeat;
    out.key.down = ev.key.down;
}

void FillPointerEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    if (ev.type == SDL_EVENT_MOUSE_MOTION)
    {
        out.type = HostEventType::MouseMotion;
        out.pointer.x = ev.motion.x;
        out.pointer.y = ev.motion.y;
        out.pointer.dx = ev.motion.xrel;
        out.pointer.dy = ev.motion.yrel;
        out.pointer.which = ev.motion.which;
        out.pointer.from_touch = ev.motion.which == SDL_TOUCH_MOUSEID;
    }
    else if (ev.type == SDL_EVENT_MOUSE_WHEEL)
    {
        out.type = HostEventType::MouseWheel;
        out.pointer.x = ev.wheel.x;
        out.pointer.y = ev.wheel.y;
        out.pointer.mouse_x = ev.wheel.mouse_x;
        out.pointer.mouse_y = ev.wheel.mouse_y;
        out.pointer.which = ev.wheel.which;
        out.pointer.wheel_flipped = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED;
    }
    else
    {
        out.type = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? HostEventType::MouseButtonDown
                                                          : HostEventType::MouseButtonUp;
        out.pointer.x = ev.button.x;
        out.pointer.y = ev.button.y;
        out.pointer.which = ev.button.which;
        out.pointer.button = ev.button.button;
        out.pointer.from_touch = ev.button.which == SDL_TOUCH_MOUSEID;
    }
}

void FillTouchEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    if (ev.type == SDL_EVENT_FINGER_DOWN)
    {
        out.type = HostEventType::FingerDown;
    }
    else if (ev.type == SDL_EVENT_FINGER_MOTION)
    {
        out.type = HostEventType::FingerMotion;
    }
    else
    {
        out.type = ev.type == SDL_EVENT_FINGER_UP ? HostEventType::FingerUp
                                                  : HostEventType::FingerCanceled;
    }
    out.touch.touch_id = ev.tfinger.touchID;
    out.touch.finger_id = ev.tfinger.fingerID;
    out.touch.window_id = ev.tfinger.windowID;
    out.touch.x = ev.tfinger.x;
    out.touch.y = ev.tfinger.y;
}

void FillGamepadEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    if (ev.type == SDL_EVENT_GAMEPAD_ADDED || ev.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        out.type = ev.type == SDL_EVENT_GAMEPAD_ADDED ? HostEventType::GamepadAdded
                                                      : HostEventType::GamepadRemoved;
        out.gamepad.which = ev.gdevice.which;
    }
    else if (ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
    {
        out.type = HostEventType::GamepadAxisMotion;
        out.gamepad.which = ev.gaxis.which;
        out.gamepad.axis = ev.gaxis.axis;
        out.gamepad.value = ev.gaxis.value;
    }
    else
    {
        out.type = ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? HostEventType::GamepadButtonDown
                                                            : HostEventType::GamepadButtonUp;
        out.gamepad.which = ev.gbutton.which;
        out.gamepad.button = LookupOrDefault(
            kGamepadButtonTable, static_cast<int>(ev.gbutton.button), GamepadButton::Other);
        out.gamepad.down = ev.gbutton.down;
    }
}

constexpr std::array<std::pair<std::uint32_t, HostEventType>, 8> kSimpleEventTable{{
    {SDL_EVENT_QUIT, HostEventType::Quit},
    {SDL_EVENT_WINDOW_FOCUS_GAINED, HostEventType::WindowFocusGained},
    {SDL_EVENT_WINDOW_FOCUS_LOST, HostEventType::WindowFocusLost},
    {SDL_EVENT_WILL_ENTER_BACKGROUND, HostEventType::WillEnterBackground},
    {SDL_EVENT_DID_ENTER_BACKGROUND, HostEventType::WillEnterBackground},
    {SDL_EVENT_DROP_BEGIN, HostEventType::DropBegin},
    {SDL_EVENT_DROP_POSITION, HostEventType::DropPosition},
    {SDL_EVENT_DROP_COMPLETE, HostEventType::DropComplete},
}};

} // namespace

std::uint16_t MapKeyMod(std::uint16_t mod) noexcept
{
    std::uint16_t out = 0U;
    if ((mod & SDL_KMOD_SHIFT) != 0U)
    {
        out = static_cast<std::uint16_t>(out | static_cast<std::uint16_t>(KeyMod::Shift));
    }
    if ((mod & SDL_KMOD_CTRL) != 0U)
    {
        out = static_cast<std::uint16_t>(out | static_cast<std::uint16_t>(KeyMod::Ctrl));
    }
    if ((mod & SDL_KMOD_ALT) != 0U)
    {
        out = static_cast<std::uint16_t>(out | static_cast<std::uint16_t>(KeyMod::Alt));
    }
    if ((mod & SDL_KMOD_GUI) != 0U)
    {
        out = static_cast<std::uint16_t>(out | static_cast<std::uint16_t>(KeyMod::Gui));
    }
    return out;
}

int ToSdlScanCode(ScanCode sc) noexcept
{
    for (const auto& [sdl, code] : kScanCodeTable)
    {
        if (code == sc)
        {
            return static_cast<int>(sdl);
        }
    }
    return static_cast<int>(SDL_SCANCODE_UNKNOWN);
}

int ToSdlGamepadButton(GamepadButton button) noexcept
{
    for (const auto& [sdl, btn] : kGamepadButtonTable)
    {
        if (btn == button)
        {
            return sdl;
        }
    }
    return static_cast<int>(SDL_GAMEPAD_BUTTON_INVALID);
}

namespace
{

void FillTextEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    out.type = HostEventType::TextInput;
    out.text = ev.text.text;
}

void FillDropFileEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    out.type = HostEventType::DropFile;
    out.text = ev.drop.data;
}

void FillWindowResizeEvent(const SDL_Event& ev, HostEvent& out) noexcept
{
    out.type = HostEventType::WindowResized;
    out.data1 = ev.window.data1;
    out.data2 = ev.window.data2;
}

using EventFiller = void (*)(const SDL_Event&, HostEvent&) noexcept;

constexpr std::array<std::pair<std::uint32_t, EventFiller>, 18> kEventFillers{{
    {SDL_EVENT_KEY_DOWN, FillKeyEvent},
    {SDL_EVENT_KEY_UP, FillKeyEvent},
    {SDL_EVENT_MOUSE_MOTION, FillPointerEvent},
    {SDL_EVENT_MOUSE_BUTTON_DOWN, FillPointerEvent},
    {SDL_EVENT_MOUSE_BUTTON_UP, FillPointerEvent},
    {SDL_EVENT_MOUSE_WHEEL, FillPointerEvent},
    {SDL_EVENT_FINGER_DOWN, FillTouchEvent},
    {SDL_EVENT_FINGER_MOTION, FillTouchEvent},
    {SDL_EVENT_FINGER_UP, FillTouchEvent},
    {SDL_EVENT_FINGER_CANCELED, FillTouchEvent},
    {SDL_EVENT_GAMEPAD_ADDED, FillGamepadEvent},
    {SDL_EVENT_GAMEPAD_REMOVED, FillGamepadEvent},
    {SDL_EVENT_GAMEPAD_BUTTON_DOWN, FillGamepadEvent},
    {SDL_EVENT_GAMEPAD_BUTTON_UP, FillGamepadEvent},
    {SDL_EVENT_GAMEPAD_AXIS_MOTION, FillGamepadEvent},
    {SDL_EVENT_TEXT_INPUT, FillTextEvent},
    {SDL_EVENT_DROP_FILE, FillDropFileEvent},
    {SDL_EVENT_WINDOW_RESIZED, FillWindowResizeEvent},
}};

} // namespace

HostEvent TranslateEvent(const void* sdl_event) noexcept
{
    if (sdl_event == nullptr)
    {
        return {};
    }
    const auto& ev = *static_cast<const SDL_Event*>(sdl_event);
    HostEvent out{};
    out.raw_type = ev.type;
    out.timestamp_ns = ev.common.timestamp;
    out.native = sdl_event;
    if (const EventFiller fill =
            LookupOrDefault<std::uint32_t, EventFiller>(kEventFillers, ev.type, nullptr);
        fill != nullptr)
    {
        fill(ev, out);
        return out;
    }
    out.type = LookupOrDefault(kSimpleEventTable, ev.type, HostEventType::Other);
    return out;
}

} // namespace platform::detail
