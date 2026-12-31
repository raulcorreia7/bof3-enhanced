#include "engine/core/clock.h"

#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace core::clock
{
namespace
{
constexpr std::int64_t kScaleDen = 100;
constexpr std::int64_t kMaxRateNum = 1'000'000;
constexpr std::int64_t kMaxRateDen = 100'000;

SpeedRatio NormalizeSpeed(std::int64_t num, std::int64_t den) noexcept
{
    if (num <= 0 || den <= 0)
    {
        return {1, 1};
    }
    const double scaled = core::math::Clamp(static_cast<double>(num) / static_cast<double>(den),
                                            FrameClock::kMinSpeedScale, FrameClock::kMaxSpeedScale);
    const auto q_num = core::math::Max<std::int64_t>(1, std::llround(scaled * kScaleDen));
    const std::int64_t g = std::gcd(q_num, kScaleDen);
    return {q_num / g, kScaleDen / g};
}
} // namespace

std::int64_t NowNs() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::int64_t NowMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

FrameClock::FrameClock(VideoStandard standard) noexcept : FrameClock(TickRateFor(standard)) {}

FrameClock::FrameClock(TickRate rate) noexcept
{
    SetTickRate(rate);
}

void FrameClock::SetVideoStandard(VideoStandard standard) noexcept
{
    SetTickRate(TickRateFor(standard));
}

void FrameClock::SetTickRate(TickRate rate) noexcept
{
    if (m_rate == rate)
    {
        return;
    }
    if (rate.num <= 0 || rate.den <= 0 || rate.num > kMaxRateNum || rate.den > kMaxRateDen)
    {
        rate = TickRateFor(VideoStandard::Ntsc);
    }
    const std::int64_t g = std::gcd(rate.num, rate.den);
    m_rate = {rate.num / g, rate.den / g};
    UpdateEffectiveRate();
}

void FrameClock::SetSpeedScale(double scale) noexcept
{
    if (!std::isfinite(scale))
    {
        return;
    }
    const double clamped = core::math::Clamp(scale, kMinSpeedScale, kMaxSpeedScale);
    SetSpeedRatio(std::llround(clamped * kScaleDen), kScaleDen);
}

void FrameClock::SetSpeedRatio(std::int64_t num, std::int64_t den) noexcept
{
    if (m_speed == SpeedRatio{num, den})
    {
        return;
    }
    m_speed = NormalizeSpeed(num, den);
    UpdateEffectiveRate();
}

void FrameClock::SetPaused(bool paused) noexcept
{
    m_paused = paused;
    if (!m_paused)
    {
        m_pending_single_steps = 0;
    }
}

void FrameClock::RequestSingleStep() noexcept
{
    if (m_paused)
    {
        ++m_pending_single_steps;
    }
}

void FrameClock::SetMaxFrameDtNs(std::int64_t max_frame_dt_ns) noexcept
{
    m_max_frame_dt_ns = std::max<std::int64_t>(0, max_frame_dt_ns);
}

void FrameClock::SetMaxCatchupTicks(std::uint32_t ticks) noexcept
{
    m_max_catchup_ticks = std::max<std::uint32_t>(1U, ticks);
}

void FrameClock::Reset() noexcept
{
    m_accum = 0;
    m_pending_single_steps = 0;
}

std::int64_t FrameClock::VBlankDurationNs() const noexcept
{
    return (kNsPerSecond * m_rate.den + (m_rate.num / 2)) / m_rate.num;
}

double FrameClock::Alpha() const noexcept
{
    return static_cast<double>(m_accum) / static_cast<double>(m_period_units);
}

void FrameClock::UpdateEffectiveRate() noexcept
{
    const std::int64_t g1 = std::gcd(m_rate.num, m_speed.den);
    const std::int64_t g2 = std::gcd(m_speed.num, m_rate.den);
    const std::int64_t num = (m_rate.num / g1) * (m_speed.num / g2);
    const std::int64_t den = (m_rate.den / g2) * (m_speed.den / g1);
    const std::int64_t old_period = m_period_units;
    m_eff_num = num;
    m_period_units = kNsPerSecond * den;
    if (old_period > 0 && m_accum > 0)
    {
        const double frac = static_cast<double>(m_accum) / static_cast<double>(old_period);
        m_accum = core::math::Clamp<std::int64_t>(
            std::llround(frac * static_cast<double>(m_period_units)), 0, m_period_units - 1);
    }
}

std::int64_t FrameClock::TimeToNextTickNs() const noexcept
{
    const std::int64_t rem = m_period_units - m_accum;
    return core::math::CeilDiv(rem, m_eff_num);
}

StepPlan FrameClock::Advance(std::int64_t host_dt_ns) noexcept
{
    if (m_paused)
    {
        if (m_pending_single_steps > 0)
        {
            --m_pending_single_steps;
            m_accum = 0;
            ++m_total_vblanks;
            return {1, 0.0, TimeToNextTickNs(), false};
        }
        return {0, Alpha(), TimeToNextTickNs(), false};
    }

    bool clamped = false;
    std::int64_t dt = std::max<std::int64_t>(0, host_dt_ns);
    if (m_max_frame_dt_ns > 0 && dt > m_max_frame_dt_ns)
    {
        dt = m_max_frame_dt_ns;
        clamped = true;
    }

    const std::int64_t max_safe_dt =
        (std::numeric_limits<std::int64_t>::max() - m_accum) / m_eff_num;
    if (dt > max_safe_dt)
    {
        m_accum = 0;
        m_total_vblanks += m_max_catchup_ticks;
        return {m_max_catchup_ticks, 0.0, TimeToNextTickNs(), true};
    }

    m_accum += dt * m_eff_num;
    std::int64_t ticks = m_accum / m_period_units;
    m_accum %= m_period_units;

    if (std::cmp_greater(ticks, m_max_catchup_ticks))
    {
        ticks = static_cast<std::int64_t>(m_max_catchup_ticks);
        // Keep the sub-tick remainder so a slower host tick still averages the
        // console rate instead of permanently dropping wall time.
        clamped = true;
    }

    const auto vblanks = static_cast<std::uint32_t>(ticks);
    m_total_vblanks += vblanks;
    return {vblanks, Alpha(), TimeToNextTickNs(), clamped};
}

bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out)
{
    constexpr int kDecimalBase = 10;
    constexpr std::string_view kImagePrefix = "image:";
    constexpr std::string_view kDisplayPrefix = "display:";
    const std::string_view trimmed = string::TrimAscii(text);
    const bool has_prefix =
        trimmed.starts_with(kImagePrefix) || trimmed.starts_with(kDisplayPrefix);
    const std::size_t plus = has_prefix ? trimmed.rfind('+') : 0U;
    const std::size_t event_len = plus == std::string_view::npos ? trimmed.size() : plus;
    out = VBlankAnchor{.event = std::string(trimmed.substr(0, event_len)), .offset = 0};
    if (has_prefix)
    {
        const std::size_t prefix_len =
            trimmed.starts_with(kImagePrefix) ? kImagePrefix.size() : kDisplayPrefix.size();
        if (event_len <= prefix_len)
        {
            return false;
        }
    }
    if (event_len == trimmed.size())
    {
        return event_len > 0U;
    }
    const std::string_view tail = trimmed.substr(event_len == 0U ? 0U : event_len + 1U);
    const auto [ptr, ec] =
        std::from_chars(tail.data(), tail.data() + tail.size(), out.offset, kDecimalBase);
    return !tail.empty() && ec == std::errc{} && ptr == tail.data() + tail.size() &&
           out.offset >= 0;
}

