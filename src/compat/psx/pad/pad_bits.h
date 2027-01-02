#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace psx
{

enum class PadKind : std::uint8_t
{
    Other,
    PlayStation,
    Xbox,
    Switch,
};

enum class PadToken : std::uint8_t
{
    None = 0,
    South,
    East,
    West,
    North,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    LeftShoulder,
    RightShoulder,
    LeftTrigger,
    RightTrigger,
    LeftStick,
    RightStick,
    Start,
    Back,
    Guide,
    LeftStickUp,
    LeftStickDown,
    LeftStickLeft,
    LeftStickRight,
    RightStickUp,
    RightStickDown,
    RightStickLeft,
    RightStickRight,
    Count,
};

inline constexpr std::size_t kPadTokenCount = static_cast<std::size_t>(PadToken::Count);

struct PadDeviceState
{
    std::array<bool, kPadTokenCount> buttons{};
    float left_x = 0.0F;
    float left_y = 0.0F;
    float right_x = 0.0F;
    float right_y = 0.0F;
    float left_trigger = 0.0F;
    float right_trigger = 0.0F;
    bool east_confirm = false;
};

namespace detail
{
inline constexpr std::uint16_t kSelect = 1U << 0U;
inline constexpr std::uint16_t kL3 = 1U << 1U;
inline constexpr std::uint16_t kR3 = 1U << 2U;
inline constexpr std::uint16_t kStart = 1U << 3U;
inline constexpr std::uint16_t kUp = 1U << 4U;
inline constexpr std::uint16_t kRight = 1U << 5U;
inline constexpr std::uint16_t kDown = 1U << 6U;
inline constexpr std::uint16_t kLeft = 1U << 7U;
inline constexpr std::uint16_t kL2 = 1U << 8U;
inline constexpr std::uint16_t kR2 = 1U << 9U;
inline constexpr std::uint16_t kL1 = 1U << 10U;
inline constexpr std::uint16_t kR1 = 1U << 11U;
inline constexpr std::uint16_t kTriangle = 1U << 12U;
inline constexpr std::uint16_t kCircle = 1U << 13U;
inline constexpr std::uint16_t kCross = 1U << 14U;
inline constexpr std::uint16_t kSquare = 1U << 15U;

inline constexpr unsigned kByteSwapShift = 8U;

constexpr std::uint16_t FromPsyqMask(std::uint16_t psyq_mask) noexcept
{
    return static_cast<std::uint16_t>((psyq_mask >> kByteSwapShift) |
                                      (psyq_mask << kByteSwapShift));
}

constexpr std::uint16_t ToPsyqMask(std::uint16_t wire_mask) noexcept
{
    return FromPsyqMask(wire_mask);
}
} // namespace detail

struct DefaultPadBinding
{
    std::uint16_t bit;
    std::string_view key;
    std::string_view classic;
};

// Presets share the same wire order.
inline constexpr std::array<DefaultPadBinding, 16> kDefaultPadBindings = {{
    {psx::detail::kUp, "Up, W", "Up"},
    {psx::detail::kDown, "Down, S", "Down"},
    {psx::detail::kLeft, "Left, A", "Left"},
    {psx::detail::kRight, "Right, D", "Right"},
    {psx::detail::kCross, "Return, Space, Z", "Z"},
    {psx::detail::kCircle, "Left Shift, Right Shift, X", "X"},
    {psx::detail::kSquare, "I, C", "A"},
    {psx::detail::kTriangle, "F, Backspace, V", "S"},
    {psx::detail::kL1, "Q, PageUp", "Q"},
    {psx::detail::kR1, "E, PageDown", "W"},
    {psx::detail::kL2, "1, [", "1"},
    {psx::detail::kR2, "2, ]", "2"},
    {psx::detail::kL3, "3", "3"},
    {psx::detail::kR3, "4", "4"},
    {psx::detail::kStart, "T, Keypad Enter", "Return"},
    {psx::detail::kSelect, "M, \\", "Backspace"},
}};

} // namespace psx
