#include "engine/platform/window/frame_pacer.h"

#include "compat/psx/gpu/video.h"
#include "compat/psx/kernel/vsync.h"
#include "engine/core/clock.h"
#include "engine/core/feature_flags.h"
#include "engine/core/log/metrics.h"
#include "engine/core/log/profile.h"
#include "engine/core/log/trace.h"
#include "engine/core/math/math.h"
#include "engine/platform/api/host_video.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ratio>

namespace platform
{

namespace
{
constexpr int kBackgroundWaitMs = 50;
constexpr std::uint32_t kPlanCatchupTicks = 2U;
constexpr std::int64_t kFramePresentToleranceNs = 1'500'000;
constexpr std::int64_t kMinPresentIntervalNs = 1;
constexpr double kVsyncMatchRatio = 0.98;
constexpr double kVsyncLockSkewLimit = 0.0045;

void SleepPacedNs(std::int64_t sleep_ns) noexcept
{
    // Browser requestAnimationFrame paces the main loop; blocking inside a tick stalls JS.
    if constexpr (core::kPlatformWasm)
    {
        return;
    }
    if (sleep_ns <= 0)
    {
        return;
    }
    core::os::SleepPreciseNs(sleep_ns);
}

bool IsHighHzInterpolationEnabled() noexcept
{
    return platform::gfx::MotionInterpolationModeValue() >=
           static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth);
}

bool ShouldPresentHighRate(bool allow_idle_present, bool decoupled_render) noexcept
{
    return allow_idle_present && (decoupled_render || IsHighHzInterpolationEnabled());
}

std::int64_t ComputeHighHzPresentIntervalNs(bool high_rate_present, std::int64_t vblank_duration_ns,
                                            double display_hz) noexcept
{
    if (!high_rate_present || vblank_duration_ns <= 0)
    {
        return 0;
    }
    const double console_hz = static_cast<double>(core::clock::FrameClock::kNsPerSecond) /
                              static_cast<double>(vblank_duration_ns);
    if (display_hz <= console_hz * core::clock::kIdleInterpolationRefreshMargin)
    {
        return 0;
    }
    return std::max<std::int64_t>(
        kMinPresentIntervalNs,
        std::llround(static_cast<double>(core::clock::FrameClock::kNsPerSecond) / display_hz));
}

using SteadyTp = std::chrono::steady_clock::time_point;

std::int64_t NsBetween(SteadyTp from, SteadyTp to) noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count();
}

std::int64_t ClampWaitToPresentNs(std::int64_t wait_ns, bool idle_present,
                                  std::int64_t present_interval_ns, SteadyTp next_present,
                                  SteadyTp now) noexcept
{
    if (!idle_present || present_interval_ns <= 0 || next_present == SteadyTp{})
    {
        return wait_ns;
    }
    const std::int64_t to_present = NsBetween(now, next_present);
    // Never let an already-elapsed present deadline zero out the sleep to the next VBlank.
    return to_present > 0 ? core::math::Min(wait_ns, to_present) : wait_ns;
}

SteadyTp PresentSlot(SteadyTp deadline, SteadyTp now, std::int64_t interval_ns,
                     bool interpolated) noexcept
{
    // Use the same slot for simulation and presentation. Once closer to the
    // next slot, do not squeeze a replay into the remainder of this one.
    const auto tolerance = std::chrono::nanoseconds(interpolated ? interval_ns / 2 : interval_ns);
    return deadline == SteadyTp{} || now >= deadline + tolerance ? now : deadline;
}

void SleepUntilNextWork(const PacedPlan& plan, SteadyTp present_end, SteadyTp next_present,
                        std::int64_t vblank_ns) noexcept
{
    const std::int64_t wait_ns = ClampWaitToPresentNs(
        plan.clock_plan.time_to_next_tick_ns - NsBetween(plan.sim_start, present_end),
        plan.idle_present, plan.present_interval_ns, next_present, present_end);
    const std::int64_t max_sleep_ns = plan.present_interval_ns > 0
                                          ? core::math::Max(vblank_ns, plan.present_interval_ns)
                                          : vblank_ns;
    const auto sleep_ns = core::math::Clamp<std::int64_t>(wait_ns, 0, max_sleep_ns);
    if (sleep_ns > 0)
    {
        SleepPacedNs(sleep_ns);
    }
}

