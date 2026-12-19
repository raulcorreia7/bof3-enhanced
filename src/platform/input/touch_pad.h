#pragma once

#include "console/pad_bits.h"

#include "base/geometry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace frontend
{

enum class TouchControl : std::uint8_t
{
    L2,
    L1,
    R1,
    R2,
    Menu,
    Toggle,
    Wheel,
    DPad,
    Triangle,
    Square,
    Circle,
    Cross,
    FastHold,
    Select,
    Start,
    Count,
};

inline constexpr std::size_t kTouchControlCount = static_cast<std::size_t>(TouchControl::Count);

struct TouchLayoutInput
{
    core::Vec2 size{};
    core::Insets safe{};
    float units_per_point = 1.0F;
    bool shortcuts = false;
};

struct TouchLayout
{
    std::array<core::Rect, kTouchControlCount> rects{};
    float size = 0.0F;

    [[nodiscard]] static TouchLayout Place(const TouchLayoutInput& in) noexcept;

    [[nodiscard]] const core::Rect& Rect(TouchControl control) const noexcept
    {
        return rects[static_cast<std::size_t>(control)];
    }
};

struct TouchPointer
{
    core::Vec2 position{};
    bool down = false;
    bool released = false;
};

class TouchPadController
{
public:
    static constexpr std::size_t kMaxFingers = 10U;

    void Configure(const TouchLayoutInput& in) noexcept;
    [[nodiscard]] bool FingerDown(std::uint64_t id, core::Vec2 position) noexcept;
    void FingerMove(std::uint64_t id, core::Vec2 position) noexcept;
    void FingerUp(std::uint64_t id) noexcept;
    void ReleaseAll() noexcept;
    void Latch() noexcept;
    void SetGamepadConnected(bool connected) noexcept;

    [[nodiscard]] bool Shown() const noexcept { return m_shown && !m_gamepad; }

    [[nodiscard]] bool Visible(TouchControl control) const noexcept;
    [[nodiscard]] bool Pressed(TouchControl control) const noexcept;

    [[nodiscard]] bool MenuHeld() const noexcept { return m_menu_held; }

    [[nodiscard]] const psx::PadDeviceState& State() const noexcept { return m_held; }

    [[nodiscard]] const TouchLayout& Layout() const noexcept { return m_layout; }

    [[nodiscard]] std::optional<TouchPointer> UIPointer() const noexcept;

private:
    struct Finger
    {
        std::uint64_t id = 0U;
        TouchControl control = TouchControl::Count;
        core::Vec2 position{};
    };

    [[nodiscard]] bool TakeFinger(std::uint64_t id, core::Vec2 position) noexcept;
    void ReleaseControls() noexcept;
    void Rebuild() noexcept;

    TouchLayout m_layout{};
    std::array<Finger, kMaxFingers> m_fingers{};
    std::size_t m_finger_count = 0U;
    std::array<bool, kTouchControlCount> m_pressed{};
    std::optional<std::uint64_t> m_pointer_id;
    TouchPointer m_pointer{};
    TouchPointer m_latched{};
    psx::PadDeviceState m_state{};
    psx::PadDeviceState m_held{};
    bool m_menu_held = false;
    bool m_shown = true;
    bool m_gamepad = false;
};

} // namespace frontend
