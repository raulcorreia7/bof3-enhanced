#include "platform/input/touch_pad.h"

#include "console/pad_bits.h"

#include "base/geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>

namespace frontend
{
namespace
{
using psx::PadToken;

constexpr float kWordUnits = 1.4F;
constexpr float kRoundUnits = 1.0F;
constexpr float kDPadUnits = 2.7F;
constexpr float kFaceSpacingUnits = 0.1F;
constexpr float kFaceUnits = (3.0F * kRoundUnits) + (2.0F * kFaceSpacingUnits);
constexpr float kClusterUnits = std::max(kDPadUnits, kFaceUnits);
constexpr float kGapUnits = 0.25F;
constexpr float kHalf = 0.5F;
constexpr float kMaxSizePoints = 64.0F;
constexpr float kEdgePoints = 12.0F;

constexpr float kDirectionSectors = 8.0F;
constexpr float kDirectionReach = 1.5F;
const float kDirectionCos =
    std::cos(kDirectionReach * 2.0F * std::numbers::pi_v<float> / kDirectionSectors);
constexpr float kDeadZoneRadiusShare = 0.2F;
constexpr float kFullTrigger = 1.0F;

constexpr std::array kLeftShoulders = {TouchControl::L2, TouchControl::L1};
constexpr std::array kRightShoulders = {TouchControl::R1, TouchControl::R2};
constexpr std::array kPlainShortcuts = {TouchControl::Toggle};
constexpr std::array kShellShortcuts = {TouchControl::Menu, TouchControl::Toggle,
                                        TouchControl::Wheel};
constexpr std::array kPlainSystem = {TouchControl::Select, TouchControl::Start};
constexpr std::array kShellSystem = {TouchControl::FastHold, TouchControl::Select,
                                     TouchControl::Start};

using Row = std::span<const TouchControl>;

struct ButtonToken
{
    TouchControl control;
    PadToken token;
};

constexpr std::array<ButtonToken, 10> kButtonTokens = {{
    {TouchControl::L1, PadToken::LeftShoulder},
    {TouchControl::R1, PadToken::RightShoulder},
    {TouchControl::Triangle, PadToken::North},
    {TouchControl::Square, PadToken::West},
    {TouchControl::Circle, PadToken::East},
    {TouchControl::Cross, PadToken::South},
    {TouchControl::Select, PadToken::Back},
    {TouchControl::Start, PadToken::Start},
    {TouchControl::FastHold, PadToken::LeftStick},
    {TouchControl::Wheel, PadToken::RightStick},
}};

constexpr std::size_t Index(TouchControl control) noexcept
{
    return static_cast<std::size_t>(control);
}

constexpr float Units(TouchControl control) noexcept
{
    return control == TouchControl::FastHold ? kRoundUnits : kWordUnits;
}

constexpr float Units(Row row) noexcept
{
    float total = kGapUnits * static_cast<float>(row.size() - 1U);
    for (const TouchControl control : row)
    {
        total += Units(control);
    }
    return total;
}

class Placer
{
public:
    Placer(TouchLayout& out, float size) noexcept
        : m_out(out), m_size(size), m_gap(size * kGapUnits)
    {
        m_out.size = size;
    }

    [[nodiscard]] float Span(Row row) const noexcept { return Units(row) * m_size; }

    [[nodiscard]] float Line() const noexcept { return m_size + m_gap; }

    void Run(Row row, core::Vec2 at) noexcept
    {
        for (const TouchControl control : row)
        {
            const float w = Units(control) * m_size;
            Set(control, at, {w, m_size});
            at.x += w + m_gap;
        }
    }

    void Clusters(const core::Rect& area) noexcept
    {
        const float dpad = kDPadUnits * m_size;
        Set(TouchControl::DPad, {area.x0, area.y1 - dpad}, {dpad, dpad});
        const float face = kFaceUnits * m_size;
        const float offset = (face - m_size) / 2.0F;
        const core::Vec2 corner{area.x1 - face, area.y1 - face};
        const core::Vec2 button{m_size, m_size};
        Set(TouchControl::Triangle, corner + core::Vec2{offset, 0.0F}, button);
        Set(TouchControl::Square, corner + core::Vec2{0.0F, offset}, button);
        Set(TouchControl::Circle, corner + core::Vec2{face - m_size, offset}, button);
        Set(TouchControl::Cross, corner + core::Vec2{offset, face - m_size}, button);
    }

private:
    void Set(TouchControl control, core::Vec2 origin, core::Vec2 extent) noexcept
    {
        const core::Vec2 end = origin + extent;
        m_out.rects[Index(control)] = core::Rect{origin.x, origin.y, end.x, end.y};
    }