bool SleepIfIdleBeforeTick(const PacedPlan& plan, SteadyTp next_present,
                           std::int64_t max_sleep_ns) noexcept
{
    if (plan.vblanks != 0U)
    {
        return false;
    }
    const auto to_present = NsBetween(plan.sim_start, next_present);
    if (plan.present && plan.idle_present && (plan.driver_vsync || to_present <= 0))
    {
        return false;
    }
    const bool waiting_for_display = plan.idle_present && !plan.driver_vsync && to_present > 0;
    const auto wait_ns =
        waiting_for_display
            ? core::math::Min(to_present, plan.present_interval_ns)
            : core::math::Min(max_sleep_ns,
                              ClampWaitToPresentNs(plan.clock_plan.time_to_next_tick_ns,
                                                   plan.idle_present, plan.present_interval_ns,
                                                   next_present, plan.sim_start));
    if (wait_ns <= 0)
    {
        return false;
    }
    SleepPacedNs(wait_ns);
    return true;
}

std::int64_t IdleSkipToleranceNs(std::int64_t present_interval_ns) noexcept
{
    if (present_interval_ns <= 0)
    {
        return kFramePresentToleranceNs;
    }
    constexpr std::int64_t kIdleSkipIntervalDivisor = 6;
    return std::min(kFramePresentToleranceNs, present_interval_ns / kIdleSkipIntervalDivisor);
}

bool TrySkipIdleForVBlank(PacedPlan& out, bool driver_vsync, std::int64_t vblank_ns) noexcept
{
    const std::int64_t tolerance_ns = IdleSkipToleranceNs(out.present_interval_ns);
    if (!ShouldSkipIdleForVBlank(driver_vsync, out.vblanks, out.idle_present,
                                 out.clock_plan.time_to_next_tick_ns) ||
        out.clock_plan.time_to_next_tick_ns > tolerance_ns)
    {
        return false;
    }
    // Avoid spending a full idle present when the next simulation VBlank is imminent or overdue.
    out.idle_present = false;
    out.present = false;
    if (out.clock_plan.time_to_next_tick_ns > 0)
    {
        SleepPacedNs(
            core::math::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0, vblank_ns));
        out.slept = true;
    }
    return true;
}

void TracePlan(unsigned speed, bool uncapped, unsigned vblanks, bool slept, unsigned clock_vblanks,
               std::int64_t dt_ns, bool driver_vsync)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "plan",
        "speed={} uncapped={} vblanks={} slept={} clock_vblanks={} dt_ns={} driver_vsync={}", speed,
        uncapped, vblanks, slept, clock_vblanks, dt_ns, driver_vsync);
}

void TraceTickEnd(const PacedTickTiming& timing)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "tick_end", "vblanks={} total_ms={:.3f} sim_ms={:.3f} present_ms={:.3f} pace_ms={:.3f}",
        timing.vblanks, timing.total_ms, timing.sim_ms, timing.present_wall_ms, timing.pace_ms);
}

void WaitBeforeSoftwarePresent(SteadyTp sim_end, SteadyTp next_present,
                               std::int64_t interval_ns) noexcept
{
    if (next_present == SteadyTp{})
    {
        return;
    }
    const auto wait_ns =
        core::math::Clamp<std::int64_t>(NsBetween(sim_end, next_present), 0, interval_ns);
    if (wait_ns > 0)
    {
        core::PauseScope paused;
        SleepPacedNs(wait_ns);
    }
}

