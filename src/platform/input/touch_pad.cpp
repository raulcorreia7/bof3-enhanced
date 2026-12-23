#include "platform/input/touch_pad.h"

#include "console/pad_bits.h"

#include "base/geometry.h"
#include "base/math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <utility>

namespace platform
{
namespace
{
using psx::PadToken;

constexpr float kRoundUnits = 1.0F;
constexpr float kShoulderWidthUnits = 1.04F;
constexpr float kShoulderHeightUnits = 0.48F;
constexpr float kShoulderGapUnits = 0.14F;
constexpr float kDockItemWidthUnits = 0.78F;
constexpr float kDockHeightUnits = 0.42F;
constexpr float kDockGapUnits = 0.08F;
constexpr float kSystemHeightUnits = 0.38F;
constexpr float kSystemGapUnits = 0.12F;
constexpr float kFastHoldWidthUnits = 0.78F;
constexpr float kSelectWidthUnits = 0.86F;
constexpr float kStartWidthUnits = 0.94F;
constexpr float kDPadUnits = 2.38F;
constexpr float kFaceSpacingUnits = 0.12F;
constexpr float kFaceUnits = (3.0F * kRoundUnits) + (2.0F * kFaceSpacingUnits);
constexpr float kClusterUnits = std::max(kDPadUnits, kFaceUnits);
constexpr float kGapUnits = 0.20F;
constexpr float kHalf = 0.5F;
constexpr float kMaxSizePoints = 52.0F;
constexpr float kMinScale = 0.75F;
constexpr float kMaxScale = 1.35F;
constexpr float kMinOpacity = 0.15F;
constexpr float kMaxOpacity = 1.0F;
constexpr float kFadeOutDurationSec = 0.25F;
constexpr float kIdleDimDelaySec = 3.5F;
constexpr float kIdleDimMinFactor = 0.48F;
constexpr float kIdleDimFadeSpeed = 1.6F;
constexpr float kEdgePointsCompact = 10.0F;
constexpr float kEdgePointsStandard = 14.0F;
constexpr float kEdgePointsSpread = 18.0F;
constexpr float kCompactBottomLiftPoints = 24.0F;
constexpr float kStandardBottomLiftPoints = 14.0F;
constexpr float kSpreadBottomLiftPoints = 10.0F;
constexpr float kMaxBottomLiftShare = 0.14F;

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

constexpr bool IsFaceButton(TouchControl control) noexcept
{
    return control == TouchControl::Triangle || control == TouchControl::Square ||
           control == TouchControl::Circle || control == TouchControl::Cross;
}

constexpr bool IsShoulderControl(TouchControl control) noexcept
{
    return control == TouchControl::L2 || control == TouchControl::L1 ||
           control == TouchControl::R1 || control == TouchControl::R2;
}

constexpr bool IsDockControl(TouchControl control) noexcept
{
    return control == TouchControl::Menu || control == TouchControl::Toggle ||
           control == TouchControl::Wheel;
}

constexpr float WidthUnits(TouchControl control) noexcept
{
    if (IsShoulderControl(control))
    {
        return kShoulderWidthUnits;
    }
    if (IsDockControl(control))
    {
        return kDockItemWidthUnits;
    }
    if (control == TouchControl::FastHold)
    {
        return kFastHoldWidthUnits;
    }
    if (control == TouchControl::Select)
    {
        return kSelectWidthUnits;
    }
    if (control == TouchControl::Start)
    {
        return kStartWidthUnits;
    }
    return kRoundUnits;
}

constexpr float HeightUnits(TouchControl control) noexcept
{
    if (IsShoulderControl(control))
    {
        return kShoulderHeightUnits;
    }
    if (IsDockControl(control))
    {
        return kDockHeightUnits;
    }
    if (control == TouchControl::FastHold || control == TouchControl::Select ||
        control == TouchControl::Start)
    {
        return kSystemHeightUnits;
    }
    return kRoundUnits;
}

constexpr float RowGapUnits(Row row) noexcept
{
    if (row.empty())
    {
        return kGapUnits;
    }
    if (IsDockControl(row.front()))
    {
        return kDockGapUnits;
    }
    if (IsShoulderControl(row.front()))
    {
        return kShoulderGapUnits;
    }
    return kSystemGapUnits;
}

constexpr float Units(Row row) noexcept
{
    if (row.empty())
    {
        return 0.0F;
    }
    float total = RowGapUnits(row) * static_cast<float>(row.size() - 1U);
    for (const TouchControl control : row)
    {
        total += WidthUnits(control);
    }
    return total;
}

constexpr float RowHeightUnits(Row row) noexcept
{
    return row.empty() ? 0.0F : HeightUnits(row.front());
}

class Placer
{
public:
    Placer(TouchLayout& out, float size) noexcept : m_out(out), m_size(size) { m_out.size = size; }

