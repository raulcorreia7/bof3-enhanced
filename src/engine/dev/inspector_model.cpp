#include "engine/dev/inspector_model.h"

#include "engine/core/log/metrics.h"
#include "engine/diagnostics/metrics.h"

#include <cstddef>

namespace runtime
{
namespace
{

constexpr float kUsPerMs = 1000.0F;
constexpr float kMsPerSecond = 1000.0F;

[[nodiscard]] SubsystemProfileRow MakeSubsystemRow(std::size_t index,
                                                   const core::SubsystemSummary& summary)
{
    const auto subsystem = static_cast<core::Subsystem>(index);
    return SubsystemProfileRow{
        .name = core::SubsystemName(subsystem),
        .p50_ms = static_cast<float>(summary.active_p50_us) / kUsPerMs,
        .p95_ms = static_cast<float>(summary.active_p95_us) / kUsPerMs,
        .p99_ms = static_cast<float>(summary.active_p99_us) / kUsPerMs,
        .max_ms = static_cast<float>(summary.active_max_us) / kUsPerMs,
        .ops = summary.ops,
        .bytes = summary.bytes,
    };
}

void ApplyTrackerMetrics(InspectorSnapshot& out, const MetricsTracker& tracker)
{
    const MetricsSummary summary = tracker.ComputeSummary();
    out.fps = summary.display_fps;
    out.frame_ms = summary.avg_ms;

    out.frametime_samples_ms.clear();
    const std::size_t count = tracker.Count();
    out.frametime_samples_ms.reserve(count);
    for (std::size_t i = 0U; i < count; ++i)
    {
        out.frametime_samples_ms.push_back(tracker.SampleAt(i).total_ms);
    }
    if (count > 0U)
    {
        const FrameSample& latest = tracker.Latest();
        out.gpu_batches = latest.gpu_batches;
        out.gpu_tris = latest.gpu_tris;
        out.gpu_hazards = latest.gpu_hazards;
    }
}

} // namespace

void PopulateCoreProfilerMetrics(InspectorSnapshot& out, const MetricsTracker* tracker)
{
    const core::FrameSummary core_summary = core::Metrics::Instance().ComputeSummary();
    out.frame_index = core_summary.total_frames;

    out.subsystems.clear();
    out.subsystems.reserve(core::kSubsystemCount);
    for (std::size_t i = 0U; i < core::kSubsystemCount; ++i)
    {
        out.subsystems.push_back(MakeSubsystemRow(i, core_summary.subsystems[i]));
    }

    if (tracker != nullptr)
    {
        ApplyTrackerMetrics(out, *tracker);
        return;
    }

    out.frametime_samples_ms.clear();
    out.frame_ms = static_cast<float>(core_summary.avg_us) / kUsPerMs;
    out.fps = out.frame_ms > 0.0F ? kMsPerSecond / out.frame_ms : 0.0F;
}

} // namespace runtime
