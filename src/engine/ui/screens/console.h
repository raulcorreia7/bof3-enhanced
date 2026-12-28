#pragma once

#include "engine/dev/console_registry.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
struct Keybindings;
} // namespace runtime

namespace ui
{
class Canvas;
enum class Device : std::uint8_t;
using NavMask = std::uint16_t;
struct OverlayState;
struct TextInputEvent;
struct UITheme;

struct ConsoleState
{
    std::string input;
    std::vector<std::string> history;
    int history_cursor = -1;
    std::vector<runtime::ConsoleLine> entries;
    std::vector<std::string> output;
    std::string completion_hint;
    int scroll = 0;
    int quick_focus = 0;
};

void ExecuteConsoleCommand(ConsoleState& st, std::string_view raw_line, OverlayState& ov);
bool UpdateConsole(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov);
void DrawConsole(const Canvas& c, const ConsoleState& st, Device device,
                 const runtime::Keybindings& bindings, const ui::UITheme& ui_theme);

} // namespace ui