    [[nodiscard]] float Span(Row row) const noexcept { return Units(row) * m_size; }

    [[nodiscard]] float RowHeight(Row row) const noexcept { return RowHeightUnits(row) * m_size; }

    [[nodiscard]] float Gap() const noexcept { return kGapUnits * m_size; }

    void Run(Row row, core::Vec2 at) noexcept
    {
        const float gap = RowGapUnits(row) * m_size;
        for (const TouchControl control : row)
        {
            const float w = WidthUnits(control) * m_size;
            const float h = HeightUnits(control) * m_size;
            Set(control, at, {w, h});
            at.x += w + gap;
        }
    }

    void Clusters(const core::Rect& area) noexcept
    {
        const float dpad = kDPadUnits * m_size;
        const float dpad_y = area.y1 - dpad - ((kFaceUnits - kDPadUnits) * kHalf * m_size);
        Set(TouchControl::DPad, {area.x0, dpad_y}, {dpad, dpad});
        const float face = kFaceUnits * m_size;
        const float offset = (face - m_size) * kHalf;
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
};

float Fit(core::Vec2 area, float max_size, float row_units, float column_units) noexcept
{
    return std::max(0.0F, std::min({max_size, area.x / row_units, area.y / column_units}));
}

float EdgePointsForPreset(int preset) noexcept
{
    if (preset <= 0)
    {
        return kEdgePointsCompact;
    }
    if (preset >= 2)
    {
        return kEdgePointsSpread;
    }
    return kEdgePointsStandard;
}

float BottomLiftPointsForPreset(int preset) noexcept
{
    if (preset <= 0)
    {
        return kCompactBottomLiftPoints;
    }
    if (preset >= 2)
    {
        return kSpreadBottomLiftPoints;
    }
    return kStandardBottomLiftPoints;
}

std::uint32_t ComputeActiveMask(const std::array<bool, kTouchControlCount>& pressed,
                                const psx::PadDeviceState& state) noexcept
{
    std::uint32_t mask = 0U;
    for (std::size_t i = 0U; i < kTouchControlCount; ++i)
    {
        if (pressed[i] && static_cast<TouchControl>(i) != TouchControl::DPad)
        {
            mask |= (1U << i);
        }
    }
    constexpr std::array<PadToken, 4> kDirs = {
        PadToken::DpadUp,
        PadToken::DpadDown,
        PadToken::DpadLeft,
        PadToken::DpadRight,
    };
    for (std::size_t i = 0U; i < kDirs.size(); ++i)
    {
        if (state.buttons[static_cast<std::size_t>(kDirs[i])])
        {
            mask |= (1U << (kTouchControlCount + i));
        }
    }
    return mask;
}

TouchControl RollFaceControl(const TouchLayout& layout, const TouchPadController& pad,
                             TouchControl current, core::Vec2 position) noexcept
{
    if (!IsFaceButton(current))
    {
        return current;
    }
    constexpr std::array<TouchControl, 4> kFaces = {
        TouchControl::Triangle,
        TouchControl::Square,
        TouchControl::Circle,
        TouchControl::Cross,
    };
    for (const TouchControl candidate : kFaces)
    {
        if (candidate != current && pad.Visible(candidate) &&
            layout.Rect(candidate).Contains(position))
        {
            return candidate;
        }
    }
    return current;
}

void ApplyDPadFinger(const core::Rect& pad, core::Vec2 pos, TouchStickMode mode,
                     core::Vec2& stick_offset, psx::PadDeviceState& state) noexcept
{
    const float radius = std::max(1.0F, pad.W() * kHalf);
    const core::Vec2 offset = pos - pad.Centre();
    const float length = offset.Length();
    const float dead_radius = kDeadZoneRadiusShare * radius;
    const float clamped_len = std::min(length, radius);
    if (length > 0.0F)
    {
        stick_offset = offset * (clamped_len / (length * radius));
    }
    if (length <= dead_radius)
    {
        return;
    }
    const core::Vec2 direction = offset * (1.0F / length);
    if (mode == TouchStickMode::Analog)
    {
        const float mag =
            core::Clamp((clamped_len - dead_radius) / (radius - dead_radius), 0.0F, 1.0F);
        state.left_x = direction.x * mag;
        state.left_y = direction.y * mag;
    }
    auto& buttons = state.buttons;
    buttons[static_cast<std::size_t>(PadToken::DpadUp)] |= direction.y < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadDown)] |= direction.y > kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadLeft)] |= direction.x < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadRight)] |= direction.x > kDirectionCos;
}