std::optional<std::vector<VBlankAnchor>> ParseAnchorListStrict(std::string_view list)
{
    const std::vector<std::string_view> parts = string::SplitTrimmed(list, ',');
    if (parts.empty())
    {
        return std::nullopt;
    }
    constexpr std::size_t kMaxExpandedAnchors = 4096U;
    std::vector<VBlankAnchor> anchors;
    anchors.reserve(parts.size());
    auto parse_i64 = [](std::string_view s) -> std::optional<std::int64_t>
    {
        if (s.empty())
        {
            return std::nullopt;
        }
        std::int64_t v = 0;
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v, 10);
        if (ec != std::errc{} || ptr != s.data() + s.size())
        {
            return std::nullopt;
        }
        return v;
    };
    for (const std::string_view part : parts)
    {
        if (const std::size_t dots = part.find(".."); dots != std::string_view::npos)
        {
            const std::string_view start_tok = string::TrimAscii(part.substr(0U, dots));
            std::string_view rest = part.substr(dots + 2U);
            std::int64_t step = 1;
            if (const std::size_t colon = rest.find(':'); colon != std::string_view::npos)
            {
                const std::string_view step_tok = string::TrimAscii(rest.substr(colon + 1U));
                rest = rest.substr(0U, colon);
                const auto parsed_step = parse_i64(step_tok);
                if (!parsed_step || *parsed_step <= 0)
                {
                    return std::nullopt;
                }
                step = *parsed_step;
            }
            const auto start_val = parse_i64(start_tok);
            const auto end_val = parse_i64(string::TrimAscii(rest));
            if (!start_val || !end_val || *start_val < 0 || *end_val < *start_val)
            {
                return std::nullopt;
            }
            const auto span = static_cast<std::uint64_t>(*end_val - *start_val);
            const std::uint64_t count = (span / static_cast<std::uint64_t>(step)) + 1U;
            if (anchors.size() + count > kMaxExpandedAnchors)
            {
                return std::nullopt;
            }
            for (std::int64_t v = *start_val; v <= *end_val; v += step)
            {
                anchors.push_back(VBlankAnchor{.event = {}, .offset = v});
            }
            continue;
        }
        VBlankAnchor anchor;
        if (!ParseVBlankAnchor(part, anchor))
        {
            return std::nullopt;
        }
        anchors.push_back(std::move(anchor));
    }
    return anchors;
}

std::string FormatAnchorPath(std::string_view pattern, const VBlankAnchor& anchor)
{
    std::string path(pattern);
    if (const std::size_t slot = path.find("{}"); slot != std::string::npos)
    {
        std::string label = anchor.event.empty()
                                ? std::to_string(anchor.offset)
                                : std::format("{}+{}", anchor.event, anchor.offset);
        std::ranges::replace(label, '/', '_');
        path.replace(slot, 2U, label);
    }
    return path;
}

void DisplayEdgeTracker::Note(std::int64_t vblank, bool display_on)
{
    if (display_on && off_run >= kOffDebounce)
    {
        edges.push_back(vblank);
    }
    off_run = display_on ? 0 : off_run + 1;
}

std::optional<std::int64_t> DisplayEdgeTracker::Resolve(std::string_view event) const noexcept
{
    if (event.empty())
    {
        return 0;
    }
    constexpr std::string_view kPrefix = "display:";
    std::size_t nth = 0U;
    const std::string_view digits = event.substr(core::math::Min(kPrefix.size(), event.size()));
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), nth);
    if (!event.starts_with(kPrefix) || ec != std::errc{} || end != digits.data() + digits.size() ||
        nth == 0U || nth > edges.size())
    {
        return std::nullopt;
    }
    return edges[nth - 1U];
}

} // namespace core::clock
