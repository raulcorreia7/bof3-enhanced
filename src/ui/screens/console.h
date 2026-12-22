#pragma once

#include "engine/dev/console_registry.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <string>
#include <string_view>
#include <vector>

namespace engine
{
struct OverlayState;
}

namespace engine::ui
{

struct ConsoleState
{
    std::string input;
    std::vector<std::string> history;
    int history_cursor = -1;
    std::vector<ConsoleLine> entries;
    std::vector<std::string> output;
    std::string completion_hint;
    int scroll = 0;
    int quick_focus = 0;
};

void ExecuteConsoleCommand(ConsoleState& st, std::string_view raw_line, OverlayState& ov);
bool UpdateConsole(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov);
void DrawConsole(const Canvas& c, const ConsoleState& st, Device device,
                 const Keybindings& bindings, const theme::UITheme& ui_theme);

} // namespace engine::ui
