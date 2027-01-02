#include "engine/platform/input/touch_pad.h"

#include "compat/psx/pad/pad_bits.h"
#include "engine/core/math/geometry.h"
#include "engine/core/math/math.h"
#include "engine/platform/input/null_input.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <utility>

namespace platform::input
{
int NullPadInputSource::Sample(psx::PadDeviceState& out) const
{
    out = {};
    return 0;
}

namespace
{
using psx::PadToken;

constexpr float kRoundUnits = 1.0F;
constexpr float kShoulderWidthUnits = 1.38F;
constexpr float kSystemWidthUnits = 1.30F;
constexpr float kShoulderFaceHeight = 0.64F;
constexpr float kDockFaceHeight = 0.60F;
constexpr float kSystemFaceHeight = 0.56F;
constexpr float kDPadUnits = 3.0F;
constexpr float kFaceSpacingUnits = 0.04F;
constexpr float kFaceUnits = (3.0F * kRoundUnits) + (2.0F * kFaceSpacingUnits);
constexpr float kClusterUnits = std::max(kDPadUnits, kFaceUnits);
constexpr float kGapUnits = 0.17F;
constexpr float kHalf = 0.5F;
constexpr float kPhoneTargetPoints = 48.0F;
constexpr float kTabletTargetPoints = 64.0F;
constexpr float kTargetsAcrossShortEdge = 12.0F;
constexpr float kMinScale = 0.75F;
constexpr float kMaxScale = 1.35F;
constexpr float kMinOpacity = 0.15F;
constexpr float kMaxOpacity = 1.0F;
constexpr float kFadeOutDurationSec = 0.25F;
constexpr float kIdleDimDelaySec = 2.5F;
constexpr float kIdleDimMinFactor = 0.34F;
constexpr float kIdleDimFadeSpeed = 1.6F;
constexpr float kEdgePointsCompact = 12.0F;
constexpr float kEdgePointsStandard = 16.0F;
constexpr float kEdgePointsSpread = 20.0F;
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
    return control == TouchControl::Select || control == TouchControl::Start ? kSystemWidthUnits
                                                                             : kRoundUnits;
}

constexpr float Units(Row row) noexcept
{
    if (row.empty())
    {
        return 0.0F;
    }
    float total = kGapUnits * static_cast<float>(row.size() - 1U);
    for (const TouchControl control : row)
    {
        total += WidthUnits(control);
    }
    return total;
}

class Placer
{
public:
    Placer(TouchLayout& out, float size) noexcept : m_out(out), m_size(size) { m_out.size = size; }

    [[nodiscard]] float Span(Row row) const noexcept { return Units(row) * m_size; }

    void Run(Row row, core::math::Vec2 at) noexcept
    {
        for (const TouchControl control : row)
        {
            const float w = WidthUnits(control) * m_size;
            Set(control, at, {w, m_size});
            at.x += w + kGapUnits * m_size;
        }
    }

    void Clusters(const core::math::Rect& area) noexcept
    {
        const float dpad = kDPadUnits * m_size;
        const float dpad_y = area.y1 - dpad - ((kFaceUnits - kDPadUnits) * kHalf * m_size);
        Set(TouchControl::DPad, {area.x0, dpad_y}, {dpad, dpad});
        const float face = kFaceUnits * m_size;
        const float offset = (face - m_size) * kHalf;
        const core::math::Vec2 corner{area.x1 - face, area.y1 - face};
        const core::math::Vec2 button{m_size, m_size};
        Set(TouchControl::Triangle, corner + core::math::Vec2{offset, 0.0F}, button);
        Set(TouchControl::Square, corner + core::math::Vec2{0.0F, offset}, button);
        Set(TouchControl::Circle, corner + core::math::Vec2{face - m_size, offset}, button);
        Set(TouchControl::Cross, corner + core::math::Vec2{offset, face - m_size}, button);
    }

private:
    void Set(TouchControl control, core::math::Vec2 origin, core::math::Vec2 extent) noexcept
    {
        const core::math::Vec2 end = origin + extent;
        m_out.rects[Index(control)] = core::math::Rect{origin.x, origin.y, end.x, end.y};
    }