std::int64_t ResolveSoftwarePresentIntervalNs(const PacedPlan& plan, std::int64_t vblank_ns,
                                              bool decoupled_render) noexcept
{
    if (plan.idle_present || (decoupled_render && plan.present_interval_ns > 0))
    {
        return plan.present_interval_ns;
    }
    return core::math::Max(plan.present_interval_ns, vblank_ns);
}

float ElapsedMs(std::chrono::steady_clock::time_point from,
                std::chrono::steady_clock::time_point to)
{
    return static_cast<float>(std::chrono::duration<double, std::milli>(to - from).count());
}

void RefreshLiveMotionAlpha(const PacedPlan& plan, bool uncapped, bool paused,
                            bool decoupled_render, std::int64_t vblank_ns,
                            std::int64_t elapsed_ns) noexcept
{
    // Enable smooth fractional alpha for Smooth/Fluid always, and for Standard when decoupled
    // rendering is active.
    const bool interp_fractional =
        !uncapped && (IsHighHzInterpolationEnabled() ||
                      (platform::gfx::MotionInterpolationModeValue() > 0 && decoupled_render));
    // A planned display sample already includes the wait. Wake-up jitter and work
    // duration must not advance one replay farther than its neighbours.
    const bool refresh_alpha = interp_fractional && !plan.driver_vsync && !plan.sampled_deadline &&
                               !paused && vblank_ns > 0;
    const double live_alpha =
        refresh_alpha ? core::math::Clamp(plan.clock_plan.alpha + (static_cast<double>(elapsed_ns) /
                                                                   static_cast<double>(vblank_ns)),
                                          0.0, 1.0)
                      : plan.clock_plan.alpha;
    platform::gfx::SetMotionInterpolationAlpha(
        interp_fractional ? static_cast<float>(live_alpha) : 0.0F, interp_fractional);
}

bool MaybeWaitBeforeSoftwarePresent(const PacedPlan& plan, bool uncapped, SteadyTp sim_end,
                                    SteadyTp next_present, std::int64_t vblank_ns,
                                    bool decoupled_render) noexcept
{
    if (uncapped || plan.driver_vsync || !plan.present)
    {
        return false;
    }
    WaitBeforeSoftwarePresent(sim_end, next_present,
                              ResolveSoftwarePresentIntervalNs(plan, vblank_ns, decoupled_render));
    return true;
}
} // namespace

PacedLoop::PacedLoop(bool is_pal) noexcept
    : m_clock(is_pal ? core::clock::VideoStandard::Pal : core::clock::VideoStandard::Ntsc),
      m_prev_clock_tp(std::chrono::steady_clock::now()), m_prev_frame_tp(m_prev_clock_tp)
{
}

void PacedLoop::SetFrameLimit(int mode) noexcept
{
    const bool valid = mode == core::clock::kFrameLimitFollowVsync ||
                       mode == core::clock::kFrameLimitAdaptive ||
                       mode == core::clock::kFrameLimitUnlimited ||
                       (mode >= core::clock::kMinExplicitFrameLimitFps &&
                        mode <= core::clock::kMaxExplicitFrameLimitFps);
    const int normalized = valid ? mode : core::clock::kFrameLimitFollowVsync;
    if (normalized != m_frame_limit)
    {
        m_frame_limit = normalized;
        m_next_present_tp = {};
        m_cadence = {};
    }
}

void PacedLoop::SetDecoupledRender(bool enabled) noexcept
{
    if (enabled != m_decoupled_render)
    {
        m_decoupled_render = enabled;
        m_next_present_tp = {};
        m_cadence = {};
    }
}

void PacedLoop::ResetClock() noexcept
{
    m_clock.Reset();
    m_prev_clock_tp = m_prev_frame_tp = std::chrono::steady_clock::now();
    m_next_present_tp = {};
    m_cadence = {};
    m_pending_vblanks = 0U;
    m_pending_sim_ms = 0.0F;
    m_pending_input_step_ms = 0.0F;
}

