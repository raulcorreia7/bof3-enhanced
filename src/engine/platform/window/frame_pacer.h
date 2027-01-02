#pragma once

#include "engine/core/clock.h"

#include <chrono>
#include <cstdint>

namespace platform::gfx
{
class IHostVideo;
} // namespace platform::gfx

namespace platform
{

struct PacedTickTiming
{
    float total_ms = 0.0F;
    float sim_ms = 0.0F;
    float input_step_ms = 0.0F;
    float present_wall_ms = 0.0F;
    float pace_ms = 0.0F;
    unsigned vblanks = 0U;
    bool presented = true;
};

struct PacedPlan
{
    unsigned vblanks = 0U;
    bool slept = false;
    bool present = true;
    // Whether the driver owns presentation timing for the tick this plan produced.
    bool driver_vsync = false;
    // Whether idle interpolated presents are enabled between simulation VBlanks.
    bool idle_present = false;
    bool sampled_deadline = false;
    core::clock::StepPlan clock_plan{};
    std::int64_t present_interval_ns = 0;
    std::chrono::steady_clock::time_point sim_start{};
    std::chrono::steady_clock::time_point input_done{};
    bool input_polled = false;
};

[[nodiscard]] int ResolveHarmonicVsyncHalfRatio(double display_hz, double console_hz) noexcept;
[[nodiscard]] bool ShouldSkipIdleForVBlank(bool driver_vsync, unsigned vblanks, bool idle_present,
                                           std::int64_t time_to_next_tick_ns) noexcept;
[[nodiscard]] bool ShouldLockVsyncTick(bool driver_vsync, bool idle_present, unsigned speed,
                                       int frame_limit, double display_hz, double console_hz,
                                       std::int64_t dt_ns, std::int64_t vblank_ns) noexcept;

// Separates display phase from CPU wake-up jitter while VSync is stable.
class DisplayCadence
{
public:
    [[nodiscard]] std::int64_t Step(std::int64_t elapsed_ns, std::int64_t period_ns,
                                    std::int64_t vblank_ns, int half_ratio) noexcept;

private:
    std::int64_t m_phase_error_ns = 0;
    std::int64_t m_remainder = 0;
    std::int64_t m_peak_jitter_ns = 0;
    unsigned m_settling = 0;
    bool m_transient_miss = false;
};

class PacedLoop
{
public:
    static constexpr unsigned kMaxBatchVBlanks = 64U;

    explicit PacedLoop(bool is_pal = false) noexcept;

    void SetPaused(bool paused) noexcept { m_clock.SetPaused(paused); }

    void SetFrameLimit(int mode) noexcept;
    void SetDecoupledRender(bool enabled) noexcept;

    [[nodiscard]] double VBlankHz() const noexcept
    {
        const std::int64_t duration_ns = m_clock.VBlankDurationNs();
        return duration_ns > 0 ? static_cast<double>(core::clock::FrameClock::kNsPerSecond) /
                                     static_cast<double>(duration_ns)
                               : core::clock::kDefaultDisplayRefreshHz;
    }

    void ResetClock() noexcept;
    [[nodiscard]] PacedPlan BeginTick(unsigned speed = 1U, bool uncapped = false,
                                      bool allow_idle_present = false);
    PacedTickTiming EndTick(gfx::IHostVideo& video, const PacedPlan& plan, bool uncapped,
                            bool flush);

private:
    void RefreshDisplayHzCache() noexcept;
    void PlanFollowVsync(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                         std::int64_t vblank_ns);
    void PlanUnlimited(PacedPlan& out, bool allow_idle_present,
                       std::int64_t vblank_ns) const noexcept;
    void PlanExplicitRate(PacedPlan& out, bool allow_idle_present, bool driver_vsync,
                          std::int64_t vblank_ns);
    std::chrono::steady_clock::time_point
    PresentFrame(gfx::IHostVideo& video, const PacedPlan& plan, bool flush,
                 std::chrono::steady_clock::time_point present_start);
    [[nodiscard]] bool ShouldSleepAfterPresent(const PacedPlan& plan) const noexcept;
    void SleepAfterPresent(const PacedPlan& plan,
                           std::chrono::steady_clock::time_point present_end);
    PacedPlan PlanCappedTick(PacedPlan out, unsigned speed, unsigned mult, std::int64_t dt_ns,
                             bool allow_idle_present);

    core::clock::FrameClock m_clock;
    bool m_first_frame = true;
    std::chrono::steady_clock::time_point m_prev_clock_tp{};
    std::chrono::steady_clock::time_point m_prev_frame_tp{};
    std::chrono::steady_clock::time_point m_next_present_tp{};
    // Display refresh cached until SDL notifies a display/mode change.
    double m_display_hz = 0.0;
    std::uint64_t m_display_hz_gen = 0U;
    int m_frame_limit = 0;
    bool m_decoupled_render = false;
    DisplayCadence m_cadence;
    unsigned m_pending_vblanks = 0U;
    float m_pending_sim_ms = 0.0F;
    float m_pending_input_step_ms = 0.0F;
};

} // namespace platform