    TouchLayout& m_out;
    float m_size;
};

float Fit(core::math::Vec2 area, float max_size, float row_units, float column_units) noexcept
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
                             TouchControl current, core::math::Vec2 position) noexcept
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

void ApplyDPadFinger(const core::math::Rect& pad, core::math::Vec2 pos, TouchStickMode mode,
                     core::math::Vec2& stick_offset, psx::PadDeviceState& state) noexcept
{
    const float radius = std::max(1.0F, pad.W() * kHalf);
    const core::math::Vec2 offset = pos - pad.Centre();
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
    const core::math::Vec2 direction = offset * (1.0F / length);
    if (mode == TouchStickMode::Analog)
    {
        const float mag =
            core::math::Clamp((clamped_len - dead_radius) / (radius - dead_radius), 0.0F, 1.0F);
        state.left_x = direction.x * mag;
        state.left_y = direction.y * mag;
    }
    auto& buttons = state.buttons;
    buttons[static_cast<std::size_t>(PadToken::DpadUp)] |= direction.y < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadDown)] |= direction.y > kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadLeft)] |= direction.x < -kDirectionCos;
    buttons[static_cast<std::size_t>(PadToken::DpadRight)] |= direction.x > kDirectionCos;
}

} // namespace

core::math::Rect TouchLayout::ButtonFace(TouchControl control) const noexcept
{
    const auto& hit = Rect(control);
    if (control == TouchControl::DPad || IsFaceButton(control))
    {
        return hit;
    }
    // Keep labels compact without shrinking the touch target around them.
    const float height = IsShoulderControl(control) ? kShoulderFaceHeight
                         : IsDockControl(control)   ? kDockFaceHeight
                                                    : kSystemFaceHeight;
    const float pad = hit.H() * (1.0F - height) * kHalf;
    return hit.Deflate({.top = pad, .bottom = pad});
}

TouchLayout TouchLayout::Place(const TouchLayoutInput& in) noexcept
{
    const float scale = core::math::Clamp(in.scale, kMinScale, kMaxScale);
    const float short_side = std::min(in.size.x, in.size.y);
    const float target =
        std::clamp(short_side / kTargetsAcrossShortEdge, kPhoneTargetPoints * in.units_per_point,
                   kTabletTargetPoints * in.units_per_point);
    const float edge = EdgePointsForPreset(in.layout_preset) * target / kPhoneTargetPoints;
    core::math::Rect frame =
        core::math::Rect{0.0F, 0.0F, in.size.x, in.size.y}.Deflate(in.safe).Inset(edge);
    const float avail_h = std::max(0.0F, frame.y1 - frame.y0);
    const float bottom_lift =
        std::min(BottomLiftPointsForPreset(in.layout_preset) * in.units_per_point,
                 avail_h * kMaxBottomLiftShare);
    frame.y1 = std::max(frame.y0, frame.y1 - bottom_lift);
    const core::math::Rect area{frame.x0, frame.y0, std::max(frame.x0, frame.x1),
                                std::max(frame.y0, frame.y1)};
    const core::math::Vec2 extent{area.W(), area.H()};
    const Row shortcuts = in.shortcuts ? Row(kShellShortcuts) : Row(kPlainShortcuts);
    const Row system = in.shortcuts ? Row(kShellSystem) : Row(kPlainSystem);
    const float shoulders = Units(kLeftShoulders) + Units(kRightShoulders);
    const float max_size = target * scale;
    const float wide =
        Fit(extent, max_size,
            std::max(shoulders + Units(shortcuts), (2.0F * kClusterUnits) + Units(system)) +
                (2.0F * kGapUnits),
            kRoundUnits + kGapUnits + kClusterUnits);
    const float stacked_h = kClusterUnits + 3.0F * (kRoundUnits + kGapUnits);
    const float stacked =
        Fit(extent, max_size,
            std::max({shoulders + kGapUnits, (kDPadUnits + kFaceUnits) + kGapUnits,
                      Units(shortcuts), Units(system)}),
            stacked_h);
    TouchLayout out;
    const float size = std::max(wide, stacked);
    const float middle = area.Centre().x;
    // On a narrow screen, keep the shoulders next to the thumbs and group utilities above play.
    const float shoulders_y =
        stacked > wide ? area.y1 - (kClusterUnits + kGapUnits + kRoundUnits) * size : area.y0;
    const float system_y =
        stacked > wide ? area.y0 + (kRoundUnits + kGapUnits) * size : area.y1 - size;
    Placer place(out, size);
    place.Run(kLeftShoulders, {area.x0, shoulders_y});
    place.Run(kRightShoulders, {area.x1 - place.Span(kRightShoulders), shoulders_y});
    place.Run(shortcuts, {middle - (place.Span(shortcuts) * kHalf), area.y0});
    place.Clusters(area);
    place.Run(system, {middle - (place.Span(system) * kHalf), system_y});
    return out;
}

