#pragma once

#include "compat/psx/pad/pad_bits.h" // IWYU pragma: export
#include "engine/core/math/geometry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace platform::input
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

enum class TouchStickMode : std::uint8_t
{
    DPad = 0,
    Analog = 1,
};

enum class TouchVisibilityState : std::uint8_t
{
    Visible = 0,
    HiddenByUser = 1,
    HiddenByExternalInput = 2,
};

struct TouchLayoutInput
{
    core::math::Vec2 size{};
    core::math::Insets safe{};
    float units_per_point = 1.0F;
    bool shortcuts = false;
    float scale = 1.0F;
    int layout_preset = 1; // 0 = compact, 1 = standard, 2 = spread
};

struct TouchLayout
{
    std::array<core::math::Rect, kTouchControlCount> rects{};
    float size = 0.0F;

    [[nodiscard]] static TouchLayout Place(const TouchLayoutInput& in) noexcept;

    [[nodiscard]] const core::math::Rect& Rect(TouchControl control) const noexcept
    {
        return rects[static_cast<std::size_t>(control)];
    }

    [[nodiscard]] core::math::Rect ButtonFace(TouchControl control) const noexcept;
};

struct TouchPointer
{
    core::math::Vec2 position{};
    bool down = false;
    bool released = false;
};

class TouchPadController
{
public:
    static constexpr std::size_t kMaxFingers = 10U;
    static constexpr float kDefaultOpacity = 0.42F;

    void Configure(const TouchLayoutInput& in) noexcept;
    [[nodiscard]] bool FingerDown(std::uint64_t id, core::math::Vec2 position) noexcept;
    void FingerMove(std::uint64_t id, core::math::Vec2 position) noexcept;
    void FingerUp(std::uint64_t id) noexcept;
    void FingerCancel(std::uint64_t id) noexcept;
    void ReleaseAll() noexcept;
    void Latch() noexcept;
    void SetGamepadActive(bool active) noexcept;
    void SetExternalKeyboardMouseActive(bool active) noexcept;

    void SetStickMode(TouchStickMode mode) noexcept { m_stick_mode = mode; }

    [[nodiscard]] TouchStickMode StickMode() const noexcept { return m_stick_mode; }

    void SetOpacity(float opacity) noexcept;

    [[nodiscard]] float BaseOpacity() const noexcept { return m_base_opacity; }

    void SetAutoDim(bool enabled) noexcept;

    [[nodiscard]] bool AutoDim() const noexcept { return m_auto_dim; }

    [[nodiscard]] float IdleDimFactor() const noexcept { return m_idle_dim; }

    void TickFade(float dt_sec) noexcept;

    [[nodiscard]] float EffectiveOpacity() const noexcept
    {
        return m_base_opacity * m_pad_fade * m_idle_dim;
    }

    [[nodiscard]] bool ExternalInputHidden() const noexcept
    {
        return m_visibility == TouchVisibilityState::HiddenByExternalInput;
    }

    [[nodiscard]] TouchVisibilityState VisibilityState() const noexcept { return m_visibility; }

    [[nodiscard]] core::math::Vec2 StickOffset() const noexcept { return m_stick_offset; }

    [[nodiscard]] bool TakeTactilePulse() noexcept;

    [[nodiscard]] bool Shown() const noexcept
    {
        return m_visibility == TouchVisibilityState::Visible;
    }

    [[nodiscard]] bool Visible(TouchControl control) const noexcept;
    [[nodiscard]] bool Pressed(TouchControl control) const noexcept;

    [[nodiscard]] bool MenuHeld() const noexcept { return m_menu_held; }

    [[nodiscard]] const psx::PadDeviceState& State() const noexcept { return m_state; }

    [[nodiscard]] const TouchLayout& Layout() const noexcept { return m_layout; }

    [[nodiscard]] std::optional<TouchPointer> UIPointer() const noexcept;

private:
    struct Finger
    {
        std::uint64_t id = 0U;
        TouchControl control = TouchControl::Count;
        bool sampled = false;
        core::math::Vec2 position{};
    };

    [[nodiscard]] bool TakeFinger(std::uint64_t id, core::math::Vec2 position) noexcept;
    [[nodiscard]] Finger* FindFinger(std::uint64_t id) noexcept;
    void EndFinger(std::uint64_t id, bool canceled) noexcept;
    void SyncVisibilityState() noexcept;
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
    std::array<bool, kTouchControlCount> m_taps{};
    core::math::Vec2 m_tap_position{};
    core::math::Vec2 m_stick_offset{};
    TouchStickMode m_stick_mode = TouchStickMode::DPad;
    float m_base_opacity = kDefaultOpacity;
    float m_pad_fade = 1.0F;
    float m_idle_sec = 0.0F;
    float m_idle_dim = 1.0F;
    bool m_auto_dim = true;
    std::uint32_t m_prev_active_mask = 0U;
    std::uint32_t m_pending_pulses = 0U;
    bool m_menu_held = false;
    bool m_user_hidden = false;
    bool m_external_kbd_mouse = false;
    bool m_gamepad = false;
    TouchVisibilityState m_visibility = TouchVisibilityState::Visible;
};

} // namespace platform::input