void MergeHeldState(psx::PadDeviceState& held, const psx::PadDeviceState& state) noexcept
{
    for (std::size_t i = 0U; i < held.buttons.size(); ++i)
    {
        held.buttons[i] = held.buttons[i] || state.buttons[i];
    }
    held.left_trigger = std::max(held.left_trigger, state.left_trigger);
    held.right_trigger = std::max(held.right_trigger, state.right_trigger);
    if (std::fabs(state.left_x) >= std::fabs(held.left_x))
    {
        held.left_x = state.left_x;
    }
    if (std::fabs(state.left_y) >= std::fabs(held.left_y))
    {
        held.left_y = state.left_y;
    }
}

void PlaceStackedRows(TouchLayout& out, float size, const core::Rect& area, Row shortcuts,
                      Row system) noexcept
{
    const float middle = area.Centre().x;
    Placer place(out, size);
    place.Clusters(area);
    float y = area.y1 - (kClusterUnits * size) - place.Gap() - place.RowHeight(system);
    place.Run(system, {middle - (place.Span(system) * kHalf), y});
    y -= place.Gap() + place.RowHeight(kLeftShoulders);
    place.Run(kLeftShoulders, {area.x0, y});
    place.Run(kRightShoulders, {area.x1 - place.Span(kRightShoulders), y});
    y -= place.Gap() + place.RowHeight(shortcuts);
    place.Run(shortcuts, {middle - (place.Span(shortcuts) * kHalf), y});
}

void PlaceWideRows(TouchLayout& out, float size, const core::Rect& area, Row shortcuts,
                   Row system) noexcept
{
    const float middle = area.Centre().x;
    Placer place(out, size);
    const float dock_y = area.y0 + ((kShoulderHeightUnits - kDockHeightUnits) * kHalf * size);
    place.Run(kLeftShoulders, area.Min());
    place.Run(kRightShoulders, {area.x1 - place.Span(kRightShoulders), area.y0});
    place.Run(shortcuts, {middle - (place.Span(shortcuts) * kHalf), dock_y});
    place.Clusters(area);
    place.Run(system, {middle - (place.Span(system) * kHalf), area.y1 - place.RowHeight(system)});
}

} // namespace