    TouchLayout& m_out;
    float m_size;
    float m_gap;
};

float Fit(core::Vec2 area, float max_size, float row_units, float column_units) noexcept
{
    return std::max(0.0F, std::min({max_size, area.x / row_units, area.y / column_units}));
}

} // namespace

TouchLayout TouchLayout::Place(const TouchLayoutInput& in) noexcept
{
    const float edge = kEdgePoints * in.units_per_point;
    const core::Rect frame =
        core::Rect{0.0F, 0.0F, in.size.x, in.size.y}.Deflate(in.safe).Inset(edge);
    const core::Rect area{frame.x0, frame.y0, std::max(frame.x0, frame.x1),
                          std::max(frame.y0, frame.y1)};
    const core::Vec2 extent{area.W(), area.H()};
    const float middle = area.Centre().x;
    const Row shortcuts = in.shortcuts ? Row(kShellShortcuts) : Row(kPlainShortcuts);
    const Row system = in.shortcuts ? Row(kShellSystem) : Row(kPlainSystem);
    const float shoulders = Units(kLeftShoulders) + Units(kRightShoulders);
    const float clusters = kDPadUnits + kFaceUnits;
    const float max_size = kMaxSizePoints * in.units_per_point;

    const float wide =
        Fit(extent, max_size,
            std::max(shoulders + Units(shortcuts), (2.0F * kClusterUnits) + Units(system)) +
                (2.0F * kGapUnits),
            kRoundUnits + kGapUnits + kClusterUnits);
    const float stacked = Fit(
        extent, max_size,
        std::max({shoulders + kGapUnits, clusters + kGapUnits, Units(shortcuts), Units(system)}),
        kClusterUnits + (3.0F * (kRoundUnits + kGapUnits)));

    TouchLayout out;
    if (stacked > wide)
    {
        Placer place(out, stacked);
        place.Clusters(area);
        float y = area.y1 - (kClusterUnits * stacked) - place.Line();
        place.Run(system, {middle - (place.Span(system) * kHalf), y});
        y -= place.Line();
        place.Run(kLeftShoulders, {area.x0, y});
        place.Run(kRightShoulders, {area.x1 - place.Span(kRightShoulders), y});
        y -= place.Line();
        place.Run(shortcuts, {middle - (place.Span(shortcuts) * kHalf), y});
        return out;
    }
    Placer place(out, wide);
    place.Run(kLeftShoulders, area.Min());
    place.Run(kRightShoulders, {area.x1 - place.Span(kRightShoulders), area.y0});
    place.Run(shortcuts, {middle - (place.Span(shortcuts) * kHalf), area.y0});
    place.Clusters(area);
    place.Run(system, {middle - (place.Span(system) * kHalf), area.y1 - wide});
    return out;
}

void TouchPadController::Configure(const TouchLayoutInput& in) noexcept
{
    m_layout = TouchLayout::Place(in);
    ReleaseAll();
}

bool TouchPadController::Visible(TouchControl control) const noexcept
{
    if (m_layout.Rect(control).Empty())
    {
        return false;
    }
    return Shown() || control == TouchControl::Toggle || control == TouchControl::Menu;
}

bool TouchPadController::Pressed(TouchControl control) const noexcept
{
    return m_pressed[Index(control)];
}

bool TouchPadController::FingerDown(std::uint64_t id, core::Vec2 position) noexcept
{
    if (m_finger_count == m_fingers.size())
    {
        return false;
    }
    if (TakeFinger(id, position))
    {
        return true;
    }
    if (!m_pointer_id)
    {
        m_pointer_id = id;
        m_pointer = TouchPointer{.position = position, .down = true, .released = false};
    }
    return false;
}

bool TouchPadController::TakeFinger(std::uint64_t id, core::Vec2 position) noexcept
{
    for (std::size_t i = 0U; i < kTouchControlCount; ++i)
    {
        const auto control = static_cast<TouchControl>(i);
        if (!Visible(control) || !m_layout.rects[i].Contains(position))
        {
            continue;
        }
        if (control == TouchControl::Toggle)
        {
            m_shown = !m_shown;
            ReleaseControls();
        }
        m_fingers[m_finger_count++] = Finger{.id = id, .control = control, .position = position};
        Rebuild();
        return true;
    }
    return false;
}

void TouchPadController::FingerMove(std::uint64_t id, core::Vec2 position) noexcept
{
    if (m_pointer_id == id)
    {
        m_pointer.position = position;
        return;
    }
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i].position = position;
            Rebuild();
            return;
        }
    }
}