void TouchPadController::Configure(const TouchLayoutInput& in) noexcept
{
    m_layout = TouchLayout::Place(in);
    ReleaseAll();
}

void TouchPadController::SetOpacity(float opacity) noexcept
{
    m_base_opacity = core::math::Clamp(opacity, kMinOpacity, kMaxOpacity);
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
    const bool external_hidden = ExternalInputHidden();
    if (!external_hidden)
    {
        m_pad_fade = 1.0F;
    }
    else
    {
        const float step = dt / kFadeOutDurationSec;
        m_pad_fade = std::max(0.0F, m_pad_fade - step);
    }
    if (!m_auto_dim || m_finger_count > 0U || m_pointer.down || external_hidden)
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
    return std::exchange(m_pending_pulses, 0U) != 0U;
}

bool TouchPadController::Visible(TouchControl control) const noexcept
{
    constexpr float kHiddenFadeThreshold = 0.01F;
    if (m_layout.Rect(control).Empty())
    {
        return false;
    }
    if (ExternalInputHidden() && m_pad_fade <= kHiddenFadeThreshold)
    {
        return false;
    }
    return Shown() || control == TouchControl::Toggle || control == TouchControl::Menu;
}

bool TouchPadController::Pressed(TouchControl control) const noexcept
{
    return m_pressed[Index(control)];
}

TouchPadController::Finger* TouchPadController::FindFinger(std::uint64_t id) noexcept
{
    const auto active = std::span(m_fingers).first(m_finger_count);
    const auto it = std::ranges::find(active, id, &Finger::id);
    return it == active.end() ? nullptr : &*it;
}

