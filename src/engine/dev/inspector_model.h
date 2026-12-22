#pragma once

#include "engine/dev/hot_reload.h"

#include <cstdint>
#include <string>
#include <vector>

namespace runtime
{
class MetricsTracker;
} // namespace runtime

namespace runtime
{

struct SubsystemProfileRow
{
    std::string name;
    float p50_ms = 0.0F;
    float p95_ms = 0.0F;
    float p99_ms = 0.0F;
    float max_ms = 0.0F;
    std::uint64_t ops = 0U;
    std::uint64_t bytes = 0U;
};

struct InspectorField
{
    std::string key;
    std::string value;
};

struct InspectorEntityRow
{
    std::uint32_t id = 0U;
    std::string name;
    std::string coords;
    std::string state;
    std::string detail;
};

struct InspectorSection
{
    std::string title;
    std::vector<InspectorField> fields;
};

struct InspectorSnapshot
{
    float fps = 0.0F;
    float frame_ms = 0.0F;
    std::uint64_t frame_index = 0U;
    std::uint32_t gpu_batches = 0U;
    std::uint32_t gpu_tris = 0U;
    std::uint32_t gpu_hazards = 0U;
    std::vector<float> frametime_samples_ms;
    std::vector<SubsystemProfileRow> subsystems;
    std::vector<InspectorSection> sections;
    std::vector<InspectorEntityRow> entities;
    std::vector<ReloadTargetStatus> watchers;
    std::vector<ReloadEvent> recent_reloads;
};

void PopulateCoreProfilerMetrics(InspectorSnapshot& out, const MetricsTracker* tracker);

} // namespace runtime
