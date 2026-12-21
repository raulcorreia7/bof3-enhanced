#pragma once

#include "console/pad_bits.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace engine::ui
{

enum class NavKey : std::uint8_t
{
    Up,
    Down,
    Left,
    Right,
    Confirm,
    Back,
    TabPrev,
    TabNext,
    First,
    Last,
    Secondary,
    Search,
    CoarsePrev,
    CoarseNext,
    Count,
};

constexpr std::size_t kNavKeyCount = static_cast<std::size_t>(NavKey::Count);

using NavMask = std::uint16_t;

[[nodiscard]] constexpr NavMask Bit(NavKey k)
{
    return static_cast<NavMask>(1U << static_cast<unsigned>(k));
}

struct NavBinding
{
    psx::PadToken pad = psx::PadToken::None;
    std::string_view key;
    std::string_view alt;
};

inline constexpr std::array<NavBinding, kNavKeyCount> kNavBindings = {{
    {psx::PadToken::DpadUp, "Up", {}},
    {psx::PadToken::DpadDown, "Down", {}},
    {psx::PadToken::DpadLeft, "Left", {}},
    {psx::PadToken::DpadRight, "Right", {}},
    {psx::PadToken::South, "Return", "Space"},
    {psx::PadToken::East, "Escape", "Backspace"},
    {psx::PadToken::LeftShoulder, "Q", "PageUp"},
    {psx::PadToken::RightShoulder, "E", "PageDown"},
    {psx::PadToken::None, "Home", {}},
    {psx::PadToken::None, "End", {}},
    {psx::PadToken::West, "Delete", {}},
    {psx::PadToken::North, "/", {}},
    {psx::PadToken::LeftTrigger, {}, {}},
    {psx::PadToken::RightTrigger, {}, {}},
}};

inline constexpr NavMask kNavDirections = static_cast<NavMask>(
    static_cast<unsigned>(Bit(NavKey::Up)) | static_cast<unsigned>(Bit(NavKey::Down)) |
    static_cast<unsigned>(Bit(NavKey::Left)) | static_cast<unsigned>(Bit(NavKey::Right)));

// UI navigation uses its own stick curve so gameplay deadzones never affect menu feel.
inline constexpr float kUiStickPressDeadzone = 0.50F;
inline constexpr float kUiStickReleaseDeadzone = 0.32F;
inline constexpr float kUiStickAxisDominance = 1.25F;

// First press fires immediately; these govern the hold before repeat and the repeat interval.
inline constexpr float kUiRepeatDelayDigitalSec = 0.36F;
inline constexpr float kUiRepeatDelayAnalogSec = 0.44F;
inline constexpr float kUiRepeatIntervalDigitalSec = 0.14F;
inline constexpr float kUiRepeatIntervalAnalogSec = 0.17F;
inline constexpr float kUiRepeatMinIntervalSec = 0.09F;
inline constexpr float kUiRepeatDecay = 0.86F;
// Held navigation during a view/dialog transition is buffered, then re-engaged
// after this short debounce instead of being dropped until the key is released.
inline constexpr float kUiTransitionBufferSec = 0.30F;

struct NavSample
{
    NavMask digital = 0;
    NavMask analog = 0;

    [[nodiscard]] constexpr NavMask Held() const noexcept { return digital | analog; }
};

// Four-way analog stick filter with separate press/release thresholds and an axis lock.
class NavStickFilter
{
public:
    [[nodiscard]] NavMask Sample(float x, float y) noexcept;
    void Reset() noexcept;

private:
    enum class Axis : std::uint8_t
    {
        None,
        Horizontal,
        Vertical,
    };

    [[nodiscard]] static NavMask ChooseAxis(NavMask horizontal, NavMask vertical, Axis axis,
                                            float x_magnitude, float y_magnitude) noexcept;
    [[nodiscard]] static Axis AxisOf(NavMask held) noexcept;

    Axis m_axis = Axis::None;
    NavMask m_held = 0;
};

// Stateful sampler used by overlay, menus, pickers, and dialogs.
class NavSampler
{
public:
    [[nodiscard]] NavSample Sample(const psx::PadDeviceState& pad, std::span<const bool> keys = {},
                                   NavMask extra = 0) noexcept;
    void Reset() noexcept;

private:
    NavStickFilter m_stick;
};

enum class NavRepeatPhase : std::uint8_t
{
    Idle,
    InitialHold,
    Repeating,
};

struct NavRepeatState
{
    NavRepeatPhase phase = NavRepeatPhase::Idle;
    float timer = 0.0F;
    int repeat_count = 0;

    void Reset() noexcept;
    [[nodiscard]] bool Step(bool held, bool first_press, bool analog_only, float dt) noexcept;
};

class NavInput
{
public:
    static constexpr std::size_t kRepeatKeyCount = 6U;

    [[nodiscard]] NavMask Update(const NavSample& sample, float dt);
    [[nodiscard]] int StepMultiplier(NavMask fired) const noexcept;
    void Rearm(NavMask held);
    void Rearm();
    void RearmForTransition(NavMask held);
    void RearmForTransition();

private:
    NavMask m_prev = 0;
    NavMask m_suppressed = 0;
    float m_buffer_timer = 0.0F;
    bool m_buffer_held = false;
    std::array<NavRepeatState, kRepeatKeyCount> m_repeat{};
};

} // namespace engine::ui