bool TouchPadController::FingerDown(std::uint64_t id, core::math::Vec2 position) noexcept
{
    m_idle_sec = 0.0F;
    m_idle_dim = 1.0F;
    if (m_external_kbd_mouse || m_gamepad)
    {
        m_gamepad = false;
        m_external_kbd_mouse = false;
        SyncVisibilityState();
    }
    if (m_pointer_id == id || m_finger_count == m_fingers.size())
    {
        return false;
    }
    if (FindFinger(id) != nullptr || TakeFinger(id, position))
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

bool TouchPadController::TakeFinger(std::uint64_t id, core::math::Vec2 position) noexcept
{
    for (std::size_t i = 0U; i < kTouchControlCount; ++i)
    {
        const auto control = static_cast<TouchControl>(i);
        if (!Visible(control) || !m_layout.rects[i].Contains(position))
        {
            continue;
        }
        if (control == TouchControl::DPad && Pressed(control))
        {
            // One thumb owns the stick until lifted. Consume extra contacts without a UI click.
            return true;
        }
        if (control == TouchControl::Toggle)
        {
            m_user_hidden = !m_user_hidden;
            SyncVisibilityState();
            ReleaseControls();
        }
        m_fingers[m_finger_count++] = Finger{.id = id, .control = control, .position = position};
        Rebuild();
        return true;
    }
    return false;
}

void TouchPadController::FingerMove(std::uint64_t id, core::math::Vec2 position) noexcept
{
    m_idle_sec = 0.0F;
    m_idle_dim = 1.0F;
    if (m_pointer_id == id)
    {
        m_pointer.position = position;
        return;
    }
    if (Finger* finger = FindFinger(id))
    {
        finger->position = position;
        const auto control = RollFaceControl(m_layout, *this, finger->control, position);
        if (control != finger->control)
        {
            finger->control = control;
            finger->sampled = false;
        }
        Rebuild();
    }
}

void TouchPadController::FingerUp(std::uint64_t id) noexcept
{
    EndFinger(id, false);
}

void TouchPadController::FingerCancel(std::uint64_t id) noexcept
{
    EndFinger(id, true);
}

void TouchPadController::EndFinger(std::uint64_t id, bool canceled) noexcept
{
    if (m_pointer_id == id)
    {
        m_pointer_id.reset();
        m_pointer.down = false;
        m_pointer.released = !canceled;
        if (canceled)
        {
            m_latched = {};
        }
        return;
    }
    Finger* finger = FindFinger(id);
    if (!finger)
    {
        return;
    }
    // Preserve only taps that began and ended between two game polls.
    if (!canceled && !finger->sampled)
    {
        m_taps[Index(finger->control)] = true;
        if (finger->control == TouchControl::DPad)
        {
            m_tap_position = finger->position;
        }
    }
    const auto previous = m_prev_active_mask;
    *finger = m_fingers[--m_finger_count];
    Rebuild();
    if (canceled)
    {
        m_pending_pulses &= ~(previous & ~m_prev_active_mask);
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
    m_taps = {};
    m_pending_pulses = 0U;
    Rebuild();
}

void TouchPadController::Latch() noexcept
{
    m_latched = m_pointer;
    m_pointer.released = false;
    for (std::size_t i = 0; i < m_finger_count; ++i)
    {
        m_fingers[i].sampled = true;
    }
    if (std::ranges::contains(m_taps, true))
    {
        m_taps = {};
        Rebuild();
    }
}

std::optional<TouchPointer> TouchPadController::UIPointer() const noexcept
{
    if (!m_latched.down && !m_latched.released)
    {
        return std::nullopt;
    }
    return m_latched;
}

void TouchPadController::SyncVisibilityState() noexcept
{
    TouchVisibilityState next = TouchVisibilityState::Visible;
    if (m_gamepad || m_external_kbd_mouse)
    {
        next = TouchVisibilityState::HiddenByExternalInput;
    }
    else if (m_user_hidden)
    {
        next = TouchVisibilityState::HiddenByUser;
    }
    if (m_visibility == next)
    {
        return;
    }
    m_visibility = next;
    if (next == TouchVisibilityState::HiddenByExternalInput)
    {
        ReleaseControls();
    }
    else
    {
        m_pad_fade = 1.0F;
        m_idle_sec = 0.0F;
        m_idle_dim = 1.0F;
    }
}

void TouchPadController::SetGamepadActive(bool active) noexcept
{
    m_gamepad = active;
    SyncVisibilityState();
}

void TouchPadController::SetExternalKeyboardMouseActive(bool active) noexcept
{
    m_external_kbd_mouse = active;
    SyncVisibilityState();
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
    const std::uint32_t next_mask = ComputeActiveMask(m_pressed, m_state);
    m_pending_pulses |= next_mask & ~m_prev_active_mask;
    m_prev_active_mask = next_mask;
    if (m_taps[Index(TouchControl::DPad)] && !Pressed(TouchControl::DPad))
    {
        core::math::Vec2 offset{};
        ApplyDPadFinger(m_layout.Rect(TouchControl::DPad), m_tap_position, m_stick_mode, offset,
                        m_state);
    }
    const auto held = [&](TouchControl control)
    { return Pressed(control) || m_taps[Index(control)]; };
    for (const ButtonToken& entry : kButtonTokens)
    {
        m_state.buttons[static_cast<std::size_t>(entry.token)] = held(entry.control);
    }
    m_state.left_trigger = held(TouchControl::L2) ? kFullTrigger : 0.0F;
    m_state.right_trigger = held(TouchControl::R2) ? kFullTrigger : 0.0F;
    m_menu_held = held(TouchControl::Menu);
}

} // namespace platform::input
