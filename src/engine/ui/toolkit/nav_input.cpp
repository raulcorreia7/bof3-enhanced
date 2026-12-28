#include "engine/ui/toolkit/nav_input.h"

#include "compat/psx/pad/pad_bits.h"
#include "engine/platform/api/host_os.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <utility>

namespace ui
{
namespace
{
struct NavKeyCodes
{
    int key = 0;
    int alt = 0;
};

const std::array<NavKeyCodes, kNavKeyCount>& ResolvedNavKeys()
{
    static const auto s_codes = []
    {
        std::array<NavKeyCodes, kNavKeyCount> out{};
        for (std::size_t i = 0; i < kNavKeyCount; ++i)
        {
            out[i].key = platform::HostOs().ResolveKeyScancode(kNavBindings[i].key);
            out[i].alt = platform::HostOs().ResolveKeyScancode(kNavBindings[i].alt);
        }
        return out;
    }();
    return s_codes;
}

bool KeyDown(std::span<const bool> keys, int code) noexcept
{
    return code > 0 && std::cmp_less(code, keys.size()) && keys[static_cast<std::size_t>(code)];
}

NavMask CancelOppositeDirections(NavMask held) noexcept
{
    for (const auto& [a, b] :
         {std::pair{NavKey::Up, NavKey::Down}, std::pair{NavKey::Left, NavKey::Right}})
    {
        const auto bit_a = static_cast<unsigned>(Bit(a));
        const auto bit_b = static_cast<unsigned>(Bit(b));
        if ((static_cast<unsigned>(held) & bit_a) != 0U &&
            (static_cast<unsigned>(held) & bit_b) != 0U)
        {
            held = static_cast<NavMask>(static_cast<unsigned>(held) & ~(bit_a | bit_b));
        }
    }
    return held;
}

constexpr std::array<NavKey, NavInput::kRepeatKeyCount> kRepeatableNavKeys = {
    NavKey::Up, NavKey::Down, NavKey::Left, NavKey::Right, NavKey::CoarsePrev, NavKey::CoarseNext,
};

constexpr float RepeatDelay(bool analog_only) noexcept
{
    return analog_only ? kUIRepeatDelayAnalogSec : kUIRepeatDelayDigitalSec;
}

constexpr float RepeatStartInterval(bool analog_only) noexcept
{
    return analog_only ? kUIRepeatIntervalAnalogSec : kUIRepeatIntervalDigitalSec;
}

NavMask AxisDirection(float value, float magnitude, NavKey positive, NavKey negative,
                      NavMask held) noexcept
{
    if (magnitude <= 0.0F)
    {
        return 0;
    }
    const NavKey direction = value < 0.0F ? negative : positive;
    const NavMask bit = Bit(direction);
    const bool was_held = (static_cast<unsigned>(held) & static_cast<unsigned>(bit)) != 0U;
    const float threshold = was_held ? kUIStickReleaseDeadzone : kUIStickPressDeadzone;
    return magnitude >= threshold ? bit : 0;
}

NavMask SampleDigitalNav(const psx::PadDeviceState& pad, std::span<const bool> keys, NavMask extra)
{
    NavMask held = extra;
    for (std::size_t i = 0; i < kNavKeyCount; ++i)
    {
        const NavBinding& b = kNavBindings[i];
        const NavKeyCodes& codes = ResolvedNavKeys()[i];
        if ((b.pad != psx::PadToken::None && pad.buttons[static_cast<std::size_t>(b.pad)]) ||
            KeyDown(keys, codes.key) || KeyDown(keys, codes.alt))
        {
            held = static_cast<NavMask>(held | Bit(static_cast<NavKey>(i)));
        }
    }
    return CancelOppositeDirections(held);
}
} // namespace

void NavStickFilter::Reset() noexcept
{
    m_axis = Axis::None;
    m_held = 0;
}

NavMask NavStickFilter::ChooseAxis(NavMask horizontal, NavMask vertical, Axis axis,
                                   float x_magnitude, float y_magnitude) noexcept
{
    if (horizontal == 0U || vertical == 0U)
    {
        return static_cast<NavMask>(static_cast<unsigned>(horizontal) |
                                    static_cast<unsigned>(vertical));
    }
    if (axis == Axis::Horizontal)
    {
        return y_magnitude > x_magnitude * kUIStickAxisDominance ? vertical : horizontal;
    }
    if (axis == Axis::Vertical)
    {
        return x_magnitude > y_magnitude * kUIStickAxisDominance ? horizontal : vertical;
    }
    return y_magnitude > x_magnitude ? vertical : horizontal;
}

NavStickFilter::Axis NavStickFilter::AxisOf(NavMask held) noexcept
{
    if (held == 0U)
    {
        return Axis::None;
    }
    const auto horizontal_bits =
        static_cast<unsigned>(Bit(NavKey::Left)) | static_cast<unsigned>(Bit(NavKey::Right));
    return (static_cast<unsigned>(held) & horizontal_bits) != 0U ? Axis::Horizontal
                                                                 : Axis::Vertical;
}

NavMask NavStickFilter::Sample(float x, float y) noexcept
{
    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    const NavMask horizontal = AxisDirection(x, ax, NavKey::Right, NavKey::Left, m_held);
    const NavMask vertical = AxisDirection(y, ay, NavKey::Down, NavKey::Up, m_held);
    const NavMask next = ChooseAxis(horizontal, vertical, m_axis, ax, ay);
    m_held = next;
    m_axis = AxisOf(next);
    return next;
}

NavSample NavSampler::Sample(const psx::PadDeviceState& pad, std::span<const bool> keys,
                             NavMask extra) noexcept
{
    const NavMask digital = SampleDigitalNav(pad, keys, extra);
    const NavMask analog = m_stick.Sample(pad.left_x, pad.left_y);
    const NavMask filtered_analog =
        (static_cast<unsigned>(digital) & static_cast<unsigned>(kNavDirections)) != 0U ? 0 : analog;
    return NavSample{.digital = digital, .analog = filtered_analog};
}

void NavSampler::Reset() noexcept
{
    m_stick.Reset();
}

void NavRepeatState::Reset() noexcept
{
    phase = NavRepeatPhase::Idle;
    timer = 0.0F;
    repeat_count = 0;
}

bool NavRepeatState::Step(bool held, bool first_press, bool analog_only, float dt) noexcept
{
    if (!held)
    {
        Reset();
        return false;
    }
    if (first_press)
    {
        phase = NavRepeatPhase::InitialHold;
        timer = RepeatDelay(analog_only);
        repeat_count = 0;
        return false;
    }
    if (phase == NavRepeatPhase::Idle)
    {
        phase = NavRepeatPhase::InitialHold;
        timer = RepeatDelay(analog_only);
        return false;
    }
    timer -= dt;
    if (timer > 0.0F)
    {
        return false;
    }
    phase = NavRepeatPhase::Repeating;
    const float interval = std::max(kUIRepeatMinIntervalSec,
                                    RepeatStartInterval(analog_only) *
                                        std::pow(kUIRepeatDecay, static_cast<float>(repeat_count)));
    ++repeat_count;
    timer += interval;
    if (timer <= 0.0F)
    {
        timer = interval;
    }
    return true;
}

void NavInput::Rearm(NavMask held)
{
    m_suppressed = held;
    m_prev = held;
    m_buffer_timer = 0.0F;
    m_buffer_held = false;
    for (NavRepeatState& state : m_repeat)
    {
        state.Reset();
    }
}

void NavInput::Rearm()
{
    Rearm(static_cast<NavMask>(m_prev | m_suppressed));
}

void NavInput::RearmForTransition(NavMask held)
{
    Rearm(held);
    m_buffer_held = held != 0U;
}

void NavInput::RearmForTransition()
{
    RearmForTransition(static_cast<NavMask>(m_prev | m_suppressed));
}

NavMask NavInput::Update(const NavSample& sample, float dt)
{
    const auto held = sample.Held();
    m_suppressed =
        static_cast<NavMask>(static_cast<unsigned>(m_suppressed) & static_cast<unsigned>(held));
    if (m_buffer_held)
    {
        if (m_suppressed == 0U)
        {
            m_buffer_held = false;
        }
        else
        {
            m_buffer_timer += dt;
            if (m_buffer_timer >= kUITransitionBufferSec)
            {
                m_prev = static_cast<NavMask>(static_cast<unsigned>(m_prev) &
                                              ~static_cast<unsigned>(m_suppressed));
                m_suppressed = 0U;
                m_buffer_held = false;
            }
        }
    }
    const auto live_digital = static_cast<NavMask>(static_cast<unsigned>(sample.digital) &
                                                   ~static_cast<unsigned>(m_suppressed));
    const auto live_analog = static_cast<NavMask>(static_cast<unsigned>(sample.analog) &
                                                  ~static_cast<unsigned>(m_suppressed));
    const auto live = static_cast<NavMask>(static_cast<unsigned>(live_digital) |
                                           static_cast<unsigned>(live_analog));
    auto fired = static_cast<NavMask>(static_cast<unsigned>(live) & ~static_cast<unsigned>(m_prev));
    for (std::size_t i = 0; i < m_repeat.size(); ++i)
    {
        const NavMask bit = Bit(kRepeatableNavKeys[i]);
        const auto bit_unsigned = static_cast<unsigned>(bit);
        const bool key_held = (static_cast<unsigned>(live) & bit_unsigned) != 0U;
        const bool first_press = (static_cast<unsigned>(fired) & bit_unsigned) != 0U;
        const bool analog_only = (static_cast<unsigned>(live_analog) & bit_unsigned) != 0U &&
                                 (static_cast<unsigned>(live_digital) & bit_unsigned) == 0U;
        if (m_repeat[i].Step(key_held, first_press, analog_only, dt))
        {
            fired = static_cast<NavMask>(static_cast<unsigned>(fired) | bit_unsigned);
        }
    }
    m_prev = live;
    return fired;
}

namespace
{

int RampMultiplier(int repeats, int mid, int fast, int ultra) noexcept
{
    constexpr int kMidStepMult = 5;
    constexpr int kFastStepMult = 10;
    constexpr int kUltraStepMult = 25;
    if (repeats >= ultra)
    {
        return kUltraStepMult;
    }
    if (repeats >= fast)
    {
        return kFastStepMult;
    }
    return repeats >= mid ? kMidStepMult : 1;
}

} // namespace

int NavInput::StepMultiplier(NavMask fired) const noexcept
{
    constexpr int kMidRampRepeats = 6;
    constexpr int kFastRampRepeats = 14;
    constexpr int kUltraRampRepeats = 24;
    constexpr int kCoarseFastRepeats = 8;
    constexpr int kCoarseUltraRepeats = 16;
    constexpr std::size_t kLeftIdx = 2U;
    constexpr std::size_t kRightIdx = 3U;
    constexpr std::size_t kCoarsePrevIdx = 4U;
    constexpr std::size_t kCoarseNextIdx = 5U;
    const auto mask = static_cast<unsigned>(fired);
    const auto coarse_mask = static_cast<unsigned>(Bit(NavKey::CoarsePrev)) |
                             static_cast<unsigned>(Bit(NavKey::CoarseNext));
    if ((mask & coarse_mask) != 0U)
    {
        const auto idx = (mask & static_cast<unsigned>(Bit(NavKey::CoarseNext))) != 0U
                             ? kCoarseNextIdx
                             : kCoarsePrevIdx;
        return RampMultiplier(m_repeat[idx].repeat_count, 0, kCoarseFastRepeats,
                              kCoarseUltraRepeats);
    }
    const auto horiz_mask =
        static_cast<unsigned>(Bit(NavKey::Left)) | static_cast<unsigned>(Bit(NavKey::Right));
    if ((mask & horiz_mask) != 0U)
    {
        const auto idx =
            (mask & static_cast<unsigned>(Bit(NavKey::Right))) != 0U ? kRightIdx : kLeftIdx;
        return RampMultiplier(m_repeat[idx].repeat_count, kMidRampRepeats, kFastRampRepeats,
                              kUltraRampRepeats);
    }
    return 1;
}

} // namespace ui