TouchLayout TouchLayout::Place(const TouchLayoutInput& in) noexcept
{
    const float scale = core::Clamp(in.scale, kMinScale, kMaxScale);
    const float edge = EdgePointsForPreset(in.layout_preset) * in.units_per_point;
    core::Rect frame = core::Rect{0.0F, 0.0F, in.size.x, in.size.y}.Deflate(in.safe).Inset(edge);
    const float avail_h = std::max(0.0F, frame.y1 - frame.y0);
    const float bottom_lift =
        std::min(BottomLiftPointsForPreset(in.layout_preset) * in.units_per_point,
                 avail_h * kMaxBottomLiftShare);
    frame.y1 = std::max(frame.y0, frame.y1 - bottom_lift);
    const core::Rect area{frame.x0, frame.y0, std::max(frame.x0, frame.x1),
                          std::max(frame.y0, frame.y1)};
    const core::Vec2 extent{area.W(), area.H()};
    const Row shortcuts = in.shortcuts ? Row(kShellShortcuts) : Row(kPlainShortcuts);
    const Row system = in.shortcuts ? Row(kShellSystem) : Row(kPlainSystem);
    const float shoulders = Units(kLeftShoulders) + Units(kRightShoulders);
    const float max_size = kMaxSizePoints * in.units_per_point * scale;
    const float wide_row_h = std::max(kShoulderHeightUnits, kDockHeightUnits);
    const float wide =
        Fit(extent, max_size,
            std::max(shoulders + Units(shortcuts), (2.0F * kClusterUnits) + Units(system)) +
                (2.0F * kGapUnits),
            wide_row_h + kGapUnits + kClusterUnits);
    const float stacked_h = kClusterUnits + kSystemHeightUnits + kShoulderHeightUnits +
                            kDockHeightUnits + (3.0F * kGapUnits);
    const float stacked =
        Fit(extent, max_size,
            std::max({shoulders + kGapUnits, (kDPadUnits + kFaceUnits) + kGapUnits,
                      Units(shortcuts), Units(system)}),
            stacked_h);
    TouchLayout out;
    if (stacked > wide)
    {
        PlaceStackedRows(out, stacked, area, shortcuts, system);
        return out;
    }
    PlaceWideRows(out, wide, area, shortcuts, system);
    return out;
}

void TouchPadController::Configure(const TouchLayoutInput& in) noexcept
{
    m_layout = TouchLayout::Place(in);
    ReleaseAll();
}

void TouchPadController::SetOpacity(float opacity) noexcept
{
    m_base_opacity = core::Clamp(opacity, kMinOpacity, kMaxOpacity);
}

void TouchPadController::SetAutoDim(bool enabled) noexcept
{
    m_auto_dim = enabled;
    if (!enabled)
    {
        m_idle_sec = 0.0F;
        m_idle_dim = 1.0F;
    }
}

void TouchPadController::TickFade(float dt_sec) noexcept
{
    const float dt = std::max(0.0F, dt_sec);
    if (!m_gamepad)
    {
        m_pad_fade = 1.0F;
    }
    else
    {
        const float step = dt / kFadeOutDurationSec;
        m_pad_fade = std::max(0.0F, m_pad_fade - step);
    }
    if (!m_auto_dim || m_finger_count > 0U || m_pointer.down || m_gamepad)
    {
        m_idle_sec = 0.0F;
        m_idle_dim = 1.0F;
        return;
    }
    m_idle_sec += dt;
    if (m_idle_sec >= kIdleDimDelaySec)
    {
        m_idle_dim = std::max(kIdleDimMinFactor, m_idle_dim - (dt * kIdleDimFadeSpeed));
    }
    else
    {
        m_idle_dim = 1.0F;
    }
}

bool TouchPadController::TakeTactilePulse() noexcept
{
    return std::exchange(m_tactile_pulse, false);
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
    m_idle_sec = 0.0F;
    m_idle_dim = 1.0F;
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
    m_idle_sec = 0.0F;
    m_idle_dim = 1.0F;
    if (m_pointer_id == id)
    {
        m_pointer.position = position;
        return;
    }
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id != id)
        {
            continue;
        }
        m_fingers[i].position = position;
        m_fingers[i].control = RollFaceControl(m_layout, *this, m_fingers[i].control, position);
        Rebuild();
        return;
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
    m_idle_sec = 0.0F;
    m_idle_dim = 1.0F;
    ReleaseControls();
}