void TouchPadController::FingerUp(std::uint64_t id) noexcept
{
    if (m_pointer_id == id)
    {
        m_pointer_id.reset();
        m_pointer.down = false;
        m_pointer.released = true;
        return;
    }
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i] = m_fingers[--m_finger_count];
            Rebuild();
            return;
        }
    }
}

void TouchPadController::ReleaseAll() noexcept
{
    m_pointer_id.reset();
    m_pointer = {};
    m_latched = {};
    ReleaseControls();
}

void TouchPadController::ReleaseControls() noexcept
{
    m_finger_count = 0U;
    m_held = {};
    m_menu_held = false;
    Rebuild();
}

void TouchPadController::Latch() noexcept
{
    m_latched = m_pointer;
    m_pointer.released = false;
    m_held = m_state;
    m_menu_held = m_pressed[Index(TouchControl::Menu)];
}

std::optional<TouchPointer> TouchPadController::UIPointer() const noexcept
{
    if (!m_latched.down && !m_latched.released)
    {
        return std::nullopt;
    }
    return m_latched;
}

void TouchPadController::SetGamepadConnected(bool connected) noexcept
{
    if (m_gamepad != connected)
    {
        m_gamepad = connected;
        ReleaseControls();
    }
}

void TouchPadController::Rebuild() noexcept
{
    m_pressed = {};
    m_state = {};
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        const Finger& finger = m_fingers[i];
        m_pressed[Index(finger.control)] = true;
        if (finger.control != TouchControl::DPad)
        {
            continue;
        }
        const core::Rect& pad = m_layout.Rect(TouchControl::DPad);
        const core::Vec2 offset = finger.position - pad.Centre();
        const float length = offset.Length();
        if (length <= kDeadZoneRadiusShare * pad.W() * kHalf)
        {
            continue;
        }
        const core::Vec2 direction = offset * (1.0F / length);
        auto& buttons = m_state.buttons;
        buttons[static_cast<std::size_t>(PadToken::DpadUp)] |= direction.y < -kDirectionCos;
        buttons[static_cast<std::size_t>(PadToken::DpadDown)] |= direction.y > kDirectionCos;
        buttons[static_cast<std::size_t>(PadToken::DpadLeft)] |= direction.x < -kDirectionCos;
        buttons[static_cast<std::size_t>(PadToken::DpadRight)] |= direction.x > kDirectionCos;
    }
    for (const ButtonToken& entry : kButtonTokens)
    {
        m_state.buttons[static_cast<std::size_t>(entry.token)] |= m_pressed[Index(entry.control)];
    }
    m_state.left_trigger = m_pressed[Index(TouchControl::L2)] ? kFullTrigger : 0.0F;
    m_state.right_trigger = m_pressed[Index(TouchControl::R2)] ? kFullTrigger : 0.0F;
    for (std::size_t i = 0U; i < m_held.buttons.size(); ++i)
    {
        m_held.buttons[i] = m_held.buttons[i] || m_state.buttons[i];
    }
    m_held.left_trigger = std::max(m_held.left_trigger, m_state.left_trigger);
    m_held.right_trigger = std::max(m_held.right_trigger, m_state.right_trigger);
    m_menu_held = m_menu_held || m_pressed[Index(TouchControl::Menu)];
}

} // namespace frontend