int ResolveHarmonicVsyncHalfRatio(double display_hz, double console_hz) noexcept
{
    if (display_hz <= 0.0 || console_hz <= 0.0)
    {
        return 0;
    }
    constexpr std::array<int, 6> kHalfRatios = {2, 3, 4, 5, 6, 8};
    for (const int k : kHalfRatios)
    {
        const double target_hz = (static_cast<double>(k) * 0.5) * console_hz;
        if (core::math::Abs(display_hz - target_hz) / target_hz <= kVsyncLockSkewLimit)
        {
            return k;
        }
    }
    return 0;
}

bool ShouldSkipIdleForVBlank(bool driver_vsync, unsigned vblanks, bool idle_present,
                             std::int64_t time_to_next_tick_ns) noexcept
{
    if (driver_vsync)
    {
        return false;
    }
    return vblanks == 0U && idle_present && time_to_next_tick_ns <= kFramePresentToleranceNs;
}

bool ShouldLockVsyncTick(bool driver_vsync, bool idle_present, unsigned speed, int frame_limit,
                         double display_hz, double console_hz, std::int64_t dt_ns,
                         std::int64_t vblank_ns) noexcept
{
    const bool vsync_mode = frame_limit == core::clock::kFrameLimitFollowVsync ||
                            frame_limit == core::clock::kFrameLimitAdaptive;
    if (!driver_vsync || idle_present || speed != 1U || !vsync_mode || display_hz <= 0.0 ||
        console_hz <= 0.0 || vblank_ns <= 0)
    {
        return false;
    }
    if (ResolveHarmonicVsyncHalfRatio(display_hz, console_hz) != 2)
    {
        return false;
    }
    constexpr std::int64_t kVsyncLockMaxNum = 3;
    constexpr std::int64_t kVsyncLockDen = 2;
    return dt_ns >= (vblank_ns / kVsyncLockDen) &&
           dt_ns <= ((vblank_ns * kVsyncLockMaxNum) / kVsyncLockDen);
}

std::int64_t DisplayCadence::Step(std::int64_t elapsed_ns, std::int64_t period_ns,
                                  std::int64_t vblank_ns, int half_ratio) noexcept
{
    constexpr unsigned kStableIntervals = 8U;
    const auto corrected = elapsed_ns + m_phase_error_ns;
    m_phase_error_ns = corrected - period_ns;
    if (m_settling != 0U)
    {
        // A slow simulation frame and a fast replay can still span exactly two
        // refreshes. Measure the whole window before rejecting that cadence.
        m_peak_jitter_ns = std::max(m_peak_jitter_ns, std::abs(elapsed_ns - period_ns));
        if (--m_settling == 0U)
        {
            const auto tolerance = std::llround(static_cast<double>(period_ns) * kStableIntervals *
                                                kVsyncLockSkewLimit);
            if (std::abs(m_phase_error_ns) > tolerance)
            {
                m_settling = kStableIntervals;
                m_peak_jitter_ns = 0;
            }
            m_phase_error_ns = 0;
        }
        return elapsed_ns;
    }

    // Only borrow time for one refresh. A second miss repays the accumulated
    // phase and returns to elapsed time, including on variable-rate displays.
    const auto normal_limit =
        std::max(kFramePresentToleranceNs, std::min(2 * kFramePresentToleranceNs, period_ns / 2));
    constexpr int kMinSlotDivisor = 4;
    const auto learned_limit = std::min(m_peak_jitter_ns, period_ns - period_ns / kMinSlotDivisor);
    const auto limit = std::max(normal_limit, learned_limit);
    const bool late_or_early = std::abs(m_phase_error_ns) > kFramePresentToleranceNs;
    if (late_or_early && (m_transient_miss || std::abs(m_phase_error_ns) > limit))
    {
        m_transient_miss = false;
        m_phase_error_ns = elapsed_ns - period_ns;
        m_peak_jitter_ns = std::abs(m_phase_error_ns);
        m_settling = kStableIntervals - 1U;
        m_remainder = 0;
        return std::max<std::int64_t>(0, corrected);
    }
    m_transient_miss = late_or_early;
    if (half_ratio == 0)
    {
        return period_ns;
    }
    const auto numerator = 2 * vblank_ns + m_remainder;
    m_remainder = numerator % half_ratio;
    return numerator / half_ratio;
}

