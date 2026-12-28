#pragma once

#include <cstdint>
#include <string_view>

namespace platform
{

enum class HostEventType : std::uint16_t
{
    None = 0,
    Quit,
    KeyDown,
    KeyUp,
    TextInput,
    MouseMotion,
    MouseButtonDown,
    MouseButtonUp,
    MouseWheel,
    FingerDown,
    FingerMotion,
    FingerUp,
    FingerCanceled,
    GamepadAdded,
    GamepadRemoved,
    GamepadButtonDown,
    GamepadButtonUp,
    GamepadAxisMotion,
    WindowResized,
    WindowFocusGained,
    WindowFocusLost,
    WillEnterBackground,
    DropBegin,
    DropFile,
    DropPosition,
    DropComplete,
    Other,
};

enum class KeyCode : std::uint32_t
{
    Unknown = 0,
    Return,
    KpEnter,
    Escape,
    Backspace,
    Tab,
    Space,
    Up,
    Down,
    Left,
    Right,
    PageUp,
    PageDown,
    Grave,
    F,
    R,
    S,
    W,
    V,
    X,
    Z,
    Num1,
    Num9,
    F9,
    F10,
    F11,
    Other,
};

enum class ScanCode : std::uint16_t
{
    Unknown = 0,
    W,
    A,
    S,
    D,
    Escape,
    Tab,
    Backspace,
    LeftShift,
    RightShift,
    LeftCtrl,
    RightCtrl,
    LeftAlt,
    RightAlt,
    LeftGui,
    RightGui,
    Other,
};

enum class KeyMod : std::uint16_t
{
    None = 0,
    Shift = 1U << 0U,
    Ctrl = 1U << 1U,
    Alt = 1U << 2U,
    Gui = 1U << 3U,
};

[[nodiscard]] constexpr std::uint16_t operator|(KeyMod a, KeyMod b) noexcept
{
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(a) |
                                      static_cast<std::uint16_t>(b));
}

[[nodiscard]] constexpr bool HasKeyMod(std::uint16_t mods, KeyMod flag) noexcept
{
    return (mods & static_cast<std::uint16_t>(flag)) != 0U;
}

enum class GamepadButton : std::uint8_t
{
    South = 0,
    East,
    West,
    North,
    Back,
    Guide,
    Start,
    LeftStick,
    RightStick,
    LeftShoulder,
    RightShoulder,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    Other,
};

enum class GamepadButtonLabel : std::uint8_t
{
    Unknown = 0,
    A,
    B,
    X,
    Y,
    Cross,
    Circle,
    Square,
    Triangle,
};

enum class GamepadType : std::uint8_t
{
    Unknown = 0,
    XboxOne,
    PS5,
    NintendoSwitchPro,
    Other,
};

struct KeyEventData
{
    KeyCode key = KeyCode::Unknown;
    ScanCode scancode = ScanCode::Unknown;
    std::uint32_t raw_key = 0U;
    std::uint16_t raw_scancode = 0U;
    std::uint16_t mod = 0U;
    bool repeat = false;
    bool down = false;
};

struct PointerData
{
    float x = 0.0F;
    float y = 0.0F;
    float dx = 0.0F;
    float dy = 0.0F;
    float mouse_x = 0.0F;
    float mouse_y = 0.0F;
    std::uint32_t which = 0U;
    std::uint8_t button = 0U;
    bool from_touch = false;
    bool wheel_flipped = false;
};

struct TouchData
{
    std::uint64_t touch_id = 0U;
    std::uint64_t finger_id = 0U;
    std::uint32_t window_id = 0U;
    float x = 0.0F;
    float y = 0.0F;
};

struct GamepadData
{
    std::uint32_t which = 0U;
    GamepadButton button = GamepadButton::Other;
    std::uint8_t axis = 0U;
    std::int16_t value = 0;
    bool down = false;
};

inline constexpr std::uint8_t kMouseButtonLeft = 1U;
inline constexpr std::uint8_t kMouseButtonRight = 3U;
inline constexpr std::int16_t kJoystickAxisMax = 32767;

struct HostEvent
{
    HostEventType type = HostEventType::None;
    std::uint32_t raw_type = 0U;
    std::uint64_t timestamp_ns = 0U;
    KeyEventData key{};
    PointerData pointer{};
    TouchData touch{};
    GamepadData gamepad{};
    const char* text = nullptr;
    int data1 = 0;
    int data2 = 0;
    const void* native = nullptr;
};

enum class HostEventPriority : std::uint8_t
{
    Window = 0,
    Input = 1,
    Overlay = 2,
    Count = 3,
};

class IEventListener
{
public:
    virtual ~IEventListener() = default;

    virtual void OnEvent(const HostEvent& event) = 0;
};

struct PointerButtonEvent
{
    bool is_down = false;
    bool is_up = false;
    bool is_left = false;
    bool is_right = false;
    float x = 0.0F;
    float y = 0.0F;
};

[[nodiscard]] bool ReadPointerButtonEvent(const HostEvent& event, PointerButtonEvent& out) noexcept;

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept;
void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept;

} // namespace platform
