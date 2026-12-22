#pragma once

#include "ui/toolkit/canvas.h"
#include "ui/toolkit/theme.h"

#include <cstdint>

namespace engine
{
struct InspectorSnapshot;
}

namespace engine::ui
{

using NavMask = std::uint16_t;

enum class DevInspectorTab : std::uint8_t
{
    Frame = 0,
    Profiler,
    Entities,
    Reloads,
    Count,
};

struct DevHudState
{
    bool profiler_visible = false;
    bool inspector_visible = false;
    DevInspectorTab inspector_tab = DevInspectorTab::Frame;
    int entity_scroll = 0;
};

void UpdateDevInspector(DevHudState& st, NavMask nav_fired) noexcept;
void DrawDevProfilerHud(const Canvas& c, const DevHudState& st, const InspectorSnapshot& snapshot,
                        const theme::UITheme& ui_theme);
void DrawDevInspectorPanel(const Canvas& c, const DevHudState& st,
                           const InspectorSnapshot& snapshot, const theme::UITheme& ui_theme);

} // namespace engine::ui