void PacedLoop::RefreshDisplayHzCache() noexcept
{
    const std::uint64_t gen = platform::gfx::DisplayConfigGeneration();
    if (m_display_hz <= 0.0 || gen != m_display_hz_gen)
    {
        m_cadence = {};
        m_next_present_tp = {};
        m_display_hz = platform::gfx::DisplayRefreshHz();
        m_display_hz_gen = gen;
    }
}

PacedPlan PacedLoop::BeginTick(unsigned speed, bool uncapped, bool allow_idle_present)
{
    PacedPlan out{};
    if (IsHostInBackground())
    {
        (void)SDL_WaitEventTimeout(nullptr, kBackgroundWaitMs);
        ResetClock();
        out.slept = true;
        return out;
    }
    if (ConsumeHostTimingReset(TimingResetConsumer::Pacer))
    {
        ResetClock();
    }
    m_clock.SetVideoStandard(psx::IsPalVideoMode() ? core::clock::VideoStandard::Pal
                                                   : core::clock::VideoStandard::Ntsc);
    const auto now = std::chrono::steady_clock::now();
    RefreshDisplayHzCache();
    out.sim_start = now;
    const std::int64_t dt_ns =
        m_first_frame
            ? m_clock.VBlankDurationNs()
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;

    CORE_ZONE_SCOPED_N("PacedLoop::BeginTick");
    const unsigned mult = std::clamp(speed, 1U, kMaxBatchVBlanks);
    if (uncapped)
    {
        m_first_frame = false;
        m_clock.Reset();
        m_next_present_tp = {};
        m_cadence = {};
        out.vblanks = m_clock.IsPaused() ? 0U : mult;
        out.present = true;
        TracePlan(speed, true, out.vblanks, false, 0U, 0, false);
        return out;
    }
    out = PlanCappedTick(out, speed, mult, dt_ns, allow_idle_present);
    m_first_frame = false;
    return out;
}

void PacedLoop::PlanFollowVsync(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                                std::int64_t vblank_ns)
{
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    out.present_interval_ns =
        ComputeHighHzPresentIntervalNs(high_rate_present, vblank_ns, m_display_hz);
    out.idle_present = out.present_interval_ns > 0;
    if (TrySkipIdleForVBlank(out, driver_vsync, vblank_ns))
    {
        return;
    }
    out.present = out.idle_present || out.vblanks > 0U;
    out.slept = SleepIfIdleBeforeTick(out, m_next_present_tp, vblank_ns);
}

void PacedLoop::PlanUnlimited(PacedPlan& out, bool allow_idle_present,
                              std::int64_t vblank_ns) const noexcept
{
    const double console_hz =
        static_cast<double>(core::clock::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    constexpr double kMaxHighHzPresentHz = 360.0;
    if (allow_idle_present && m_decoupled_render)
    {
        out.idle_present = true;
        out.present = true;
        out.present_interval_ns = 0;
        out.slept = false;
        return;
    }
    if (allow_idle_present && IsHighHzInterpolationEnabled() &&
        m_display_hz > console_hz * core::clock::kIdleInterpolationRefreshMargin)
    {
        const double target_hz = core::math::Min(m_display_hz, kMaxHighHzPresentHz);
        out.present_interval_ns = std::max<std::int64_t>(
            kMinPresentIntervalNs,
            std::llround(static_cast<double>(core::clock::FrameClock::kNsPerSecond) / target_hz));
        out.idle_present = true;
        if (TrySkipIdleForVBlank(out, false, vblank_ns))
        {
            return;
        }
        out.present = true;
        return;
    }
    out.present = out.vblanks > 0U;
    out.present_interval_ns = 0;
    if (out.vblanks == 0U && out.clock_plan.time_to_next_tick_ns > 0)
    {
        const auto wait_ns =
            core::math::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0, vblank_ns);
        SleepPacedNs(wait_ns);
        out.slept = true;
    }
}

