#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace runtime
{

struct FrameSample
{
    float total_ms = 0.0F;
    float sim_ms = 0.0F;
    float input_step_ms = 0.0F;
    float gpu_ms = 0.0F;
    float present_ms = 0.0F;
    float pace_ms = 0.0F;
    float audio_fill_ms = 0.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t vblanks = 0U;
    std::uint32_t gpu_batches = 0U;
    std::uint32_t gpu_tris = 0U;
    std::uint32_t gpu_hazards = 0U;
    float audio_target_ms = 0.0F;
    float audio_drc_ratio = 1.0F;
    std::uint32_t audio_underruns = 0U;
    std::uint32_t audio_overflows = 0U;
    std::uint32_t device_sample_rate = 0U;
    std::uint32_t audio_factor = 1U;
    bool presented = true;
};

struct MetricsSummary
{
    /// Host render samples per second; this can differ from the emulated video rate.
    float display_fps = 0.0F;
    /// Emulated vblanks per second over the same sample window.
    float sim_hz = 0.0F;
    float avg_ms = 0.0F;
    float min_ms = 0.0F;
    float max_ms = 0.0F;
    float p95_ms = 0.0F;
    float p99_ms = 0.0F;
    float one_pct_low_fps = 0.0F;
    float jitter_ms = 0.0F;
    float sim_avg_ms = 0.0F;
    float input_step_avg_ms = 0.0F;
    float input_step_max_ms = 0.0F;
    float gpu_avg_ms = 0.0F;
    float present_avg_ms = 0.0F;
    float pace_avg_ms = 0.0F;
    float spu_avg_us = 0.0F;
    float spu_max_us = 0.0F;
};

class MetricsTracker
{
public:
    static constexpr std::size_t kHistorySize = 240U;
    static constexpr std::size_t kOverlayNameCapacity = 64U;

    void Reset() noexcept;
    void PushSample(const FrameSample& sample) noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

    [[nodiscard]] const FrameSample& SampleAt(std::size_t chronological_index) const noexcept;
    [[nodiscard]] const FrameSample& Latest() const noexcept;

    [[nodiscard]] MetricsSummary ComputeSummary() const noexcept;

    void SetActiveOverlay(std::string_view name) noexcept;
    [[nodiscard]] std::string_view ActiveOverlay() const noexcept;

    void SetInputPollUs(float us) noexcept { m_input_poll_us = us; }

    [[nodiscard]] float InputPollUs() const noexcept { return m_input_poll_us; }

private:
    std::array<FrameSample, kHistorySize> m_ring{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
    std::array<char, kOverlayNameCapacity> m_active_overlay{};
    std::size_t m_active_overlay_len = 0U;
    float m_input_poll_us = 0.0F;
};

/// Bounded ring of per-frame timing samples for soak/observe reports (O(1) memory).
class FrametimeRing
{
public:
    static constexpr std::size_t kCapacity = 2048U;

    void Reset() noexcept;
    void Push(double sample) noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

    [[nodiscard]] double SampleAt(std::size_t chronological_index) const noexcept;
    [[nodiscard]] double Percentile(double fraction) const noexcept;
    [[nodiscard]] double Max() const noexcept;

private:
    std::array<double, kCapacity> m_ring{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
};

} // namespace runtime
