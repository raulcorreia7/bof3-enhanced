#pragma once

#include "engine/ui/toolkit/draw_backend.h"

#include <cstdint>

namespace runtime
{
struct InspectorSnapshot;
} // namespace runtime

namespace ui
{
class Canvas;
struct UITheme;

using NavMask = std::uint16_t;

enum class DevInspectorTab : std::uint8_t
{
    Frame = 0,
    Profiler,
    Entities,
    Reloads,
    Count,
};

struct DevHUDState
{
    bool profiler_visible = false;
    bool inspector_visible = false;
    DevInspectorTab inspector_tab = DevInspectorTab::Frame;
    int entity_scroll = 0;
};

void UpdateDevInspector(DevHUDState& st, NavMask nav_fired) noexcept;
void DrawDevProfilerHUD(const Canvas& c, const DevHUDState& st,
                        const runtime::InspectorSnapshot& snapshot, const ui::UITheme& ui_theme);
void DrawDevInspectorPanel(const Canvas& c, const DevHUDState& st,
                           const runtime::InspectorSnapshot& snapshot, const ui::UITheme& ui_theme,
                           Device device = Device::Keyboard);

} // namespace ui