void PacedLoop::PlanExplicitRate(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                                 std::int64_t vblank_ns)
{
    auto target_hz = static_cast<double>(m_frame_limit);
    if (m_frame_limit == core::clock::kFrameLimitAdaptive)
    {
        target_hz = m_display_hz > 0.0 ? m_display_hz : core::clock::kDefaultDisplayRefreshHz;
    }
    out.present_interval_ns = std::max<std::int64_t>(
        kMinPresentIntervalNs,
        std::llround(static_cast<double>(core::clock::FrameClock::kNsPerSecond) / target_hz));
    const double console_hz =
        static_cast<double>(core::clock::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    const bool idle_allowed =
        high_rate_present && target_hz > console_hz * core::clock::kIdleInterpolationRefreshMargin;
    out.idle_present = idle_allowed;
    // A guest tick is itself a rate limiter only if no display-only frames are inserted.
    constexpr double kConsoleMatchRatio = 0.995;
    const bool vsync_caps_rate =
        driver_vsync && m_display_hz > 0.0 && target_hz >= m_display_hz * kVsyncMatchRatio;
    const bool console_caps_rate = target_hz >= console_hz * kConsoleMatchRatio;
    const bool due = vsync_caps_rate || m_next_present_tp == SteadyTp{} ||
                     NsBetween(out.sim_start, m_next_present_tp) <= kFramePresentToleranceNs;
    if (out.vblanks > 0U)
    {
        out.present = (console_caps_rate && !idle_allowed) || due;
        return;
    }
    if (idle_allowed && due && TrySkipIdleForVBlank(out, driver_vsync, vblank_ns))
    {
        return;
    }
    out.present = idle_allowed && due;
    if (!out.present)
    {
        const auto limit = m_decoupled_render ? out.present_interval_ns : vblank_ns;
        out.slept = SleepIfIdleBeforeTick(out, m_next_present_tp, limit);
    }
}

PacedPlan PacedLoop::PlanCappedTick(PacedPlan out, unsigned speed, unsigned mult,
                                    std::int64_t dt_ns, bool allow_idle_present)
{
    const std::int64_t vblank_ns = m_clock.VBlankDurationNs();
    const double console_hz = vblank_ns > 0
                                  ? static_cast<double>(core::clock::FrameClock::kNsPerSecond) /
                                        static_cast<double>(vblank_ns)
                                  : core::clock::kDefaultDisplayRefreshHz;
    const bool driver_vsync = platform::gfx::IsDriverVsyncActive();
    const bool high_rate_present = ShouldPresentHighRate(allow_idle_present, m_decoupled_render);
    const bool will_idle_present =
        high_rate_present &&
        m_display_hz > console_hz * core::clock::kIdleInterpolationRefreshMargin;
    const bool vsync_mode = m_frame_limit == core::clock::kFrameLimitFollowVsync ||
                            m_frame_limit == core::clock::kFrameLimitAdaptive;
    const double display_hz =
        m_display_hz > 0.0 ? m_display_hz : core::clock::kDefaultDisplayRefreshHz;
    const double target_hz = vsync_mode ? display_hz : static_cast<double>(m_frame_limit);
    // When the host owns an interpolated display clock, sample the game at the upcoming
    // display deadline. Beginning simulation at that deadline would alternate long game
    // frames with short interpolation frames. Missed slots use their real elapsed time.
    const bool display_limits = driver_vsync && target_hz >= display_hz * kVsyncMatchRatio;
    const bool interpolate =
        high_rate_present &&
        (m_decoupled_render ||
         target_hz > console_hz * core::clock::kIdleInterpolationRefreshMargin);
    const bool software_grid = !core::kPlatformWasm && !display_limits && high_rate_present &&
                               mult == 1U && target_hz >= console_hz;
    if (software_grid)
    {
        out.present_interval_ns =
            interpolate ? std::llround(core::clock::FrameClock::kNsPerSecond / target_hz)
                        : vblank_ns;
        m_prev_clock_tp =
            PresentSlot(m_next_present_tp, out.sim_start, out.present_interval_ns, interpolate);
        dt_ns += NsBetween(out.sim_start, m_prev_clock_tp);
    }

    const bool sample_display =
        display_limits && high_rate_present && speed == 1U && !m_clock.IsPaused();
    if (sample_display && !m_first_frame)
    {
        const auto period_ns = std::llround(core::clock::FrameClock::kNsPerSecond / display_hz);
        const int half_ratio = ResolveHarmonicVsyncHalfRatio(display_hz, console_hz);
        dt_ns = m_cadence.Step(dt_ns, period_ns, vblank_ns, half_ratio);
    }
    else
    {
        m_cadence = {};
        if (!m_clock.IsPaused() &&
            ShouldLockVsyncTick(driver_vsync, will_idle_present, speed, m_frame_limit, m_display_hz,
                                console_hz, dt_ns, vblank_ns))
        {
            m_clock.Reset();
            dt_ns = vblank_ns;
        }
    }
    // A variable display interval can cross two simulation boundaries. Dropping
    // the second one loses a full VBlank every time the phase wraps.
    const bool single_tick = driver_vsync && speed == 1U && !sample_display;
    m_clock.SetMaxCatchupTicks(single_tick ? 1U : kPlanCatchupTicks);
    out.clock_plan = m_clock.Advance(dt_ns);
    const std::uint64_t scaled =
        static_cast<std::uint64_t>(out.clock_plan.vblanks) * static_cast<std::uint64_t>(mult);
    out.vblanks = out.clock_plan.vblanks > 0U
                      ? static_cast<unsigned>(std::min<std::uint64_t>(scaled, kMaxBatchVBlanks))
                      : 0U;
    out.driver_vsync = driver_vsync && !software_grid;
    if (software_grid)
    {
        out.present = true;
        out.sampled_deadline = true;
        out.idle_present = interpolate;
    }
    else if (sample_display && out.vblanks == 0U)
    {
        // A short driver interval still has a display slot, even near 60 Hz.
        out.present = true;
        out.idle_present = true;
        out.present_interval_ns = std::llround(core::clock::FrameClock::kNsPerSecond / display_hz);
    }
    else if (m_frame_limit == core::clock::kFrameLimitFollowVsync)
    {
        PlanFollowVsync(out, allow_idle_present, driver_vsync, vblank_ns);
    }
    else if (m_frame_limit == core::clock::kFrameLimitUnlimited)
    {
        PlanUnlimited(out, allow_idle_present, vblank_ns);
    }
    else
    {
        PlanExplicitRate(out, allow_idle_present, driver_vsync, vblank_ns);
    }
    TracePlan(speed, false, out.vblanks, out.slept, out.clock_plan.vblanks, dt_ns,
              out.driver_vsync);
    return out;
}

std::chrono::steady_clock::time_point PacedLoop::PresentFrame(gfx::IHostVideo& video,
                                                              const PacedPlan& plan, bool flush,
                                                              SteadyTp present_start)
{
    if (!plan.present)
    {
        return present_start;
    }
    {
        CORE_ZONE_SCOPED_N("Host::Present");
        video.Present(flush);
    }
    const SteadyTp present_end = std::chrono::steady_clock::now();
    // Under driver VSync, completion aligns to hardware VBlank; under software pacing, anchor
    // to present_start on the effective console/limit cadence so Present() lands on a flat grid.
    const std::int64_t pace_interval_ns =
        plan.driver_vsync || plan.idle_present
            ? plan.present_interval_ns
            : core::math::Max(plan.present_interval_ns, m_clock.VBlankDurationNs());
    const SteadyTp anchor = plan.driver_vsync ? present_end : present_start;
    const auto slot = PresentSlot(m_next_present_tp, anchor, pace_interval_ns,
                                  plan.sampled_deadline && plan.idle_present);
    m_next_present_tp =
        pace_interval_ns > 0 ? slot + std::chrono::nanoseconds(pace_interval_ns) : SteadyTp{};
    return present_end;
}

bool PacedLoop::ShouldSleepAfterPresent(const PacedPlan& plan) const noexcept
{
    // Software-paced presents wait right before Present() so present-to-present intervals stay
    // flat regardless of sim/GPU jitter; only skipped/idle ticks sleep after EndTick.
    if (plan.present || plan.slept || plan.clock_plan.time_to_next_tick_ns <= 0)
    {
        return false;
    }
    if (m_frame_limit == core::clock::kFrameLimitFollowVsync)
    {
        return !plan.driver_vsync;
    }
    return true;
}

void PacedLoop::SleepAfterPresent(const PacedPlan& plan, SteadyTp present_end)
{
    if (!ShouldSleepAfterPresent(plan))
    {
        return;
    }
    core::PauseScope paused;
    SleepUntilNextWork(plan, present_end, m_next_present_tp, m_clock.VBlankDurationNs());
}

PacedTickTiming PacedLoop::EndTick(gfx::IHostVideo& video, const PacedPlan& plan, bool uncapped,
                                   bool flush)
{
    CORE_ZONE_SCOPED_N("PacedLoop::EndTick");
    const auto sim_end = std::chrono::steady_clock::now();
    const bool waited_before = MaybeWaitBeforeSoftwarePresent(
        plan, uncapped, sim_end, m_next_present_tp, m_clock.VBlankDurationNs(), m_decoupled_render);
    const auto present_start = std::chrono::steady_clock::now();
    RefreshLiveMotionAlpha(plan, uncapped, m_clock.IsPaused(), m_decoupled_render,
                           m_clock.VBlankDurationNs(), NsBetween(m_prev_clock_tp, present_start));
    if (plan.sampled_deadline && m_next_present_tp == SteadyTp{})
    {
        // The first software deadline starts at presentation, after initial frame setup.
        m_prev_clock_tp = present_start;
    }
    const auto present_end = PresentFrame(video, plan, flush, present_start);
    if (!uncapped && !waited_before)
    {
        SleepAfterPresent(plan, present_end);
    }
    const auto after_tp = std::chrono::steady_clock::now();
    const float tick_sim_ms = ElapsedMs(plan.sim_start, sim_end);
    const float tick_input_step_ms =
        plan.input_polled && plan.vblanks > 0U
            ? core::math::Max(0.0F, ElapsedMs(plan.input_done, plan.sim_start))
            : 0.0F;
    if (!plan.present)
    {
        m_pending_vblanks += plan.vblanks;
        m_pending_sim_ms += tick_sim_ms;
        m_pending_input_step_ms = core::math::Max(m_pending_input_step_ms, tick_input_step_ms);
        const PacedTickTiming timing{.sim_ms = tick_sim_ms,
                                     .input_step_ms = tick_input_step_ms,
                                     .pace_ms = ElapsedMs(present_end, after_tp),
                                     .vblanks = plan.vblanks,
                                     .presented = false};
        TraceTickEnd(timing);
        return timing;
    }
    const PacedTickTiming timing{
        .total_ms = ElapsedMs(m_prev_frame_tp, after_tp),
        .sim_ms = m_pending_sim_ms + tick_sim_ms,
        .input_step_ms = core::math::Max(m_pending_input_step_ms, tick_input_step_ms),
        .present_wall_ms = ElapsedMs(present_start, present_end),
        .pace_ms = ElapsedMs(sim_end, present_start) + ElapsedMs(present_end, after_tp),
        .vblanks = m_pending_vblanks + plan.vblanks,
        .presented = true};
    m_pending_vblanks = 0U;
    m_pending_sim_ms = 0.0F;
    m_pending_input_step_ms = 0.0F;
    m_prev_frame_tp = after_tp;
    TraceTickEnd(timing);
    return timing;
}

} // namespace platform