void TouchPadController::ReleaseControls() noexcept
{
    m_finger_count = 0U;
    m_held = {};
    m_stick_offset = {};
    m_menu_held = false;
    m_prev_active_mask = 0U;
    m_tactile_pulse = false;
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
        if (!connected)
        {
            // Instant restore when physical controller disconnects.
            m_pad_fade = 1.0F;
            m_idle_sec = 0.0F;
            m_idle_dim = 1.0F;
        }
        ReleaseControls();
    }
}

void TouchPadController::Rebuild() noexcept
{
    m_pressed = {};
    m_state = {};
    m_stick_offset = {};
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        const Finger& finger = m_fingers[i];
        m_pressed[Index(finger.control)] = true;
        if (finger.control == TouchControl::DPad)
        {
            ApplyDPadFinger(m_layout.Rect(TouchControl::DPad), finger.position, m_stick_mode,
                            m_stick_offset, m_state);
        }
    }
    for (const ButtonToken& entry : kButtonTokens)
    {
        m_state.buttons[static_cast<std::size_t>(entry.token)] |= m_pressed[Index(entry.control)];
    }
    m_state.left_trigger = m_pressed[Index(TouchControl::L2)] ? kFullTrigger : 0.0F;
    m_state.right_trigger = m_pressed[Index(TouchControl::R2)] ? kFullTrigger : 0.0F;
    const std::uint32_t next_mask = ComputeActiveMask(m_pressed, m_state);
    if ((next_mask & ~m_prev_active_mask) != 0U)
    {
        m_tactile_pulse = true;
    }
    m_prev_active_mask = next_mask;
    MergeHeldState(m_held, m_state);
    m_menu_held = m_menu_held || m_pressed[Index(TouchControl::Menu)];
}

TouchControl RollFaceControl(const TouchLayout& layout, const TouchPadController& pad,
                             TouchControl current, core::Vec2 position) noexcept
{
    if (!IsFaceButton(current))
    {
        return current;
    }
    constexpr std::array<TouchControl, 4> kFaces = {
        TouchControl::Triangle,
        TouchControl::Square,
        TouchControl::Circle,
        TouchControl::Cross,
    };
    for (const TouchControl candidate : kFaces)
    {
        if (candidate != current && pad.Visible(candidate) &&
            layout.Rect(candidate).Contains(position))
        {
            return candidate;
        }
    }
    return current;
}

void ApplyDPadFinger(const core::Rect& pad, core::Vec2 pos, TouchStickMode mode,
                     core::Vec2& stick_offset, psx::PadDeviceState& state) noexcept
{
    const float radius = std::max(1.0F, pad.W() * kHalf);
    const core::Vec2 offset = pos - pad.Centre();
    const float length = offset.Length();
    const float dead_radius = kDeadZoneRadiusShare * radius;
    const float clamped_len = std::min(length, radius);
    if (length > 0.0F)
    {
        stick_offset = offset * (clamped_len / (length * radius));
    }
    if (length <= dead_radius)
    {
        return;
    }
    const core::Vec2 direction = offset * (1.0F / length);
    if (mode == TouchStickMode::Analog)
    {
        const float mag =
            core::Clamp((clamped_len - dead_radius) / (radius - dead_radius), 0.0F, 1.0F);
        state.left_x = direction.x * mag;
        state.left_y = direction.y * mag;
    }
    auto& buttons = state.buttons;
    buttons[static_cast<std::size_t>(PadToken::DpadUp)] |= direction.y < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadDown)] |= direction.y > kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadLeft)] |= direction.x < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadRight)] |= direction.x > kDirectionCos;
}

void MergeHeldState(psx::PadDeviceState& held, const psx::PadDeviceState& state) noexcept
{
    for (std::size_t i = 0U; i < held.buttons.size(); ++i)
    {
        held.buttons[i] = held.buttons[i] || state.buttons[i];
    }
    held.left_trigger = std::max(held.left_trigger, state.left_trigger);
    held.right_trigger = std::max(held.right_trigger, state.right_trigger);
    if (std::fabs(state.left_x) >= std::fabs(held.left_x))
    {
        held.left_x = state.left_x;
    }
    if (std::fabs(state.left_y) >= std::fabs(held.left_y))
    {
        held.left_y = state.left_y;
    }
}

} // namespace platform
